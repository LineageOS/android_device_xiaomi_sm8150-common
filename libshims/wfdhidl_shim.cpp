/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "wfdhidl_shim"

#include <dlfcn.h>
#include <hidl/Status.h>
#include <hwbinder/Parcel.h>
#include <log/log.h>
#include <utils/Errors.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <utility>

namespace android {
namespace hardware {
class IInterface;
struct hidl_handle;
namespace details {
struct HidlInstrumentor;
}  // namespace details
}  // namespace hardware
namespace hidl {
namespace base {
namespace V1_0 {
class BnHwBase;
}  // namespace V1_0
}  // namespace base
}  // namespace hidl
}  // namespace android

namespace {

using android::OK;
using android::status_t;
using android::hardware::IInterface;
using android::hardware::Parcel;
using android::hardware::Return;
using android::hardware::hidl_handle;
using android::hardware::details::HidlInstrumentor;
using android::hidl::base::V1_0::BnHwBase;

// Exact ABI layout of vendor::qti::hardware::wifidisplaysession::V1_0::sampleInfo (64 bytes).
// Kept as POD so copying it does not invoke hidl_handle ctor/dtor on embedded native_handle*.
struct alignas(8) RawSampleInfo {
    int64_t timestamp;
    int64_t mediaBuffer;
    uint8_t rest[48];
};
static_assert(sizeof(RawSampleInfo) == 64, "RawSampleInfo size mismatch");

// Fixed-size token table (zero heap allocations to avoid extra syscalls under seccomp).
class TokenTable {
  public:
    static constexpr uint32_t kNumSlots = 1024;
    static constexpr uint32_t kSlotMask = kNumSlots - 1;
    static constexpr uint32_t kSlotBits = 10;

    uint32_t insert(uint64_t ptr) {
        std::lock_guard<std::mutex> lock(mutex_);
        uint32_t idx = nextSlot_;
        for (uint32_t i = 0; i < kNumSlots; ++i) {
            uint32_t candidate = (nextSlot_ + i) & kSlotMask;
            if (slots_[candidate].ptr == 0) {
                idx = candidate;
                break;
            }
        }
        nextSlot_ = (idx + 1) & kSlotMask;

        gen_ = (gen_ + 1) & ((1u << (32 - kSlotBits)) - 1);
        if (gen_ == 0) {
            gen_ = 1;
        }
        uint32_t token = (gen_ << kSlotBits) | idx;
        slots_[idx].token = token;
        slots_[idx].ptr = ptr;
        return token;
    }

    bool take(uint32_t token, uint64_t* outPtr) {
        std::lock_guard<std::mutex> lock(mutex_);
        Slot& slot = slots_[token & kSlotMask];
        if (slot.token == token && slot.ptr != 0) {
            *outPtr = slot.ptr;
            slot.token = 0;
            slot.ptr = 0;
            return true;
        }
        return false;
    }

    void remove(uint32_t token) {
        std::lock_guard<std::mutex> lock(mutex_);
        Slot& slot = slots_[token & kSlotMask];
        if (slot.token == token) {
            slot.token = 0;
            slot.ptr = 0;
        }
    }

  private:
    struct Slot {
        uint32_t token = 0;
        uint64_t ptr = 0;
    };

