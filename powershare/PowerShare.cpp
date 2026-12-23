/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vendor.lineage.powershare-service.pdx267"

#include "PowerShare.h"

#include <android-base/chrono_utils.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <cutils/uevent.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using ::android::base::boot_clock;
using ::android::base::ParseInt;
using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFile;
using namespace std::chrono_literals;

namespace {

constexpr char kSwitchPath[] = "/sys/class/qcom-battery/wireless_boost_en";
constexpr char kBatteryLevelPath[] = "/sys/class/power_supply/battery/capacity";
constexpr char kUsbOnlinePath[] = "/sys/class/power_supply/usb/online";

// The charger firmware confirms a change at once, but needs about 0.1 s to make
// it. Until then, the switch reads the old state.
constexpr auto kSwitchTimeout = 1s;
constexpr auto kSwitchPollInterval = 20ms;

// The default limits of stock's WirelessChargeManager
constexpr int kBatteryLimit = 30;
constexpr auto kTimeLimit = 3h;
constexpr auto kNoDeviceLimit = 5min;
constexpr auto kDeviceGoneLimit = 1min;

// The charger reports changes of the battery level. This is in case it doesn't.
constexpr auto kCheckInterval = 10min;

// Why the firmware has ended it, from Sony's battchg_ext driver: 0 unknown, 1
// battery full, 2 too warm, 3 USB device, 100 error. Taking the device away is an
// error, too.
constexpr std::string_view kReasonError = "100";

// Switching it off and on makes the charger look for a device again. Errors right
// after that still belong to the time before.
constexpr auto kRestartTime = 1s;

// Something that the charger loses right after it has found it, again and again,
// is no device.
constexpr auto kShortCharge = 10s;
constexpr int kMaxShortCharges = 5;

constexpr size_t kMaxUeventSize = 8192;

struct MonitorFds {
    unique_fd epoll;
    unique_fd timer;
    unique_fd uevents;
};

std::optional<int> readInt(const char* path) {
    std::string value;
    int number;
    if (!ReadFileToString(path, &value) || !ParseInt(Trim(value), &number)) {
        PLOG(ERROR) << "Failed to read " << path;
        return std::nullopt;
    }
    return number;
}

// Switches PowerShare and waits until the firmware has done it.
bool switchTo(bool enable) {
    if (!WriteStringToFile(enable ? "1" : "0", kSwitchPath)) {
        PLOG(ERROR) << "Failed to write " << kSwitchPath;
        return false;
    }

    const auto timeout = std::chrono::steady_clock::now() + kSwitchTimeout;
    while (readInt(kSwitchPath) != static_cast<int>(enable)) {
        if (std::chrono::steady_clock::now() > timeout) {
            LOG(ERROR) << "The charger did not switch PowerShare " << (enable ? "on" : "off");
            return false;
        }
        std::this_thread::sleep_for(kSwitchPollInterval);
    }
    return true;
}

void setAlarm(const unique_fd& timer, boot_clock::time_point alarm) {
    const auto time = alarm.time_since_epoch();
    const auto seconds = std::chrono::floor<std::chrono::seconds>(time);
    itimerspec spec = {};
    spec.it_value.tv_sec = seconds.count();
    spec.it_value.tv_nsec = (time - seconds).count();
    if (timerfd_settime(timer.get(), TFD_TIMER_ABSTIME, &spec, nullptr) != 0) {
        PLOG(ERROR) << "Failed to set the PowerShare timer";
    }
}

// Returns the value of a variable in a uevent, which is a list of strings that
// ends with an empty one.
std::optional<std::string_view> getVariable(const char* uevent, std::string_view name) {
    for (const char* line = uevent; *line != '\0'; line += strlen(line) + 1) {
        const std::string_view variable(line);
        if (variable.size() > name.size() && variable[name.size()] == '=' &&
            variable.substr(0, name.size()) == name) {
            return variable.substr(name.size() + 1);
        }
    }
    return std::nullopt;
}

// Keeps PowerShare running until it has to end and returns the reason, or an empty
// string if stopEvent has been signalled.
std::string waitForEnd(const MonitorFds& fds, int stopEvent) {
    const auto timeLimit = boot_clock::now() + kTimeLimit;
    auto deviceLimit = boot_clock::now() + kNoDeviceLimit;
    bool hasDevice = false;
    // Since the charger was last switched on
    std::optional<boot_clock::time_point> deviceFound;
    std::optional<boot_clock::time_point> restarted;
    int shortCharges = 0;
    bool isUsbOnline = readInt(kUsbOnlinePath) == 1;

    while (true) {
        const auto now = boot_clock::now();
        if (now >= timeLimit) {
            return "time limit";
        }
        if (now >= deviceLimit) {
            return "no device";
        }
        if (readInt(kBatteryLevelPath).value_or(0) <= kBatteryLimit) {
            return "battery limit";
        }
        const bool wasUsbOnline = std::exchange(isUsbOnline, readInt(kUsbOnlinePath) == 1);
        if (isUsbOnline && !wasUsbOnline) {
            return "USB charger connected";
        }
        setAlarm(fds.timer, std::min({timeLimit, deviceLimit, now + kCheckInterval}));

        epoll_event event;
        if (TEMP_FAILURE_RETRY(epoll_wait(fds.epoll.get(), &event, 1, -1)) != 1) {
            PLOG(ERROR) << "Failed to wait for events";
            return "internal error";
        }
        if (event.data.fd == stopEvent) {
            return "";
        }
        if (event.data.fd != fds.uevents.get()) {
            continue;
        }

        char uevent[kMaxUeventSize + 2];
        const ssize_t size =
                uevent_kernel_multicast_recv(fds.uevents.get(), uevent, kMaxUeventSize);
        if (size <= 0 || static_cast<size_t>(size) >= kMaxUeventSize) {
            continue;
        }
        uevent[size] = '\0';
        uevent[size + 1] = '\0';

        const auto eventTime = boot_clock::now();
        if (const auto status = getVariable(uevent, "RVSCHG_STATUS")) {
            if (*status == "1") {
                hasDevice = true;
                deviceFound = eventTime;
                deviceLimit = timeLimit;
            } else if (hasDevice) {
                hasDevice = false;
                deviceLimit = eventTime + kDeviceGoneLimit;
            }
        }
        if (const auto reason = getVariable(uevent, "RVSCHG_REASON")) {
            const std::string end = "reason " + std::string(*reason) + " of the charger";
            if (*reason != kReasonError) {
                return end;
            }
            if (restarted && eventTime < *restarted + kRestartTime) {
                continue;
            }
            const bool isShort = deviceFound && eventTime < *deviceFound + kShortCharge;
            shortCharges = isShort ? shortCharges + 1 : 0;
            if (!deviceFound || shortCharges > kMaxShortCharges || !switchTo(false) ||
                !switchTo(true)) {
                return end;
            }
            LOG(INFO) << "The device is gone, waiting for another one";
            hasDevice = false;
            deviceFound.reset();
            restarted = boot_clock::now();
            deviceLimit = *restarted + kDeviceGoneLimit;
        }
    }
}

}  // namespace

