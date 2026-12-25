/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Offers aptX Adaptive to the Bluetooth stack, in place of Qualcomm's Bluetooth
// audio HAL. That can do it as well, but only together with all other codecs,
// and with descriptions that are too long for the stack.
//
// The HAL gets the settings of the codec in the older format, in which stock
// sends them on this phone.

#define LOG_TAG "bluetooth_audio_adapter"

#include <aidl/android/hardware/bluetooth/audio/BnBluetoothAudioProvider.h>
#include <aidl/android/hardware/bluetooth/audio/BnBluetoothAudioProviderFactory.h>
#include <aidl/android/hardware/bluetooth/audio/IBluetoothAudioPort.h>
#include <android/binder_manager.h>
#include <cutils/properties.h>
#include <log/log.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "AptxAdaptive.h"

using namespace ::aidl::android::hardware::bluetooth::audio;
using ::aidl::android::hardware::audio::common::SinkMetadata;
using ::aidl::android::hardware::audio::common::SourceMetadata;
using ::aidl::android::hardware::common::fmq::MQDescriptor;
using ::aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using ::aidl::android::media::audio::common::AudioUsage;
using ::ndk::ScopedAStatus;

namespace {

// Read by HciAdapter.cpp
constexpr char kReadyProperty[] = "vendor.qcom.bluetooth.audio_adapter.ready";
// The stack does not pass the settings on to the session if it does not know the
// codec itself. A property keeps them even if this process has to start again.
constexpr char kSettingsProperty[] = "vendor.qcom.bluetooth.audio_adapter.settings";

CodecId makeCodecId(int32_t vendorId, int32_t codecId) {
    CodecId::Vendor vendor;
    vendor.id = vendorId;
    vendor.codecId = codecId;
    return CodecId::make<CodecId::vendor>(vendor);
}

CodecId getCodecId() { return makeCodecId(aptx_adaptive::kVendorId, aptx_adaptive::kCodecId); }

CodecId getLdacId() {
    constexpr int32_t kSony = 0x012D;
    constexpr int32_t kLdac = 0x00AA;
    return makeCodecId(kSony, kLdac);
}

CodecInfo getCodecInfo() {
    CodecInfo::A2dp a2dp;
    a2dp.capabilities.assign(aptx_adaptive::kCapabilities.begin(),
                             aptx_adaptive::kCapabilities.end());
    a2dp.channelMode = {ChannelMode::STEREO};
    a2dp.samplingFrequencyHz = {44100, 48000};
    a2dp.bitdepth = {24};
    a2dp.lossless = true;

    CodecInfo info;
    info.id = getCodecId();
    info.name = "aptX Adaptive";
    info.transport = CodecInfo::Transport::make<CodecInfo::Transport::a2dp>(a2dp);
    return info;
}

// Returns nothing for the full descriptions that HciTranslator.cpp left alone.
std::optional<aptx_adaptive::ShortDescription> toDescription(const std::vector<uint8_t>& bytes) {
    aptx_adaptive::ShortDescription description;
    if (bytes.size() != description.size()) return {};
    std::copy(bytes.begin(), bytes.end(), description.begin());
    return description;
}

void saveSettings(const aptx_adaptive::ShortDescription& settings) {
    std::string value;
    for (const uint8_t byte : settings) {
        char hex[3];
        snprintf(hex, sizeof(hex), "%02x", byte);
        value += hex;
    }
    if (property_set(kSettingsProperty, value.c_str()) != 0) {
        ALOGE("Failed to set %s", kSettingsProperty);
    }
}

std::optional<aptx_adaptive::ShortDescription> loadSettings() {
    aptx_adaptive::ShortDescription settings;
    char value[PROPERTY_VALUE_MAX];
    if (property_get(kSettingsProperty, value, "") != 2 * static_cast<int>(settings.size())) {
        return {};
    }
    for (size_t i = 0; i < settings.size(); i++) {
        if (sscanf(value + 2 * i, "%2hhx", &settings[i]) != 1) return {};
    }
    return settings;
}

CodecParameters toParameters(const aptx_adaptive::ShortDescription& settings) {
    CodecParameters parameters;
    parameters.channelMode = ChannelMode::STEREO;
    parameters.samplingFrequencyHz = aptx_adaptive::getSampleRate(settings);
    parameters.bitdepth = 24;
    // The stack passes this on to the controller. See HciTranslator.cpp.
    for (int i = 0; i < 32; i += 8) {
        parameters.vendorSpecificParameters.push_back(aptx_adaptive::kVendorId >> i);
    }
    for (int i = 0; i < 16; i += 8) {
        parameters.vendorSpecificParameters.push_back(aptx_adaptive::kCodecId >> i);
    }
    parameters.vendorSpecificParameters.insert(parameters.vendorSpecificParameters.end(),
                                               settings.begin(), settings.end());
    return parameters;
}

// The older format, with the same values as on stock
std::optional<AudioConfiguration> toOldFormat(const A2dpStreamConfiguration& stream) {
    if (stream.codecId != getCodecId()) return {};
    const auto shortened =
            stream.configuration.empty() ? loadSettings() : toDescription(stream.configuration);
    if (!shortened) {
        ALOGE("No settings for aptX Adaptive");
        return {};
    }
    const auto settings = aptx_adaptive::restore(*shortened);
    const auto getDelay = [&settings](size_t i) { return static_cast<int8_t>(settings[i] ^ 0x80); };

    AptxAdaptiveConfiguration aptx;
    aptx.sampleRateHz = aptx_adaptive::getSampleRate(*shortened);
    ALOGI("Session with aptX Adaptive, %d Hz", aptx.sampleRateHz);
    aptx.channelMode = AptxAdaptiveChannelMode::JOINT_STEREO;
    aptx.bitsPerSample = 24;
    aptx.aptxMode = AptxMode::HIGH_QUALITY;
    aptx.sinkBufferingMs.minLowLatency = 20;
    aptx.sinkBufferingMs.maxLowLatency = 50;
    aptx.sinkBufferingMs.minHighQuality = 20;
    aptx.sinkBufferingMs.maxHighQuality = 50;
    aptx.sinkBufferingMs.minTws = 20;
    aptx.sinkBufferingMs.maxTws = 50;
    aptx.ttp.lowLowLatency = getDelay(2);
    aptx.ttp.highLowLatency = getDelay(3);
    aptx.ttp.lowHighQuality = getDelay(4);
    aptx.ttp.highHighQuality = getDelay(5);
    aptx.ttp.lowTws = getDelay(6);
    aptx.ttp.highTws = getDelay(7);
    aptx.inputMode = AptxAdaptiveInputMode::STEREO;
    aptx.inputFadeDurationMs = 255;
    aptx.aptxAdaptiveConfigStream.assign(settings.begin() + 9, settings.begin() + 20);

    CodecConfiguration codec;
    codec.codecType = CodecType::APTX_ADAPTIVE;
    codec.encodedAudioBitrate = -1;  // It adapts.
    codec.peerMtu = stream.peerMtu;
    codec.isScmstEnabled = stream.cpHeaderScmst.has_value();
    codec.config = CodecConfiguration::CodecSpecific::make<
            CodecConfiguration::CodecSpecific::aptxAdaptiveConfig>(aptx);
    return AudioConfiguration::make<AudioConfiguration::a2dpConfig>(codec);
}

std::optional<AudioConfiguration> toOldFormat(const AudioConfiguration& configuration) {
    if (configuration.getTag() != AudioConfiguration::a2dp) return {};
    return toOldFormat(configuration.get<AudioConfiguration::a2dp>());
}

// What the HAL tells the stack during a session with aptX Adaptive.
//
// The stack applies the settings of the codec again whenever a game starts or
// ends. It cannot compare those of a codec that it does not know, takes them for
// changed, and restarts the connection. If something else is playing at that
// time, the headphones stay silent. The settings are the same for games, so the
// stack does not get to know about them.
class Port : public IBluetoothAudioPort {
  public:
    explicit Port(std::shared_ptr<IBluetoothAudioPort> stack) : mStack(std::move(stack)) {}