    std::mutex mutex_;
    Slot slots_[kNumSlots]{};
    uint32_t nextSlot_ = 0;
    uint32_t gen_ = 0;
};

using EncodeFn = Return<int32_t> (*)(IInterface*, HidlInstrumentor*, int64_t, const hidl_handle&,
                                     const RawSampleInfo&);
using SetFreeBufferFn = status_t (*)(BnHwBase*, const Parcel&, Parcel*,
                                     std::function<void(Parcel&)>);

constexpr char kSymVideoEncode[] =
        "_ZN6vendor3qti8hardware18wifidisplaysession4V1_032BpHwWifiDisplaySessionVideoTrack"
        "12_hidl_encodeEPN7android8hardware10IInterfaceEPNS6_7details16HidlInstrumentorEl"
        "RKNS6_11hidl_handleERKNS3_10sampleInfoE";
constexpr char kSymVideoSetFreeBuffer[] =
        "_ZN6vendor3qti8hardware18wifidisplaysession4V1_034BnHwWifiDisplaySessionVideoTrackCb"
        "19_hidl_setFreeBufferEPN7android4hidl4base4V1_08BnHwBaseERKNS5_8hardware6ParcelE"
        "PSC_NSt3__18functionIFvRSC_EEE";
constexpr char kSymImageEncode[] =
        "_ZN6vendor3qti8hardware18wifidisplaysession4V1_032BpHwWifiDisplaySessionImageTrack"
        "12_hidl_encodeEPN7android8hardware10IInterfaceEPNS6_7details16HidlInstrumentorEl"
        "RKNS6_11hidl_handleERKNS3_10sampleInfoE";
constexpr char kSymImageSetFreeBuffer[] =
        "_ZN6vendor3qti8hardware18wifidisplaysession4V1_034BnHwWifiDisplaySessionImageTrackCb"
        "19_hidl_setFreeBufferEPN7android4hidl4base4V1_08BnHwBaseERKNS5_8hardware6ParcelE"
        "PSC_NSt3__18functionIFvRSC_EEE";

constexpr char kVideoCbDesc[] =
        "vendor.qti.hardware.wifidisplaysession@1.0::IWifiDisplaySessionVideoTrackCb";
constexpr char kImageCbDesc[] =
        "vendor.qti.hardware.wifidisplaysession@1.0::IWifiDisplaySessionImageTrackCb";

TokenTable gVideoTable;
TokenTable gImageTable;

EncodeFn gRealVideoEncode = nullptr;
SetFreeBufferFn gRealVideoSetFreeBuffer = nullptr;
EncodeFn gRealImageEncode = nullptr;
SetFreeBufferFn gRealImageSetFreeBuffer = nullptr;

template <typename Fn>
Fn resolveSym(Fn* cached, const char* sym) {
    if (*cached == nullptr) {
        *cached = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, sym));
    }
    return *cached;
}

__attribute__((constructor)) void initWfdHidlShim() {
    gRealVideoEncode = reinterpret_cast<EncodeFn>(dlsym(RTLD_NEXT, kSymVideoEncode));
    gRealVideoSetFreeBuffer =
            reinterpret_cast<SetFreeBufferFn>(dlsym(RTLD_NEXT, kSymVideoSetFreeBuffer));
    gRealImageEncode = reinterpret_cast<EncodeFn>(dlsym(RTLD_NEXT, kSymImageEncode));
    gRealImageSetFreeBuffer =
            reinterpret_cast<SetFreeBufferFn>(dlsym(RTLD_NEXT, kSymImageSetFreeBuffer));

    if (!gRealVideoEncode || !gRealVideoSetFreeBuffer || !gRealImageEncode ||
        !gRealImageSetFreeBuffer) {
        ALOGE("Failed to resolve symbols: vEnc=%p vFree=%p iEnc=%p iFree=%p",
              gRealVideoEncode, gRealVideoSetFreeBuffer, gRealImageEncode,
              gRealImageSetFreeBuffer);
    } else {
        ALOGI("Initialized 64->32 WFD HIDL pointer token shim");
    }
}

Return<int32_t> handleEncode(EncodeFn* realPtr, const char* sym, TokenTable& table,
                             IInterface* thiz, HidlInstrumentor* instr, int64_t trackId,
                             const hidl_handle& handle, const RawSampleInfo& info) {
    EncodeFn realFn = resolveSym(realPtr, sym);
    if (!realFn) {
        ALOGE("Missing real encode symbol: %s", sym);
        return -1;
    }

    RawSampleInfo patched;
    std::memcpy(&patched, &info, sizeof(patched));

    uint32_t token = 0;
    if (patched.mediaBuffer != 0) {
        token = table.insert(static_cast<uint64_t>(patched.mediaBuffer));
        patched.mediaBuffer = static_cast<int64_t>(token);
    }

    Return<int32_t> ret = realFn(thiz, instr, trackId, handle, patched);
    if (token != 0 && (!ret.isOkUnchecked() || static_cast<int32_t>(ret) != 0)) {
        table.remove(token);
    }
    return ret;
}

