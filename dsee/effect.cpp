/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Stock's DSEE effect only holds the setting and passes the music on unchanged.
// The processing is in stock's AudioFlinger. Here, the effect does it: because
// extract-files.py renames its empty effectProcessImpl(), the linker takes the
// function in this library instead.

#define LOG_TAG "dsee_ultimate"

#include <aidl/android/hardware/audio/effect/IEffect.h>
#include <aidl/android/hardware/audio/effect/Parameter.h>
#include <android/binder_status.h>
#include <dlfcn.h>
#include <log/log.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>

#include "DseeUltimate.h"

using ::aidl::android::hardware::audio::effect::IEffect;
using ::aidl::android::hardware::audio::effect::Parameter;
using ::aidl::android::media::audio::common::AudioChannelLayout;
using ::dsee::DseeUltimate;

namespace {

// EffectImpl::getParameterCommon() of the effect. It does not take the lock that
// EffectImpl holds during the processing.
constexpr char kGetParameterCommon[] =
        "_ZN4aidl7android8hardware5audio6effect10EffectImpl18getParameterCommonERKNS3_9Parameter3"
        "TagEPS5_";
using GetParameterCommon = ndk::ScopedAStatus (*)(void* effect, const Parameter::Tag& tag,
                                                  Parameter* parameter);

// AudioFlinger calls every 40 ms while music plays
constexpr std::chrono::milliseconds kMaxGap{200};

std::mutex gLock;
std::unique_ptr<DseeUltimate> gDsee;
uint32_t gSampleRate = 0;
void* gEffect = nullptr;
std::chrono::steady_clock::time_point gLastCall;

// Returns 0 for a format that the stages cannot process
uint32_t getSampleRate(void* effect) {
    static const auto getParameterCommon =
            reinterpret_cast<GetParameterCommon>(dlsym(RTLD_DEFAULT, kGetParameterCommon));
    Parameter parameter;
    if (getParameterCommon == nullptr ||
        !getParameterCommon(effect, Parameter::common, &parameter).isOk() ||
        parameter.getTag() != Parameter::common) {
        return 0;
    }
    const auto& config = parameter.get<Parameter::common>().input.base;
    const bool isStereo =
            config.channelMask == AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                          AudioChannelLayout::LAYOUT_STEREO);
    return isStereo && (config.sampleRate == 44100 || config.sampleRate == 48000)
                   ? static_cast<uint32_t>(config.sampleRate)
                   : 0;
}

void process(void* effect, float* samples, size_t frames) {
    const std::lock_guard lock(gLock);

    const uint32_t sampleRate = getSampleRate(effect);
    if (sampleRate != gSampleRate) {
        static const dsee::Stages& stages = *new dsee::Stages(dsee::loadStages());
        gSampleRate = sampleRate;
        gDsee.reset();
        if (sampleRate == 0) {
            ALOGW("The effect only works with stereo and 44.1 or 48 kHz");
        } else if (stages.treble != nullptr) {
            ALOGI("Processing music with %u Hz", sampleRate);
            gDsee = std::make_unique<DseeUltimate>(stages, sampleRate);
        }
    }

    const auto now = std::chrono::steady_clock::now();
    const bool isNew = effect != gEffect || now - gLastCall > kMaxGap;
    gEffect = effect;
    gLastCall = now;
    if (gDsee != nullptr) {
        if (isNew) {
            // Do not play the end of what was played before
            gDsee->restart();
        }
        gDsee->process(samples, frames);
    }
}

}  // namespace

// The same as IEffect::Status
struct Status {
    int32_t status;
    int32_t fmqConsumed;
    int32_t fmqProduced;
};
static_assert(sizeof(Status) == sizeof(IEffect::Status));

extern "C" __attribute__((visibility("default"))) Status dsee_ultimate_process(void* effect,
                                                                               float* in,
                                                                               float* out,
                                                                               int32_t samples) {
    if (in != out) {
        std::copy_n(in, samples, out);
    }
    process(effect, out, samples / dsee::kChannels);
    return {STATUS_OK, samples, samples};
}