    ScopedAStatus updateSourceMetadata(const SourceMetadata& metadata) override {
        SourceMetadata withoutGames = metadata;
        for (auto& track : withoutGames.tracks) {
            if (track.usage == AudioUsage::GAME) track.usage = AudioUsage::MEDIA;
        }
        return mStack->updateSourceMetadata(withoutGames);
    }

    // Everything else is up to the stack. That includes the binder, which the HAL
    // watches to see whether the stack is still there.

    ScopedAStatus getPresentationPosition(PresentationPosition* result) override {
        return mStack->getPresentationPosition(result);
    }

    ScopedAStatus startStream(bool isLowLatency) override {
        return mStack->startStream(isLowLatency);
    }

    ScopedAStatus stopStream() override { return mStack->stopStream(); }

    ScopedAStatus suspendStream() override { return mStack->suspendStream(); }

    ScopedAStatus updateSinkMetadata(const SinkMetadata& metadata) override {
        return mStack->updateSinkMetadata(metadata);
    }

    ScopedAStatus setLatencyMode(LatencyMode mode) override { return mStack->setLatencyMode(mode); }

    ScopedAStatus getInterfaceVersion(int32_t* result) override {
        return mStack->getInterfaceVersion(result);
    }

    ScopedAStatus getInterfaceHash(std::string* result) override {
        return mStack->getInterfaceHash(result);
    }

