/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "dsee_ultimate"

#include "DseeUltimate.h"

#include <log/log.h>

#include <algorithm>
#include <cmath>

namespace dsee {

namespace {

constexpr size_t kStageLatencyFrames = LevelStage::kLatencyFrames + TrebleStage::kLatencyFrames;
constexpr size_t kHistoryBlocks = kStageLatencyFrames / kBlockFrames + 2;

// The peaks of music are close to full scale. The level stage would clip above.
constexpr float kTargetPeak = 0.8f;
// The volume control goes down to -69 dB. Anything below is noise. Several
// players together can be louder than full scale.
constexpr float kMinPeak = 1e-4f;
constexpr float kMaxPeak = 4;
// After the volume was turned down, the gain takes a while to follow, so that
// quiet parts of the music stay quiet: 2 dB per second.
constexpr float kPeakReleasePerBlock = 0.995f;

// Above this, nothing audible is missing. That is so with Opus, which always goes
// up to 20 kHz, and with most codecs from about 256 kbit/s on.
constexpr float kMaxCutoff = 19600;
// The filter of the encoder starts a bit below the measured cutoff
constexpr float kCutoffMargin = 200;

// The result has to be the same several times before anything changes
constexpr int kResultsToStart = 2;
constexpr int kResultsToChange = 3;

constexpr size_t kWarmUpBlocks = 6;
constexpr float kMixPerFrame = 1.0f / 16384;  // a third of a second

}  // namespace

DseeUltimate::DseeUltimate(const Stages& stages, uint32_t sampleRate)
    : mStages(stages),
      mSampleRate(sampleRate),
      mDetector(sampleRate),
      mIn(kBlockSamples),
      mOut(kBlockSamples),
      mHistory(kHistoryBlocks),
      mWet(kBlockSamples) {
    restart();
}

void DseeUltimate::restart() {
    std::fill(mIn.begin(), mIn.end(), 0);
    std::fill(mOut.begin(), mOut.end(), 0);
    mPosition = 0;
    for (Block& block : mHistory) {
        block.samples.fill(0);
        block.gain = 1;
    }
    mDetector.reset();
    mSilentBlocks = 0;
    mStartBand = kNoStartBand;
    mMix = 0;
}

void DseeUltimate::process(float* samples, size_t frames) {
    while (frames > 0) {
        const size_t count = std::min(frames, kBlockFrames - mPosition);
        const size_t start = mPosition * kChannels;
        std::copy_n(samples, count * kChannels, &mIn[start]);
        std::copy_n(&mOut[start], count * kChannels, samples);
        samples += count * kChannels;
        frames -= count;
        mPosition += count;
        if (mPosition == kBlockFrames) {
            processBlock();
            mPosition = 0;
        }
    }
}

void DseeUltimate::processBlock() {
    std::rotate(mHistory.begin(), mHistory.begin() + 1, mHistory.end());
    Block& newest = mHistory.back();
    std::copy(mIn.begin(), mIn.end(), newest.samples.begin());

    const float gain = updateGain(mIn.data());
    newest.gain = gain;
    if (mSilentBlocks > kHistoryBlocks) {
        std::fill(mOut.begin(), mOut.end(), 0);
        return;
    }

    std::transform(mIn.begin(), mIn.end(), mWet.begin(), [gain](float sample) {
        const float raised = sample * gain;
        // Only broken samples are out of range. The networks would keep a NaN.
        return fabsf(raised) <= 1 ? raised : 0;
    });
    if (mSilentBlocks == 0) {
        if (const auto cutoff = mDetector.addBlock(mWet.data())) {
            learn(*cutoff);
        }
    }

    updateStages();
    if (mStartBand != kNoStartBand) {
        mStages.level->process(mWet.data(), mWet.data());
        mStages.treble->process(mWet.data(), mWet.data());
    }

    float mixStep = 0;
    if (mStartBand != kNoStartBand && mBlocksToWarmUp == 0) {
        mixStep = mStartBand == mWantedStartBand ? kMixPerFrame : -kMixPerFrame;
    }
    size_t position = mHistory.size() * kBlockFrames - kBlockFrames - kStageLatencyFrames;
    for (size_t frame = 0; frame < kBlockFrames; frame++, position++) {
        const Block& block = mHistory[position / kBlockFrames];
        mMix = std::clamp(mMix + mixStep, 0.0f, 1.0f);
        for (size_t channel = 0; channel < kChannels; channel++) {
            const float dry = block.samples[position % kBlockFrames * kChannels + channel];
            const float wet = mWet[frame * kChannels + channel] / block.gain;
            mOut[frame * kChannels + channel] = mMix > 0 ? dry + mMix * (wet - dry) : dry;
        }
    }
}

float DseeUltimate::updateGain(const float* samples) {
    float peak = 0;
    for (size_t i = 0; i < kBlockSamples; i++) {
        peak = std::max(peak, fabsf(samples[i]));
    }
    mSilentBlocks = peak < kMinPeak / 10 ? mSilentBlocks + 1 : 0;
    mPeak = std::clamp(std::max(peak, mPeak * kPeakReleasePerBlock), kMinPeak, kMaxPeak);
    return kTargetPeak / mPeak;
}

int DseeUltimate::toStartBand(float cutoff) const {
    if (cutoff == 0 || cutoff > kMaxCutoff) {
        return kNoStartBand;
    }
    const float bandWidth = mSampleRate / 2.0f / kNumBands;
    const int band = static_cast<int>((cutoff - kCutoffMargin) / bandWidth);
    return band < kMinStartBand ? kNoStartBand : std::min(band, kMaxStartBand);
}

void DseeUltimate::learn(float cutoff) {
    const int startBand = toStartBand(cutoff);
    if (startBand == mWantedStartBand) {
        mSeenCount = 0;
        ALOGI_IF(!mHasResult, "Nothing is missing in the treble");
        mHasResult = true;
        return;
    }
    if (startBand != mSeenStartBand) {
        mSeenStartBand = startBand;
        mSeenCount = 0;
    }
    mSeenCount++;
    if (mSeenCount >= (mWantedStartBand == kNoStartBand ? kResultsToStart : kResultsToChange)) {
        if (startBand != kNoStartBand) {
            ALOGI("The treble ends at %.1f kHz, rebuilding it", cutoff / 1000);
        } else {
            ALOGI("Nothing is missing in the treble");
        }
        mWantedStartBand = startBand;
        mSeenCount = 0;
        mHasResult = true;
    }
}

// Starts and stops the stages. They fade out before they stop.
void DseeUltimate::updateStages() {
    if (mStartBand != mWantedStartBand && mMix == 0) {
        mStartBand = mWantedStartBand;
        if (mStartBand != kNoStartBand) {
            if (!mStages.level->start(mSampleRate) ||
                !mStages.treble->start(mSampleRate, mStartBand)) {
                mStartBand = mWantedStartBand = kNoStartBand;
            }
            mBlocksToWarmUp = kWarmUpBlocks;
        }
    } else if (mBlocksToWarmUp > 0) {
        mBlocksToWarmUp--;
    }
}

}  // namespace dsee
