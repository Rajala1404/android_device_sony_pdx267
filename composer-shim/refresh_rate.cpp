/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Qualcomm's performance service has different clocks for each refresh rate, for
// example for frames that the GPU has to compose. It only asks the display HAL
// for the rate when it starts, which is before the HAL does, and assumes 60 Hz
// then. On stock, Qualcomm's changes to SurfaceFlinger tell it about each new
// rate, but AOSP's does not. At 120 Hz, the clocks for 60 Hz are too low.
//
// This tells the service instead, as soon as SurfaceFlinger asks the HAL for
// another display mode.

#define LOG_TAG "composer_refresh_rate"

#include "refresh_rate.h"

#include <aidl/android/hardware/graphics/composer3/DisplayConfiguration.h>
#include <aidl/android/hardware/graphics/composer3/VsyncPeriodChangeConstraints.h>
#include <android/binder_parcel.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <map>
#include <mutex>

#include "interpose.h"

using ::aidl::android::hardware::graphics::composer3::DisplayConfiguration;

namespace {

// The functions of the interface library that ours take the place of
constexpr char kConfigurationWrite[] =
        "_ZNK4aidl7android8hardware8graphics9composer320DisplayConfiguration13writeToParcelEP7"
        "AParcel";
constexpr char kConstraintsRead[] =
        "_ZN4aidl7android8hardware8graphics9composer328VsyncPeriodChangeConstraints14readFromParcel"
        "EPK7AParcel";

// The phone's own display, not a monitor
constexpr int64_t kInternalDisplay = 0;

// The hint that stock's SurfaceFlinger tells the service the refresh rate with
constexpr int kRefreshRateHint = 0x1094;

constexpr std::chrono::seconds kRetryDelay{1};

using PerfHint = int (*)(int hint, const char* package, int durationMs, int type);

std::mutex gLock;
std::map<int32_t, int> gRates;  // for each display mode
int gRate = 0;
int gReportedRate = 0;
std::chrono::steady_clock::time_point gNextTry;

int toRate(int32_t intervalNs) {
    return intervalNs > 0 ? (1'000'000'000 + intervalNs / 2) / intervalNs : 0;
}

PerfHint loadPerfHint() {
    void* library = dlopen("libqti-perfd-client.so", RTLD_NOW);
    void* function = library ? dlsym(library, "perf_hint") : nullptr;
    ALOGE_IF(function == nullptr, "Cannot report the refresh rate: %s", dlerror());
    return reinterpret_cast<PerfHint>(function);
}

// The service does not take hints before it has started completely.
void report() {
    if (gRate == gReportedRate) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < gNextTry) {
        return;
    }

    static const PerfHint perfHint = loadPerfHint();
    if (perfHint != nullptr && perfHint(kRefreshRateHint, nullptr, INT_MAX, gRate) < 0) {
        gNextTry = now + kRetryDelay;
        return;
    }
    gReportedRate = gRate;
}

// SurfaceFlinger asks for the modes of the phone's own display first. Those of a
// monitor have the same numbers.
void rememberMode(const DisplayConfiguration& configuration) {
    std::lock_guard<std::mutex> lock(gLock);
    gRates.try_emplace(configuration.configId, toRate(configuration.vsyncPeriod));
}

void onModeRequest(int64_t display, int32_t mode) {
    std::lock_guard<std::mutex> lock(gLock);
    const auto rate = gRates.find(mode);
    if (display == kInternalDisplay && rate != gRates.end()) {
        gRate = rate->second;
        report();
    }
}

}  // namespace

void onFrame(int32_t intervalNs) {
    if (intervalNs <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(gLock);
    // SurfaceFlinger does not ask for the mode that is already active.
    if (gRate == 0) {
        const int rate = toRate(intervalNs);
        const bool isMode = std::any_of(gRates.begin(), gRates.end(),
                                        [&](const auto& mode) { return mode.second == rate; });
        gRate = isMode ? rate : 0;
    }
    report();
}

namespace aidl::android::hardware::graphics::composer3 {

EXPORT binder_status_t DisplayConfiguration::writeToParcel(AParcel* parcel) const {
    static const auto original =
            getOriginal<binder_status_t(const DisplayConfiguration*, AParcel*)>(
                    kConfigurationWrite);
    rememberMode(*this);
    return original(this, parcel);
}

// SurfaceFlinger sends the constraints for the change to another mode after the
// display, the mode and a marker that they are not null.
EXPORT binder_status_t VsyncPeriodChangeConstraints::readFromParcel(const AParcel* parcel) {
    static const auto original =
            getOriginal<binder_status_t(VsyncPeriodChangeConstraints*, const AParcel*)>(
                    kConstraintsRead);
    const int32_t position = AParcel_getDataPosition(parcel);
    constexpr int32_t kBefore = sizeof(int64_t) + 2 * sizeof(int32_t);
    int64_t display;
    int32_t mode;
    if (AParcel_setDataPosition(parcel, position - kBefore) == STATUS_OK &&
        AParcel_readInt64(parcel, &display) == STATUS_OK &&
        AParcel_readInt32(parcel, &mode) == STATUS_OK) {
        onModeRequest(display, mode);
    }
    AParcel_setDataPosition(parcel, position);
    return original(this, parcel);
}

}  // namespace aidl::android::hardware::graphics::composer3
