/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "dsee_ultimate"

#include "SonyDsee.h"

#include <dlfcn.h>
#include <log/log.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

namespace dsee {

namespace {

constexpr char kLibrary[] = "libsonydseeaudioresampler.so";
constexpr char kParameterDir[] = "/vendor/etc/dsee/";

// The sizes that AudioResamplerDSEE uses
constexpr size_t kLevelStateSize = 0x44140;
constexpr size_t kLevelParametersSize = 0x68250;
constexpr size_t kTrebleStateSize = 0x1c138;
constexpr size_t kTrebleParametersSize = 60000;
constexpr size_t kTrebleSamplesPerCall = 1024;

// drx_set() has a number for each codec. MP3 (3) runs the same as AAC. The
// others do something else, for example Vorbis gets a very quiet reverb.
constexpr int kLevelCodecAac = 2;
constexpr int kLevelBitrate = 128000;
constexpr int kLevelBitsPerSample = 16;

std::vector<uint8_t> readFile(const char* name, size_t size) {
    const std::string path = std::string(kParameterDir) + name;
    std::vector<uint8_t> data(size);
    // Stock reads only a quarter of the files for the level stage, because it
    // passes the number of values as the number of bytes. That leaves out most
    // of the neural network.
    FILE* file = fopen(path.c_str(), "re");
    const size_t length = file != nullptr ? fread(data.data(), 1, size, file) : 0;
    if (file != nullptr) {
        fclose(file);
    }
    if (length != size) {
        ALOGE("%s has %zu of %zu bytes", path.c_str(), length, size);
        data.clear();
    }
    return data;
}

int32_t toInt(float sample) {
    constexpr float kScale = 2147483648.0f;
    const float scaled = sample * kScale;
    if (scaled >= kScale) {
        return std::numeric_limits<int32_t>::max();
    }
    if (scaled <= -kScale) {
        return std::numeric_limits<int32_t>::min();
    }
    return static_cast<int32_t>(lrintf(scaled));
}

}  // namespace

struct Functions {
    int (*levelInit)(void* state, void* parameters, int sampleRate) = nullptr;
    int (*levelSet)(void* state, void* parameters, int codec, int bitrate, int bits) = nullptr;
    int (*levelProcess)(void* state, void* parameters, const float* in, float* out) = nullptr;
    void (*levelClear)(void* state, void* parameters) = nullptr;
    int (*trebleInit)(void* state, void* config) = nullptr;
    int (*trebleProcess)(void* state, const int32_t* in, int32_t* out) = nullptr;

    bool load() {
        // Never closed: it has nothing to clean up, and the HAL keeps running
        void* library = dlopen(kLibrary, RTLD_NOW);
        if (library == nullptr) {
            ALOGE("%s", dlerror());
            return false;
        }
        return find(library, "drx_init", &levelInit) && find(library, "drx_set", &levelSet) &&
               find(library, "drx_proc", &levelProcess) && find(library, "drx_clr", &levelClear) &&
               find(library, "dsx_init_func", &trebleInit) &&
               find(library, "dsx_execute_func", &trebleProcess);
    }

  private:
    template <typename T>
    static bool find(void* library, const char* name, T* function) {
        *function = reinterpret_cast<T>(dlsym(library, name));
        ALOGE_IF(*function == nullptr, "%s", dlerror());
        return *function != nullptr;
    }
};

LevelStage::LevelStage(std::shared_ptr<const Functions> functions, std::vector<uint8_t> parameters)
    : mFunctions(std::move(functions)),
      mParameters(std::move(parameters)),
      mState(kLevelStateSize) {}

LevelStage::~LevelStage() {
    clear();
}

void LevelStage::clear() {
    if (mStarted) {
        // Frees the tables of the Fourier transform, which drx_init() does not
        mFunctions->levelClear(mState.data(), mParameters.data());
        mStarted = false;
    }
    std::fill(mState.begin(), mState.end(), 0);
}

bool LevelStage::start(uint32_t sampleRate) {
    clear();
    const int initError =
            mFunctions->levelInit(mState.data(), mParameters.data(), static_cast<int>(sampleRate));
    const int setError = mFunctions->levelSet(mState.data(), mParameters.data(), kLevelCodecAac,
                                              kLevelBitrate, kLevelBitsPerSample);
    ALOGE_IF(initError != 0 || setError != 0, "Level stage: %d, %d", initError, setError);
    mStarted = initError == 0 && setError == 0;
    return mStarted;
}

void LevelStage::process(const float* in, float* out) {
    mFunctions->levelProcess(mState.data(), mParameters.data(), in, out);
}

struct TrebleStage::Config {
    int32_t mode = 1;  // Only the treble up to half the sample rate
    int32_t inputRate = 0;
    int32_t outputRate = 0;
    int32_t codec = 3;  // These four give the start band if it is 0
    int32_t sourceRate = 0;
    int32_t unknown0 = -1;
    int32_t kilobitPerSecond = 128;
    int32_t startBand = 0;
    int32_t unknown1[3] = {};
    int32_t gain = 1;  // of the new treble, in 0.1 dB
    int32_t unused[4] = {};
    uint8_t parameters[kTrebleParametersSize] = {};
};

TrebleStage::TrebleStage(std::shared_ptr<const Functions> functions,
                         std::vector<uint8_t> parameters)
    : mFunctions(std::move(functions)),
      mState(kTrebleStateSize),
      mConfig(std::make_unique<Config>()),
      mIn(kBlockSamples),
      mOut(kBlockSamples) {
    static_assert(sizeof(Config) == 0xeaa0);
    std::copy(parameters.begin(), parameters.end(), mConfig->parameters);
}

TrebleStage::~TrebleStage() = default;

bool TrebleStage::start(uint32_t sampleRate, int startBand) {
    std::fill(mState.begin(), mState.end(), 0);
    mConfig->inputRate = static_cast<int32_t>(sampleRate);
    mConfig->outputRate = mConfig->inputRate;
    mConfig->sourceRate = mConfig->inputRate;
    mConfig->startBand = startBand;
    const int error = mFunctions->trebleInit(mState.data(), mConfig.get());
    ALOGE_IF(error != 0, "Treble stage: %d", error);
    return error == 0;
}

void TrebleStage::process(const float* in, float* out) {
    std::transform(in, in + kBlockSamples, mIn.begin(), toInt);
    for (size_t i = 0; i < kBlockSamples; i += kTrebleSamplesPerCall) {
        mFunctions->trebleProcess(mState.data(), &mIn[i], &mOut[i]);
    }
    std::transform(mOut.begin(), mOut.end(), out,
                   [](int32_t sample) { return static_cast<float>(sample) / 2147483648.0f; });
}

Stages loadStages() {
    auto functions = std::make_shared<Functions>();
    auto level = readFile("DrangeparaAAC128.bin", kLevelParametersSize);
    auto treble = readFile("dsx_param_file.bin", kTrebleParametersSize);
    if (level.empty() || treble.empty() || !functions->load()) {
        return {};
    }
    return {
            .level = std::make_unique<LevelStage>(functions, std::move(level)),
            .treble = std::make_unique<TrebleStage>(functions, std::move(treble)),
    };
}

}  // namespace dsee
