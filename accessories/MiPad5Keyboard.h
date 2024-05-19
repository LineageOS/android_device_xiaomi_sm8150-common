/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/vendor/lineage/accessories/Accessory.h>
#include <mutex>
#include "SysfsPoller.h"

namespace aidl {
namespace vendor {
namespace lineage {
namespace accessories {

/**
 * Mi Pad 5 (nabu) keyboard accessory.
 */
class MiPad5Keyboard : public Accessory {
  public:
    MiPad5Keyboard();
    MiPad5Keyboard(const MiPad5Keyboard&) = delete;

    ~MiPad5Keyboard();

    ::ndk::ScopedAStatus setEnabled(bool enabled) override;

  private:
    std::mutex mDataMutex;

    bool mConnected = false;
    bool mEnabled = false;

    SysfsPoller mConnectionStatusPoller;
    SysfsPoller mEnabledPoller;

    void onConnectedChanged();
    void onEnabledChanged();
    void updateStatus();
};

}  // namespace accessories
}  // namespace lineage
}  // namespace vendor
}  // namespace aidl
