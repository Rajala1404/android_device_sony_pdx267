/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/vendor/lineage/powershare/BnPowerShare.h>
#include <android-base/unique_fd.h>

#include <mutex>
#include <thread>

namespace aidl::vendor::lineage::powershare {

class PowerShare : public BnPowerShare {
  public:
    PowerShare();
    ~PowerShare();

    ndk::ScopedAStatus getMinBattery(int32_t* _aidl_return) override;
    ndk::ScopedAStatus isEnabled(bool* _aidl_return) override;
    ndk::ScopedAStatus setEnabled(bool enable) override;
    ndk::ScopedAStatus setMinBattery(int32_t minBattery) override;

  private:
    void startMonitor();
    void stopMonitor();

    std::mutex mLock;
    std::thread mMonitor;
    ::android::base::unique_fd mStopEvent;
};

}  // namespace aidl::vendor::lineage::powershare