    ::ndk::SpAIBinder asBinder() override { return mStack->asBinder(); }

    bool isRemote() override { return mStack->isRemote(); }

  private:
    const std::shared_ptr<IBluetoothAudioPort> mStack;
};

class Provider : public BnBluetoothAudioProvider {
  public:
    explicit Provider(std::shared_ptr<IBluetoothAudioProvider> hal) : mHal(std::move(hal)) {}

    ScopedAStatus startSession(const std::shared_ptr<IBluetoothAudioPort>& port,
                               const AudioConfiguration& configuration,
                               const std::vector<LatencyMode>& latencyModes,
                               MQDescriptor<int8_t, SynchronizedReadWrite>* queue) override {
        const auto old = toOldFormat(configuration);
        if (!old || port == nullptr) {
            return mHal->startSession(port, configuration, latencyModes, queue);
        }
        const auto wrapped = ::ndk::SharedRefBase::make<Port>(port);
        return mHal->startSession(wrapped, *old, latencyModes, queue);
    }

    ScopedAStatus updateAudioConfiguration(const AudioConfiguration& configuration) override {
        const auto old = toOldFormat(configuration);
        return mHal->updateAudioConfiguration(old ? *old : configuration);
    }

    ScopedAStatus getA2dpConfiguration(const std::vector<A2dpRemoteCapabilities>& capabilities,
                                       const A2dpConfigurationHint& /*hint*/,
                                       std::optional<A2dpConfiguration>* result) override {
        *result = std::nullopt;
        // Stock prefers LDAC, but the stack prefers whatever it gets from here.
        const auto isLdac = [](const auto& remote) { return remote.id == getLdacId(); };
        if (std::any_of(capabilities.begin(), capabilities.end(), isLdac)) {
            return ScopedAStatus::ok();
        }

        for (const auto& remote : capabilities) {
            if (remote.id != getCodecId()) continue;
            const auto offered = toDescription(remote.capabilities);
            const auto settings = offered ? aptx_adaptive::choose(*offered) : std::nullopt;
            if (!settings) continue;
            saveSettings(*settings);

            A2dpConfiguration configuration;
            configuration.remoteSeid = remote.seid;
            configuration.id = remote.id;
            configuration.parameters = toParameters(*settings);
            configuration.configuration.assign(settings->begin(), settings->end());
            *result = std::move(configuration);
            break;
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus parseA2dpConfiguration(const CodecId& id,
                                         const std::vector<uint8_t>& configuration,
                                         CodecParameters* parameters, A2dpStatus* result) override {
        const auto offered = toDescription(configuration);
        const auto settings = offered ? aptx_adaptive::choose(*offered) : std::nullopt;
        if (id != getCodecId()) {
            *result = A2dpStatus::NOT_SUPPORTED_CODEC_TYPE;
        } else if (!settings) {
            *result = A2dpStatus::NOT_SUPPORTED_CODEC_PARAMETER;
        } else {
            *parameters = toParameters(*settings);
            *result = A2dpStatus::OK;
        }
        return ScopedAStatus::ok();
    }

    // Everything else is up to the HAL.

    ScopedAStatus endSession() override { return mHal->endSession(); }

    ScopedAStatus streamStarted(BluetoothAudioStatus status) override {
        return mHal->streamStarted(status);
    }

    ScopedAStatus streamSuspended(BluetoothAudioStatus status) override {
        return mHal->streamSuspended(status);
    }

    ScopedAStatus setLowLatencyModeAllowed(bool allowed) override {
        return mHal->setLowLatencyModeAllowed(allowed);
    }

    ScopedAStatus setCodecPriority(const CodecId& id, int32_t priority) override {
        return mHal->setCodecPriority(id, priority);
    }

    ScopedAStatus getLeAudioAseConfiguration(
            const std::optional<std::vector<std::optional<LeAudioDeviceCapabilities>>>& sink,
            const std::optional<std::vector<std::optional<LeAudioDeviceCapabilities>>>& source,
            const std::vector<LeAudioConfigurationRequirement>& requirements,
            std::vector<LeAudioAseConfigurationSetting>* result) override {
        return mHal->getLeAudioAseConfiguration(sink, source, requirements, result);
    }

    ScopedAStatus getLeAudioAseQosConfiguration(
            const LeAudioAseQosConfigurationRequirement& requirement,
            LeAudioAseQosConfigurationPair* result) override {
        return mHal->getLeAudioAseQosConfiguration(requirement, result);
    }

    ScopedAStatus getLeAudioAseDatapathConfiguration(
            const std::optional<StreamConfig>& sink, const std::optional<StreamConfig>& source,
            LeAudioDataPathConfigurationPair* result) override {
        return mHal->getLeAudioAseDatapathConfiguration(sink, source, result);
    }

    ScopedAStatus onSinkAseMetadataChanged(
            AseState state, int32_t cigId, int32_t cisId,
            const std::optional<std::vector<std::optional<MetadataLtv>>>& metadata) override {
        return mHal->onSinkAseMetadataChanged(state, cigId, cisId, metadata);
    }

    ScopedAStatus onSourceAseMetadataChanged(
            AseState state, int32_t cigId, int32_t cisId,
            const std::optional<std::vector<std::optional<MetadataLtv>>>& metadata) override {
        return mHal->onSourceAseMetadataChanged(state, cigId, cisId, metadata);
    }

    ScopedAStatus getLeAudioBroadcastConfiguration(
            const std::optional<std::vector<std::optional<LeAudioDeviceCapabilities>>>& sink,
            const LeAudioBroadcastConfigurationRequirement& requirement,
            LeAudioBroadcastConfigurationSetting* result) override {
        return mHal->getLeAudioBroadcastConfiguration(sink, requirement, result);
    }

    ScopedAStatus getLeAudioBroadcastDatapathConfiguration(
            const AudioContext& context,
            const std::vector<LeAudioBroadcastConfiguration::BroadcastStreamMap>& streamMap,
            LeAudioDataPathConfiguration* result) override {
        return mHal->getLeAudioBroadcastDatapathConfiguration(context, streamMap, result);
    }

  private:
    const std::shared_ptr<IBluetoothAudioProvider> mHal;
};

class ProviderFactory : public BnBluetoothAudioProviderFactory {
  public:
    explicit ProviderFactory(std::shared_ptr<IBluetoothAudioProviderFactory> hal)
        : mHal(std::move(hal)) {}

    ScopedAStatus getProviderCapabilities(SessionType session,
                                          std::vector<AudioCapabilities>* result) override {
        return mHal->getProviderCapabilities(session, result);
    }

    ScopedAStatus getProviderInfo(SessionType session,
                                  std::optional<ProviderInfo>* result) override {
        // Once the HAL is asked for this, it expects all codecs in the new format.
        if (session == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
            auto& info = result->emplace();
            info.name = "Offload";
            info.codecInfos = {getCodecInfo()};
            return ScopedAStatus::ok();
        }
        if (session == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
            *result = std::nullopt;
            return ScopedAStatus::ok();
        }
        return mHal->getProviderInfo(session, result);
    }

    ScopedAStatus openProvider(SessionType session,
                               std::shared_ptr<IBluetoothAudioProvider>* result) override {
        auto status = mHal->openProvider(session, result);
        if (status.isOk() && *result != nullptr &&
            session == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
            *result = ::ndk::SharedRefBase::make<Provider>(*result);
        }
        return status;
    }

  private:
    const std::shared_ptr<IBluetoothAudioProviderFactory> mHal;
};

}  // namespace

// The HAL calls this instead of AServiceManager_addService(), see
// extract-files.py. So the stack never sees the HAL's own service.
extern "C" __attribute__((visibility("default"))) binder_exception_t AudioAdapter_addHalService(
        AIBinder* binder, const char* instance) {
    AIBinder_incStrong(binder);
    const auto hal = IBluetoothAudioProviderFactory::fromBinder(::ndk::SpAIBinder(binder));
    if (hal == nullptr) {
        ALOGE("%s is not a Bluetooth audio HAL", instance);
        return AServiceManager_addService(binder, instance);
    }

    static const auto factory = ::ndk::SharedRefBase::make<ProviderFactory>(hal);
    const binder_exception_t exception =
            AServiceManager_addService(factory->asBinder().get(), instance);
    if (exception != EX_NONE) {
        ALOGE("Failed to register %s: %d", instance, exception);
    } else if (property_set(kReadyProperty, "true") != 0) {
        ALOGE("Failed to set %s", kReadyProperty);
    }
    return exception;
}
