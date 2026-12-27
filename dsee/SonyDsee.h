/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// The two stages of Sony's DSEE Ultimate, from stock's
// libsonydseeaudioresampler.so. There, AudioResamplerDSEE runs them, which only
// stock's AudioFlinger can use. The functions behind it work without it.
namespace dsee {

constexpr size_t kChannels = 2;
constexpr size_t kBlockFrames = 1024;
constexpr size_t kBlockSamples = kBlockFrames * kChannels;

// The treble stage starts at 8/16 to 15/16 of half the sample rate. With 48 kHz,
// that is 12 to 22.5 kHz in steps of 1.5 kHz.
constexpr int kNumBands = 16;
constexpr int kMinStartBand = 8;
constexpr int kMaxStartBand = 15;

struct Functions;

// Corrects the level of 36 frequency bands below 12 kHz by up to 0.6 dB. Lossy
// codecs change these levels, and a neural network estimates by how much. There
// are networks for AAC and MP3 with different bitrates. The one for AAC with 128
// kbit/s also helps with MP3 and Vorbis, and does not harm with Opus.
class LevelStage {
  public:
    static constexpr size_t kLatencyFrames = 1024;

    LevelStage(std::shared_ptr<const Functions> functions, std::vector<uint8_t> parameters);
    ~LevelStage();

    bool start(uint32_t sampleRate);
    // Both have one block of interleaved samples and can be the same
    void process(const float* in, float* out);

  private:
    void clear();

    const std::shared_ptr<const Functions> mFunctions;
    std::vector<uint8_t> mParameters;
    std::vector<uint8_t> mState;
    bool mStarted = false;
};

// Rebuilds the treble that a lossy codec cut off. A neural network estimates its
// level from the frequencies below.
class TrebleStage {
  public:
    static constexpr size_t kLatencyFrames = 1565;

    TrebleStage(std::shared_ptr<const Functions> functions, std::vector<uint8_t> parameters);
    ~TrebleStage();

    bool start(uint32_t sampleRate, int startBand);
    void process(const float* in, float* out);

  private:
    struct Config;

    const std::shared_ptr<const Functions> mFunctions;
    std::vector<uint8_t> mState;
    std::unique_ptr<Config> mConfig;
    std::vector<int32_t> mIn;
    std::vector<int32_t> mOut;
};

struct Stages {
    std::unique_ptr<LevelStage> level;
    std::unique_ptr<TrebleStage> treble;
};

// Loads the library and its files. Both stages are missing if one of them is.
Stages loadStages();

}  // namespace dsee
