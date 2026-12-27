/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "CutoffDetector.h"
#include "SonyDsee.h"

namespace dsee {

// Runs the stages of DSEE Ultimate on music that is mixed already.
//
// On stock, AudioFlinger runs them for each player, and a list of apps says which
// codec and bitrate each one uses, for example always AAC with 256 kbit/s for
// YouTube Music. An effect neither knows the app nor gets the music before the
// volume control. So this measures where the treble ends, and raises the music to
// the level that the neural networks expect. The output has the old level again.
class DseeUltimate {
  public:
    // `stages` must be complete, and stay valid
    DseeUltimate(const Stages& stages, uint32_t sampleRate);

    // Interleaved stereo, in place. The sound is delayed by a constant time, even
    // while there is nothing to rebuild.
    void process(float* samples, size_t frames);
    // Forgets the sound that is still inside, but not what is known about the music
    void restart();

    static constexpr size_t kLatencyFrames =
            kBlockFrames + LevelStage::kLatencyFrames + TrebleStage::kLatencyFrames;

  private:
    // One block that was put in, with the gain that it got for the stages
    struct Block {
        std::array<float, kBlockSamples> samples;
        float gain;
    };
    // The stages do not run: nothing was cut off, or that is not known yet
    static constexpr int kNoStartBand = 0;

    void processBlock();
    float updateGain(const float* samples);
    void learn(float cutoff);
    void updateStages();
    int toStartBand(float cutoff) const;

    const Stages& mStages;
    const uint32_t mSampleRate;
    CutoffDetector mDetector;

    std::vector<float> mIn;
    std::vector<float> mOut;
    size_t mPosition = 0;

    std::vector<Block> mHistory;  // the newest block is the last one
    std::vector<float> mWet;
    float mPeak = 0;
    size_t mSilentBlocks = 0;

    int mWantedStartBand = kNoStartBand;
    int mStartBand = kNoStartBand;  // of the running stages
    int mSeenStartBand = kNoStartBand;
    int mSeenCount = 0;
    bool mHasResult = false;
    size_t mBlocksToWarmUp = 0;
    float mMix = 0;  // 0: the delayed input, 1: the output of the stages
};

}  // namespace dsee
