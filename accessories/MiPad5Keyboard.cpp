/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "MiPad5Keyboard.h"

#define LOG_TAG "MiPad5Keyboard"

#include <android-base/logging.h>
#include "Utils.h"

namespace aidl {
namespace vendor {
namespace lineage {
namespace accessories {

static const std::string kKeyboardConnectionStatusPath =
        "/sys/devices/platform/soc/soc:xiaomi_keyboard/xiaomi_keyboard_conn_status";
static const std::string kKeyboardEnabledPath =
        "/sys/devices/platform/soc/soc:xiaomi_keyboard/xiaomi_keyboard_enabled";

MiPad5Keyboard::MiPad5Keyboard()
    : mConnectionStatusPoller(kKeyboardConnectionStatusPath, [this]() { onConnectedChanged(); }),
      mEnabledPoller(kKeyboardEnabledPath, [this]() { onEnabledChanged(); }) {
    updateAccessoryInfo([&](AccessoryInfo& info) {
        info = {
                .id = "keyboard:internal:1",
                .type = AccessoryType::KEYBOARD,
                .supportsToggling = true,
                .status = AccessoryStatus::DISCONNECTED,
                .dataLinkInfo = std::nullopt,
                .displayName = "Xiaomi Keyboard",
                .batteryInfo = std::nullopt,
                .firmwareVersion = std::nullopt,
        };
    });

    // Power on the keyboard controller, the driver queries the connection state once it's up
    if (!writeToFile(kKeyboardConnectionStatusPath, "enable_keyboard")) {
        LOG(ERROR) << "Failed to write enable_keyboard to " << kKeyboardConnectionStatusPath;
    }

    mConnectionStatusPoller.start();
    mEnabledPoller.start();

    onConnectedChanged();
    onEnabledChanged();
}

MiPad5Keyboard::~MiPad5Keyboard() = default;

::ndk::ScopedAStatus MiPad5Keyboard::setEnabled(bool enabled) {
    {
        std::lock_guard lock(mDataMutex);

        if (!writeToFile(kKeyboardEnabledPath, enabled ? "1" : "0")) {
            LOG(ERROR) << "Failed to write to " << kKeyboardEnabledPath;
            return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        }

        mEnabled = enabled;
    }

    updateStatus();

    return ::ndk::ScopedAStatus::ok();
}

void MiPad5Keyboard::updateStatus() {
    bool connected;
    bool enabled;
    {
        std::lock_guard lock(mDataMutex);
        connected = mConnected;
        enabled = mEnabled;
    }

    updateAccessoryInfo([&](AccessoryInfo& info) {
        info.status = !connected ? AccessoryStatus::DISCONNECTED
                      : enabled  ? AccessoryStatus::ENABLED
                                 : AccessoryStatus::DISABLED;
    });
}

void MiPad5Keyboard::onConnectedChanged() {
    {
        std::lock_guard lock(mDataMutex);

        if (!readFromFile(kKeyboardConnectionStatusPath, mConnected)) {
            LOG(ERROR) << "Failed to read from " << kKeyboardConnectionStatusPath;
            return;
        }
    }

    updateStatus();
}

void MiPad5Keyboard::onEnabledChanged() {
    {
        std::lock_guard lock(mDataMutex);

        if (!readFromFile(kKeyboardEnabledPath, mEnabled)) {
            LOG(ERROR) << "Failed to read from " << kKeyboardEnabledPath;
            return;
        }
    }

    updateStatus();
}

}  // namespace accessories
}  // namespace lineage
}  // namespace vendor
}  // namespace aidl
