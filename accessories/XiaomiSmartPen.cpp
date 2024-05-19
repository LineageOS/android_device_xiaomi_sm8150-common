/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "XiaomiSmartPen.h"

#define LOG_TAG "XiaomiSmartPen"

#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/stringprintf.h>
#include "Utils.h"

namespace aidl {
namespace vendor {
namespace lineage {
namespace accessories {

static const std::string kDefaultDisplayName = "Xiaomi Smart Pen";

// Enables the pen scan of the touch panel, which makes finger touch worse
static const std::string kPenEnabledPath = "/sys/touchpanel/pen";

static const std::string kWirelessPath = "/sys/class/power_supply/wireless/";
static const std::string kPenChargeStatePath = kWirelessPath + "reverse_pen_chg_state";
static const std::string kPenMacPath = kWirelessPath + "pen_mac";
static const std::string kPenSocPath = kWirelessPath + "reverse_pen_soc";

static const std::string kWirelessUeventMatch = "POWER_SUPPLY_NAME=wireless";
static const std::string kPenChargeStateKey = "POWER_SUPPLY_REVERSE_PEN_CHG_STATE";
static const std::string kPenMacKey = "POWER_SUPPLY_PEN_MAC";
static const std::string kPenSocKey = "POWER_SUPPLY_REVERSE_PEN_SOC";

// Reverse charging is active, i.e. the pen is attached
static constexpr int kPenChargeStateCharging = 4;

static constexpr uint64_t kMaxMac = 0xFFFFFFFFFFFF;

// The kernel prints the address as a plain hex number, without leading zeroes
static std::string parsePenMac(const std::string& value) {
    uint64_t mac;
    if (value.empty() || !::android::base::ParseUint("0x" + value, &mac, kMaxMac) || mac == 0) {
        return "";
    }

    return ::android::base::StringPrintf(
            "%02X:%02X:%02X:%02X:%02X:%02X", static_cast<unsigned>((mac >> 40) & 0xFF),
            static_cast<unsigned>((mac >> 32) & 0xFF), static_cast<unsigned>((mac >> 24) & 0xFF),
            static_cast<unsigned>((mac >> 16) & 0xFF), static_cast<unsigned>((mac >> 8) & 0xFF),
            static_cast<unsigned>(mac & 0xFF));
}

static std::string getValue(const UeventListener::Environment& environment,
                            const std::string& key) {
    auto it = environment.find(key);
    return it != environment.end() ? it->second : "";
}

XiaomiSmartPen::XiaomiSmartPen()
    : mWirelessListener(kWirelessUeventMatch,
                        [this](const UeventListener::Environment& environment) {
                            onWirelessChanged(getValue(environment, kPenChargeStateKey),
                                              getValue(environment, kPenMacKey),
                                              getValue(environment, kPenSocKey));
                        }) {
    updateAccessoryInfo([&](AccessoryInfo& accessoryInfo) {
        accessoryInfo = {
                .id = "active_pen:internal:1",
                .type = AccessoryType::ACTIVE_PEN,
                .supportsToggling = true,
                .status = AccessoryStatus::DISCONNECTED,
                .dataLinkInfo = std::nullopt,
                .displayName = kDefaultDisplayName,
                .batteryInfo = std::nullopt,
                .firmwareVersion = std::nullopt,
        };
    });

    updatePenInput();
    updateStatus();

    mWirelessListener.start();

    // The pen might have been attached before we started listening
    std::string chargeState, mac, soc;
    readFromFile(kPenChargeStatePath, chargeState);
    readFromFile(kPenMacPath, mac);
    readFromFile(kPenSocPath, soc);
    onWirelessChanged(chargeState, mac, soc);
}

::ndk::ScopedAStatus XiaomiSmartPen::setEnabled(bool enabled) {
    {
        std::lock_guard lock(mDataMutex);
        mEnabled = enabled;
    }

    updatePenInput();
    updateStatus();

    return ::ndk::ScopedAStatus::ok();
}

void XiaomiSmartPen::onDataLinkStatusUpdated(const std::optional<DataLinkStatus>& dataLinkStatus) {
    LOG(INFO) << "Pen BLE " << (dataLinkStatus.has_value() ? "connected" : "disconnected");

    updatePenInput();
    updateStatus();
}

void XiaomiSmartPen::updateStatus() {
    const std::optional<DataLinkStatus> dataLinkStatus = getDataLinkStatus();
    bool enabled;
    bool isCharging;
    int batteryLevel;
    std::string address;
    {
        std::lock_guard lock(mDataMutex);
        enabled = mEnabled;
        isCharging = mIsCharging;
        batteryLevel = mBatteryLevel;
        address = mAddress;
    }

    updateAccessoryInfo([&](AccessoryInfo& accessoryInfo) {
        accessoryInfo.status = enabled ? AccessoryStatus::ENABLED : AccessoryStatus::DISABLED;

        if (!address.empty()) {
            accessoryInfo.dataLinkInfo = DataLinkInfo{
                    .type = DataLinkType::BLUETOOTH_LE,
                    .id = address,
            };
        } else {
            accessoryInfo.dataLinkInfo = std::nullopt;
        }

        accessoryInfo.displayName = (dataLinkStatus && dataLinkStatus->displayName)
                                            ? *dataLinkStatus->displayName
                                            : kDefaultDisplayName;

        if (isCharging) {
            // Use the data coming from the kernel
            accessoryInfo.batteryInfo = {
                    .status = BatteryStatus::CHARGING,
                    .levelPercentage = batteryLevel,
            };
        } else if (dataLinkStatus) {
            // Use the data coming from the framework
            accessoryInfo.batteryInfo = {
                    .status = BatteryStatus::DISCHARGING,
                    .levelPercentage = dataLinkStatus->batteryInfo
                                               ? dataLinkStatus->batteryInfo->levelPercentage
                                               : BatteryInfo::BATTERY_LEVEL_UNKNOWN,
            };
        } else {
            accessoryInfo.batteryInfo = std::nullopt;
        }

        accessoryInfo.firmwareVersion =
                dataLinkStatus ? dataLinkStatus->firmwareVersion : std::nullopt;
    });
}

void XiaomiSmartPen::updatePenInput() {
    const std::optional<DataLinkStatus> dataLinkStatus = getDataLinkStatus();

    std::lock_guard lock(mDataMutex);

    // The pen can only be used while connected and not charging
    bool penInputEnabled = mEnabled && dataLinkStatus.has_value() && !mIsCharging;
    if (mPenInputEnabled == penInputEnabled) {
        return;
    }

    if (!writeToFile(kPenEnabledPath, penInputEnabled ? "1" : "0")) {
        LOG(ERROR) << "Failed to write to " << kPenEnabledPath;
        return;
    }

    LOG(INFO) << "Pen input " << (penInputEnabled ? "enabled" : "disabled");
    mPenInputEnabled = penInputEnabled;
}

void XiaomiSmartPen::onWirelessChanged(const std::string& chargeState, const std::string& mac,
                                       const std::string& soc) {
    int state;
    if (!::android::base::ParseInt(chargeState, &state)) {
        // Not a pen related update
        return;
    }

    bool attached = state == kPenChargeStateCharging;

    int level;
    const int batteryLevel = ::android::base::ParseInt(soc, &level, 0, 100)
                                     ? level
                                     : BatteryInfo::BATTERY_LEVEL_UNKNOWN;

    // The address is kept once the pen is detached, so it's known as soon as the pen has been
    // attached once, there's only one pen anyway
    std::string address = parsePenMac(mac);
    bool shouldRequestPairing = false;
    {
        std::lock_guard lock(mDataMutex);

        mBatteryLevel = batteryLevel;

        bool infoChanged = (attached != mIsCharging);
        if (!address.empty() && mAddress != address) {
            mAddress = address;
            infoChanged = true;
        }

        if (infoChanged) {
            LOG(INFO) << "Pen "
                      << (!attached           ? std::string("detached")
                          : !mAddress.empty() ? "attached: " + mAddress
                                              : std::string("attached, address unknown"));
            mIsCharging = attached;
            shouldRequestPairing = attached && !mAddress.empty();
        }
    }

    updatePenInput();
    updateStatus();

    // Must be called AFTER updateStatus() so AccessoryInfo.dataLinkInfo is already sent
    if (shouldRequestPairing && !getDataLinkStatus().has_value()) {
        LOG(INFO) << "Requesting pairing";
        onRequestDataLinkConnection();
    }
}

}  // namespace accessories
}  // namespace lineage
}  // namespace vendor
}  // namespace aidl
