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

#include <aidl/android/hardware/audio/core/IBluetoothA2dp.h>
#include <aidl/android/hardware/audio/core/IModule.h>
#include <aidl/android/hardware/bluetooth/audio/BnBluetoothAudioProvider.h>
#include <aidl/android/hardware/bluetooth/audio/BnBluetoothAudioProviderFactory.h>
#include <aidl/android/hardware/bluetooth/audio/IBluetoothAudioPort.h>
#include <android/binder_manager.h>
#include <cutils/properties.h>
#include <log/log.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "AptxAdaptive.h"

using namespace ::aidl::android::hardware::bluetooth::audio;
using ::aidl::android::hardware::audio::common::SinkMetadata;
using ::aidl::android::hardware::audio::common::SourceMetadata;
using ::aidl::android::hardware::audio::core::IBluetoothA2dp;
using ::aidl::android::hardware::audio::core::IModule;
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
// Turns low latency for games off
constexpr char kLowLatencyProperty[] = "persist.vendor.bluetooth.aptx_adaptive.low_latency";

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

// Returns nothing if the session is for another codec.
std::optional<aptx_adaptive::ShortDescription> getSettings(const AudioConfiguration& session) {
    if (session.getTag() != AudioConfiguration::a2dp) return {};
    const auto& stream = session.get<AudioConfiguration::a2dp>();
    if (stream.codecId != getCodecId()) return {};
    const auto settings =
            stream.configuration.empty() ? loadSettings() : toDescription(stream.configuration);
    ALOGE_IF(!settings, "No settings for aptX Adaptive");
    return settings;
}

