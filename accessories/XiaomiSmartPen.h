/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/vendor/lineage/accessories/Accessory.h>
#include <aidl/vendor/lineage/accessories/BnAccessory.h>
#include <aidl/vendor/lineage/accessories/UeventListener.h>
#include <mutex>
#include <optional>
#include <string>

namespace aidl {
namespace vendor {
namespace lineage {
namespace accessories {

/**
 * Xiaomi Smart Pen accessory.
 * The pen is charged by the wireless charger once attached to the device, which also reports
 * its Bluetooth address and battery level.
 */
class XiaomiSmartPen : public Accessory {
  public:
    XiaomiSmartPen();
    XiaomiSmartPen(const XiaomiSmartPen&) = delete;

    ::ndk::ScopedAStatus setEnabled(bool enabled) override;

  protected:
    void onDataLinkStatusUpdated(const std::optional<DataLinkStatus>& dataLinkStatus) override;

  private:
    bool mEnabled = true;
    std::optional<bool> mPenInputEnabled;

    bool mIsCharging = false;
    int mBatteryLevel = BatteryInfo::BATTERY_LEVEL_UNKNOWN;
    std::string mAddress;
    UeventListener mWirelessListener;

    std::mutex mDataMutex;

    void updatePenInput();
    void onWirelessChanged(const std::string& chargeState, const std::string& mac,
                           const std::string& soc);
    void updateStatus();
};

}  // namespace accessories
}  // namespace lineage
}  // namespace vendor
}  // namespace aidl
