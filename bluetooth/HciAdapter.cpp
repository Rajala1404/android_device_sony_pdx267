/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Puts the HciTranslator between the Bluetooth stack and Qualcomm's Bluetooth
// HAL. The HAL registers its service with our AServiceManager_addService(),
// which wraps the service.

#define LOG_TAG "bluetooth_hci_adapter"

#include <aidl/android/hardware/bluetooth/BnBluetoothHci.h>
#include <aidl/android/hardware/bluetooth/IBluetoothHciCallbacks.h>
#include <android/binder_manager.h>
#include <cutils/properties.h>
#include <dlfcn.h>
#include <log/log.h>

#include <memory>
#include <mutex>
#include <string_view>
#include <thread>

#include "HciTranslator.h"

using ::aidl::android::hardware::bluetooth::BnBluetoothHci;
using ::aidl::android::hardware::bluetooth::IBluetoothHci;
using ::aidl::android::hardware::bluetooth::IBluetoothHciCallbacks;
using ::aidl::android::hardware::bluetooth::Status;
using ::ndk::ScopedAStatus;

using Packet = HciTranslator::Packet;

namespace {

constexpr std::string_view kService = "android.hardware.bluetooth.IBluetoothHci/default";

// Without the AudioAdapter, the stack would get the codecs of Qualcomm's audio
// HAL as they are. Their descriptions are longer than it has room for.
constexpr char kAudioAdapterReady[] = "vendor.qcom.bluetooth.audio_adapter.ready";
// Turns aptX Adaptive off
constexpr char kEnabled[] = "persist.vendor.bluetooth.aptx_adaptive.enabled";
// Read by stock's stack, but not set there. See HciTranslator.h.
constexpr char kFastRadioMode[] = "persist.vendor.qcom.bluetooth.qhs_support";

// What the HAL sends to the stack. It has the binder of the stack's own
// callbacks, so that the HAL still notices when the stack dies.
class Callbacks : public IBluetoothHciCallbacks {
  public:
    Callbacks(std::shared_ptr<IBluetoothHci> hal, std::shared_ptr<IBluetoothHciCallbacks> stack,
              std::shared_ptr<HciTranslator> translator)
        : mHal(std::move(hal)), mStack(std::move(stack)), mTranslator(std::move(translator)) {}

    ScopedAStatus aclDataReceived(const Packet& data) override {
        const auto packets = mTranslator->dataFromController(data);
        if (!packets) return mStack->aclDataReceived(data);
        for (const Packet& packet : *packets) {
            auto status = mStack->aclDataReceived(packet);
            if (!status.isOk()) return status;
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus hciEventReceived(const Packet& event) override {
        const auto translated = mTranslator->event(event);
        if (!translated) return mStack->hciEventReceived(event);
        if (translated->command) {
            // The HAL may hold a lock while it calls us.
            std::thread([hal = mHal, command = *translated->command] {
                hal->sendHciCommand(command);
            }).detach();
        }
        return translated->event ? mStack->hciEventReceived(*translated->event)
                                 : ScopedAStatus::ok();
    }

    ScopedAStatus initializationComplete(Status status) override {
        return mStack->initializationComplete(status);
    }

    ScopedAStatus isoDataReceived(const Packet& data) override {
        return mStack->isoDataReceived(data);
    }

    ScopedAStatus scoDataReceived(const Packet& data) override {
        return mStack->scoDataReceived(data);
    }

    ScopedAStatus getInterfaceVersion(int32_t* version) override {
        return mStack->getInterfaceVersion(version);
    }

    ScopedAStatus getInterfaceHash(std::string* hash) override {
        return mStack->getInterfaceHash(hash);
    }

    ::ndk::SpAIBinder asBinder() override { return mStack->asBinder(); }
    bool isRemote() override { return mStack->isRemote(); }

  private:
    const std::shared_ptr<IBluetoothHci> mHal;
    const std::shared_ptr<IBluetoothHciCallbacks> mStack;
    const std::shared_ptr<HciTranslator> mTranslator;
};

class HciAdapter : public BnBluetoothHci {
  public:
    explicit HciAdapter(std::shared_ptr<IBluetoothHci> hal) : mHal(std::move(hal)) {}

    ScopedAStatus initialize(const std::shared_ptr<IBluetoothHciCallbacks>& callbacks) override {
        const bool enabled = property_get_bool(kEnabled, true);
        const bool ready = property_get_bool(kAudioAdapterReady, false);
        ALOGI("aptX Adaptive: %s", !enabled ? "disabled" : ready ? "yes" : "no audio adapter");

        std::shared_ptr<HciTranslator> translator;
        if (enabled && ready && callbacks != nullptr) {
            translator = std::make_shared<HciTranslator>(
                    property_get_int32(kFastRadioMode, HciTranslator::kControllerDecides));
        }
        {
            std::lock_guard lock(mLock);
            mTranslator = translator;
        }
        if (!translator) return mHal->initialize(callbacks);
        return mHal->initialize(::ndk::SharedRefBase::make<Callbacks>(mHal, callbacks, translator));
    }

    ScopedAStatus close() override { return mHal->close(); }

    ScopedAStatus sendHciCommand(const Packet& command) override {
        const auto translator = getTranslator();
        const auto translated = translator ? translator->command(command) : std::nullopt;
        return mHal->sendHciCommand(translated ? *translated : command);
    }

    ScopedAStatus sendAclData(const Packet& data) override {
        const auto translator = getTranslator();
        const auto translated = translator ? translator->dataToController(data) : std::nullopt;
        return mHal->sendAclData(translated ? *translated : data);
    }

    ScopedAStatus sendIsoData(const Packet& data) override { return mHal->sendIsoData(data); }
    ScopedAStatus sendScoData(const Packet& data) override { return mHal->sendScoData(data); }

    binder_status_t dump(int fd, const char** args, uint32_t numArgs) override {
        return mHal->dump(fd, args, numArgs);
    }

  private:
    std::shared_ptr<HciTranslator> getTranslator() {
        std::lock_guard lock(mLock);
        return mTranslator;
    }

    const std::shared_ptr<IBluetoothHci> mHal;
    std::mutex mLock;
    std::shared_ptr<HciTranslator> mTranslator;
};

}  // namespace

extern "C" __attribute__((visibility("default"))) binder_exception_t AServiceManager_addService(
        AIBinder* binder, const char* instance) {
    static const auto addService = reinterpret_cast<decltype(&AServiceManager_addService)>(
            dlsym(RTLD_NEXT, "AServiceManager_addService"));
    LOG_ALWAYS_FATAL_IF(addService == nullptr, "AServiceManager_addService: %s", dlerror());

    if (instance == nullptr || instance != kService) return addService(binder, instance);

    AIBinder_incStrong(binder);
    const auto hal = IBluetoothHci::fromBinder(::ndk::SpAIBinder(binder));
    if (hal == nullptr) {
        ALOGE("%s is not a Bluetooth HAL", instance);
        return addService(binder, instance);
    }
    static const auto adapter = ::ndk::SharedRefBase::make<HciAdapter>(hal);
    return addService(adapter->asBinder().get(), instance);
}