// The older format, with the same values as on stock
AudioConfiguration toOldFormat(const A2dpStreamConfiguration& stream,
                               const aptx_adaptive::ShortDescription& shortened) {
    const auto settings = aptx_adaptive::restore(shortened);
    const auto getDelay = [&settings](size_t i) { return static_cast<int8_t>(settings[i] ^ 0x80); };

    AptxAdaptiveConfiguration aptx;
    aptx.sampleRateHz = aptx_adaptive::getSampleRate(shortened);
    aptx.channelMode = AptxAdaptiveChannelMode::JOINT_STEREO;
    aptx.bitsPerSample = 24;
    aptx.aptxMode =
            aptx_adaptive::isLowLatency(shortened) ? AptxMode::LOW_LATENCY : AptxMode::HIGH_QUALITY;
    ALOGI("Session with aptX Adaptive, %d Hz, %s", aptx.sampleRateHz,
          toString(aptx.aptxMode).c_str());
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

// This clock does not stop while the phone sleeps.
using Clock = std::chrono::system_clock;

// How long nothing may have changed before the settings do. Single sounds of a game
// are not worth it.
constexpr std::chrono::seconds kSettle{1};
// How long a game may be silent until the next pause ends low latency
constexpr std::chrono::seconds kGameEnds{30};

// What the HAL tells the stack during a session with aptX Adaptive. This is where
// low latency for games starts. On stock, the app aptxals does that.
//
// The settings have to change for it, see AptxAdaptive.h. The stack agrees on new
// ones with the other device when it hears that a game starts or ends. It then
// asks Provider::getA2dpConfiguration() for them. The sound stops for about half a
// second meanwhile. When a game starts, that is hardly avoidable, but the way back
// waits for the next pause.
//
// But it does not know the codec and cannot tell whether the settings are different
// ones. If they are not, it restarts the connection all the same, and there is no
// sound any more, because Android sees no reason to start that again. So the stack
// only hears of games from here.
class Port : public IBluetoothAudioPort {
  public:
    // `game` is what the last session returned at its end.
    Port(std::shared_ptr<IBluetoothAudioPort> stack, bool lowLatency, bool game)
        : mStack(std::move(stack)),
          mLowLatency(lowLatency),
          mWantsLowLatency(lowLatency),
          mGame(game) {}

    // Waits until the settings should change, and tells the stack once. There is a
    // new session after that, unless the other device cannot do it.
    void watchGames() {
        std::unique_lock lock(mLock);
        auto lastGame = Clock::now();
        bool wasPlaying = false;
        while (!mEnded) {
            const auto hasNews = [this, news = mNews] { return mNews != news; };
            const auto now = Clock::now();
            const bool playing = mGame && mStarted;
            if (playing || wasPlaying) lastGame = now;
            wasPlaying = playing;

            if (mBusy || (mLowLatency ? mStarted : !playing)) {
                mChanged.wait(lock, hasNews);
                continue;
            }
            auto change = now + kSettle;
            if (mLowLatency) change = std::max(change, lastGame + kGameEnds);
            if (mChanged.wait_until(lock, change, hasNews)) continue;

            ALOGI("%s", playing ? "A game plays, low latency" : "A pause, high quality again");
            mWantsLowLatency = playing;
            lock.unlock();
            SourceMetadata metadata;
            metadata.tracks.emplace_back().usage = playing ? AudioUsage::GAME : AudioUsage::MEDIA;
            mStack->updateSourceMetadata(metadata);
            return;
        }
    }

    // Which settings the stack should get if it asks for them during the session
    bool wantsLowLatency() {
        std::lock_guard lock(mLock);
        return mWantsLowLatency;
    }

    // Whether we told the stack to change the settings
    bool wantsChange() { return wantsLowLatency() != mLowLatency; }

    // Returns whether the HAL listed a game. It does not repeat its list when it
    // restarts the stream for a new session.
    bool endSession() {
        std::lock_guard lock(mLock);
        mEnded = true;
        notify();
        return mGame;
    }

    // The HAL lists everything that plays, but leaves out that nothing does.
    ScopedAStatus updateSourceMetadata(const SourceMetadata& metadata) override {
        const auto isGame = [](const auto& track) { return track.usage == AudioUsage::GAME; };
        const bool game = std::any_of(metadata.tracks.begin(), metadata.tracks.end(), isGame);
        std::lock_guard lock(mLock);
        if (game != mGame) {
            mGame = game;
            notify();
        }
        return ScopedAStatus::ok();
    }

    // The stack answers startStream() and suspendStream() when it is done, through
    // the provider. It must not change the settings before, and does not check that.

    ScopedAStatus startStream(bool isLowLatency) override {
        setBusy();
        return mStack->startStream(isLowLatency);
    }

    ScopedAStatus suspendStream() override {
        setBusy();
        return mStack->suspendStream();
    }

    ScopedAStatus stopStream() override {
        setStarted(false);
        return mStack->stopStream();
    }

    void setStarted(bool started) {
        std::lock_guard lock(mLock);
        mStarted = started;
        mBusy = false;
        notify();
    }

    // Everything else is up to the stack. That includes the binder, which the HAL
    // watches to see whether the stack is still there.

    ScopedAStatus getPresentationPosition(PresentationPosition* result) override {
        return mStack->getPresentationPosition(result);
    }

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
    void notify() {
        mNews++;
        mChanged.notify_all();
    }

    void setBusy() {
        std::lock_guard lock(mLock);
        mBusy = true;
        notify();
    }

    const std::shared_ptr<IBluetoothAudioPort> mStack;
    const bool mLowLatency;  // The mode of this session
    std::mutex mLock;
    std::condition_variable mChanged;
    unsigned int mNews = 0;
    bool mWantsLowLatency;
    bool mGame;
    bool mStarted = false;
    bool mBusy = false;  // The stack has not answered yet
    bool mEnded = false;
};

// The part of the audio HAL that restarts the streams. It is in this process.
std::shared_ptr<IBluetoothA2dp> getBluetoothA2dp() {
    const auto instance = std::string(IModule::descriptor) + "/default";
    const ::ndk::SpAIBinder binder(AServiceManager_checkService(instance.c_str()));
    const auto module = IModule::fromBinder(binder);
    std::shared_ptr<IBluetoothA2dp> a2dp;
    if (module == nullptr || !module->getBluetoothA2dp(&a2dp).isOk() || a2dp == nullptr) {
        ALOGE("%s has no control over A2DP", instance.c_str());
        return nullptr;
    }
    return a2dp;
}

class Provider : public BnBluetoothAudioProvider {
  public:
    explicit Provider(std::shared_ptr<IBluetoothAudioProvider> hal) : mHal(std::move(hal)) {}
    ~Provider() { endPort(); }

    ScopedAStatus startSession(const std::shared_ptr<IBluetoothAudioPort>& port,
                               const AudioConfiguration& configuration,
                               const std::vector<LatencyMode>& latencyModes,
                               MQDescriptor<int8_t, SynchronizedReadWrite>* queue) override {
        endPort();
        const auto a2dp = takeStreamRestart();
        const auto settings = getSettings(configuration);
        if (!settings || port == nullptr) {
            return mHal->startSession(port, configuration, latencyModes, queue);
        }
        const auto ourPort = beginPort(port, aptx_adaptive::isLowLatency(*settings));
        if (property_get_bool(kLowLatencyProperty, true)) {
            std::thread([ourPort] { ourPort->watchGames(); }).detach();
        }
        const auto old = toOldFormat(configuration.get<AudioConfiguration::a2dp>(), *settings);
        auto status = mHal->startSession(ourPort, old, latencyModes, queue);
        if (status.isOk() && a2dp != nullptr) {
            // It asks the stack to start the stream, and the stack waits for us now.
            std::thread([a2dp] {
                if (!a2dp->reconfigureOffload({}).isOk()) ALOGE("Failed to restart the streams");
            }).detach();
        }
        return status;
    }

    ScopedAStatus endSession() override {
        endPort();
        return mHal->endSession();
    }

    ScopedAStatus updateAudioConfiguration(const AudioConfiguration& configuration) override {
        const auto settings = getSettings(configuration);
        if (!settings) return mHal->updateAudioConfiguration(configuration);
        return mHal->updateAudioConfiguration(
                toOldFormat(configuration.get<AudioConfiguration::a2dp>(), *settings));
    }

    ScopedAStatus getA2dpConfiguration(const std::vector<A2dpRemoteCapabilities>& capabilities,
                                       const A2dpConfigurationHint& hint,
                                       std::optional<A2dpConfiguration>* result) override {
        *result = std::nullopt;
        // Stock prefers LDAC, but the stack prefers whatever it gets from here.
        const auto isLdac = [](const auto& remote) { return remote.id == getLdacId(); };
        if (std::any_of(capabilities.begin(), capabilities.end(), isLdac)) {
            return ScopedAStatus::ok();
        }

        // The stack asks twice when it hears of a game, but only says so at first.
        const bool forGame = hint.audioContext.bitmask == AudioContext::GAME;
        for (const auto& remote : capabilities) {
            if (remote.id != getCodecId()) continue;
            const auto offered = toDescription(remote.capabilities);
            const auto settings = offered ? choose(*offered, forGame) : std::nullopt;
            if (!settings) continue;
            saveSettings(*settings);

            A2dpConfiguration configuration;
            configuration.remoteSeid = remote.seid;
            configuration.id = remote.id;
            configuration.parameters = toParameters(*settings);
            if (aptx_adaptive::isLowLatency(*settings) && canRestartStreams()) {
                // The streams have to restart then. Android does that when it hears of
                // another sample rate, but it also mutes them until 0.7 seconds later. So
                // it hears of the usual one, and startSession() takes care of the rest.
                const auto usual = aptx_adaptive::choose(*offered);
                configuration.parameters.samplingFrequencyHz = aptx_adaptive::getSampleRate(*usual);
            }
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

    ScopedAStatus streamStarted(BluetoothAudioStatus status) override {
        if (const auto port = getPort()) port->setStarted(status == BluetoothAudioStatus::SUCCESS);
        return mHal->streamStarted(status);
    }

    ScopedAStatus streamSuspended(BluetoothAudioStatus status) override {
        if (const auto port = getPort()) port->setStarted(false);
        return mHal->streamSuspended(status);
    }

    // Everything else is up to the HAL.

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
    std::optional<aptx_adaptive::ShortDescription> choose(
            const aptx_adaptive::ShortDescription& offered, bool forGame) {
        if (const auto port = getPort(); port != nullptr && port->wantsLowLatency()) {
            const auto settings = aptx_adaptive::chooseLowLatency(offered);
            // Without an answer, everything stays as it is.
            if (settings || forGame) return settings;
        }
        return aptx_adaptive::choose(offered);
    }

    std::shared_ptr<Port> beginPort(const std::shared_ptr<IBluetoothAudioPort>& stack,
                                    bool lowLatency) {
        std::lock_guard lock(mLock);
        mPort = ::ndk::SharedRefBase::make<Port>(stack, lowLatency, mGame);
        return mPort;
    }

    std::shared_ptr<Port> getPort() {
        std::lock_guard lock(mLock);
        return mPort;
    }

    void endPort() {
        std::lock_guard lock(mLock);
        if (mPort == nullptr) return;
        mGame = mPort->endSession();
        mChanged = mPort->wantsChange();
        mPort.reset();
    }

    bool canRestartStreams() {
        const auto a2dp = getBluetoothA2dp();
        std::lock_guard lock(mLock);
        mA2dp = a2dp;
        return a2dp != nullptr;
    }

    // Returns nothing if there is no need for a restart, or if Android does it.
    std::shared_ptr<IBluetoothA2dp> takeStreamRestart() {
        std::lock_guard lock(mLock);
        return std::exchange(mChanged, false) ? mA2dp : nullptr;
    }

    const std::shared_ptr<IBluetoothAudioProvider> mHal;
    std::mutex mLock;             // The stack calls from more than one thread.
    std::shared_ptr<Port> mPort;  // Of a session with aptX Adaptive
    bool mGame = false;           // From the last one
    bool mChanged = false;        // The last one ended because of us.
    std::shared_ptr<IBluetoothA2dp> mA2dp;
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