namespace aidl::vendor::lineage::powershare {

PowerShare::PowerShare() {
    // Only after a crash of this service
    if (readInt(kSwitchPath) == 1) {
        startMonitor();
    }
}

PowerShare::~PowerShare() {
    stopMonitor();
}

ndk::ScopedAStatus PowerShare::getMinBattery(int32_t* _aidl_return) {
    *_aidl_return = kBatteryLimit + 1;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus PowerShare::isEnabled(bool* _aidl_return) {
    const auto value = readInt(kSwitchPath);
    if (!value) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    *_aidl_return = *value == 1;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus PowerShare::setEnabled(bool enable) {
    std::lock_guard<std::mutex> lock(mLock);

    if (enable && readInt(kBatteryLevelPath).value_or(0) <= kBatteryLimit) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_STATE,
                                                                "Battery too low");
    }

    stopMonitor();
    const bool success = switchTo(enable);
    if (!success && enable) {
        // The charger may still get to it, so take it back
        switchTo(false);
    }
    // Also if it could not be switched off
    if (success == enable) {
        startMonitor();
    }
    return success ? ndk::ScopedAStatus::ok()
                   : ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
                             ETIMEDOUT, "The charger did not react");
}

ndk::ScopedAStatus PowerShare::setMinBattery(int32_t /*minBattery*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

// Ends PowerShare by itself when stock's app would do so. This also works while
// the phone sleeps: the timer wakes it, and EPOLLWAKEUP keeps it awake until
// the event has been handled.
void PowerShare::startMonitor() {
    MonitorFds fds;
    fds.epoll.reset(epoll_create1(EPOLL_CLOEXEC));
    fds.timer.reset(timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_CLOEXEC));
    if (!fds.timer.ok()) {
        PLOG(ERROR) << "Failed to create an alarm timer";
        fds.timer.reset(timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC));
    }
    fds.uevents.reset(uevent_open_socket(64 * 1024, true /* passcred */));
    mStopEvent.reset(eventfd(0, EFD_CLOEXEC));

    for (int fd : {fds.timer.get(), fds.uevents.get(), mStopEvent.get()}) {
        epoll_event event = {.events = EPOLLIN | EPOLLWAKEUP, .data = {.fd = fd}};
        if (epoll_ctl(fds.epoll.get(), EPOLL_CTL_ADD, fd, &event) != 0) {
            PLOG(ERROR) << "Failed to watch an event";
        }
    }

    mMonitor = std::thread([fds = std::move(fds), stopEvent = mStopEvent.get()] {
        while (true) {
            const std::string reason = waitForEnd(fds, stopEvent);
            if (reason.empty()) {
                return;
            }
            LOG(INFO) << "Switching PowerShare off: " << reason;
            if (switchTo(false)) {
                return;
            }
        }
    });
}

void PowerShare::stopMonitor() {
    if (mMonitor.joinable()) {
        eventfd_write(mStopEvent.get(), 1);
        mMonitor.join();
    }
}

}  // namespace aidl::vendor::lineage::powershare