status_t handleSetFreeBuffer(SetFreeBufferFn* realPtr, const char* sym, const char* desc,
                             TokenTable& table, BnHwBase* thiz, const Parcel& data,
                             Parcel* reply, std::function<void(Parcel&)> cb) {
    SetFreeBufferFn realFn = resolveSym(realPtr, sym);
    if (!realFn) {
        ALOGE("Missing real setFreeBuffer symbol: %s", sym);
        return android::UNKNOWN_ERROR;
    }

    const size_t dataPos = data.dataPosition();
    int64_t trackObj = 0;
    int64_t rawBuf = 0;
    if (!data.enforceInterface(desc) || data.readInt64(&trackObj) != OK ||
        data.readInt64(&rawBuf) != OK) {
        data.setDataPosition(dataPos);
        return realFn(thiz, data, reply, std::move(cb));
    }

    int64_t resolvedBuf = rawBuf;
    if (rawBuf != 0 && (static_cast<uint64_t>(rawBuf) >> 32) == 0) {
        uint64_t ptr = 0;
        if (table.take(static_cast<uint32_t>(rawBuf), &ptr)) {
            resolvedBuf = static_cast<int64_t>(ptr);
        } else {
            ALOGE("Unknown buffer token 0x%llx for %s; passing 0 to prevent crash",
                  static_cast<unsigned long long>(rawBuf), desc);
            resolvedBuf = 0;
        }
    }

    Parcel patched;
    if (patched.writeInterfaceToken(desc) != OK || patched.writeInt64(trackObj) != OK ||
        patched.writeInt64(resolvedBuf) != OK) {
        data.setDataPosition(dataPos);
        return realFn(thiz, data, reply, std::move(cb));
    }
    patched.setDataPosition(0);
    return realFn(thiz, patched, reply, std::move(cb));
}

}  // namespace

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
extern "C" {

__attribute__((visibility("default"))) Return<int32_t>
_ZN6vendor3qti8hardware18wifidisplaysession4V1_032BpHwWifiDisplaySessionVideoTrack12_hidl_encodeEPN7android8hardware10IInterfaceEPNS6_7details16HidlInstrumentorElRKNS6_11hidl_handleERKNS3_10sampleInfoE(
        IInterface* thiz, HidlInstrumentor* instr, int64_t trackId, const hidl_handle& handle,
        const RawSampleInfo& info) {
    return handleEncode(&gRealVideoEncode, kSymVideoEncode, gVideoTable, thiz, instr, trackId,
                        handle, info);
}

__attribute__((visibility("default"))) status_t
_ZN6vendor3qti8hardware18wifidisplaysession4V1_034BnHwWifiDisplaySessionVideoTrackCb19_hidl_setFreeBufferEPN7android4hidl4base4V1_08BnHwBaseERKNS5_8hardware6ParcelEPSC_NSt3__18functionIFvRSC_EEE(
        BnHwBase* thiz, const Parcel& data, Parcel* reply, std::function<void(Parcel&)> cb) {
    return handleSetFreeBuffer(&gRealVideoSetFreeBuffer, kSymVideoSetFreeBuffer, kVideoCbDesc,
                               gVideoTable, thiz, data, reply, std::move(cb));
}

__attribute__((visibility("default"))) Return<int32_t>
_ZN6vendor3qti8hardware18wifidisplaysession4V1_032BpHwWifiDisplaySessionImageTrack12_hidl_encodeEPN7android8hardware10IInterfaceEPNS6_7details16HidlInstrumentorElRKNS6_11hidl_handleERKNS3_10sampleInfoE(
        IInterface* thiz, HidlInstrumentor* instr, int64_t trackId, const hidl_handle& handle,
        const RawSampleInfo& info) {
    return handleEncode(&gRealImageEncode, kSymImageEncode, gImageTable, thiz, instr, trackId,
                        handle, info);
}

__attribute__((visibility("default"))) status_t
_ZN6vendor3qti8hardware18wifidisplaysession4V1_034BnHwWifiDisplaySessionImageTrackCb19_hidl_setFreeBufferEPN7android4hidl4base4V1_08BnHwBaseERKNS5_8hardware6ParcelEPSC_NSt3__18functionIFvRSC_EEE(
        BnHwBase* thiz, const Parcel& data, Parcel* reply, std::function<void(Parcel&)> cb) {
    return handleSetFreeBuffer(&gRealImageSetFreeBuffer, kSymImageSetFreeBuffer, kImageCbDesc,
                               gImageTable, thiz, data, reply, std::move(cb));
}

}  // extern "C"
#pragma clang diagnostic pop
