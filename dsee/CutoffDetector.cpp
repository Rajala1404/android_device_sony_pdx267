/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "CutoffDetector.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <utility>

#include "SonyDsee.h"

namespace dsee {

namespace {

constexpr size_t kFftSize = 2 * kBlockFrames;
constexpr size_t kBinsPerBand = 8;
constexpr size_t kBlocksPerResult = 64;

// The cutoff has to be in this range. Below 12 kHz, the treble cannot be rebuilt.
constexpr float kLowestFrequency = 11000;
constexpr float kHighestFrequency = 22000;

// The level just below the cutoff is an average of some bands, and the one above
// it is that of the loudest band. The filter of the encoder is in between.
constexpr size_t kBandsBelow = 4;
constexpr size_t kBandsOfFilter = 3;

// The level drops by 20 to 50 dB at the cutoff of a codec, and by up to 16 dB
// within other music. In between, it is not clear.
constexpr float kMinDrop = 18;
constexpr float kMaxOtherDrop = 12;
constexpr float kMinLevel = -95;

// In place, the size is a power of two
void transform(std::vector<std::complex<float>>& data,
               const std::vector<std::complex<float>>& twiddles) {
    const size_t size = data.size();
    for (size_t i = 1, j = 0; i < size; i++) {
        size_t bit = size >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(data[i], data[j]);
        }
    }
    for (size_t half = 1; half < size; half *= 2) {
        const size_t step = size / 2 / half;
        for (size_t start = 0; start < size; start += 2 * half) {
            for (size_t i = 0; i < half; i++) {
                const std::complex<float> a = data[start + i];
                const std::complex<float> b = data[start + i + half];
                const std::complex<float> w = twiddles[i * step];
                // Not operator*, which checks for infinite values
                const std::complex<float> c(b.real() * w.real() - b.imag() * w.imag(),
                                            b.real() * w.imag() + b.imag() * w.real());
                data[start + i] = a + c;
                data[start + i + half] = a - c;
            }
        }
    }
}

}  // namespace

CutoffDetector::CutoffDetector(uint32_t sampleRate)
    : mBandWidth(static_cast<float>(sampleRate) * kBinsPerBand / kFftSize),
      mFirstBand(static_cast<size_t>(kLowestFrequency / mBandWidth)),
      mLastBand(static_cast<size_t>(std::min(kHighestFrequency, sampleRate * 0.49f) / mBandWidth)),
      mWindow(kFftSize),
      mTwiddles(kFftSize / 2),
      mSamples(kFftSize * kChannels),
      mSpectrum(kFftSize),
      mBands(mLastBand + 1) {
    static_assert(std::has_single_bit(kFftSize));
    constexpr float kTurn = 2 * std::numbers::pi_v<float>;
    for (size_t i = 0; i < mWindow.size(); i++) {
        // The factor makes a sine wave with full scale 0 dB
        mWindow[i] = (1 - cosf(kTurn * i / kFftSize)) / (kFftSize / 2);
    }
    for (size_t i = 0; i < mTwiddles.size(); i++) {
        mTwiddles[i] = std::polar(1.0f, -kTurn * i / kFftSize);
    }
}

void CutoffDetector::reset() {
    std::fill(mSamples.begin(), mSamples.end(), 0);
    std::fill(mBands.begin(), mBands.end(), 0);
    mBlocks = 0;
}

std::optional<float> CutoffDetector::addBlock(const float* samples) {
    std::copy(mSamples.begin() + kBlockSamples, mSamples.end(), mSamples.begin());
    std::copy(samples, samples + kBlockSamples, mSamples.end() - kBlockSamples);

    // One transform is enough for both channels
    for (size_t i = 0; i < kFftSize; i++) {
        mSpectrum[i] = {mSamples[2 * i] * mWindow[i], mSamples[2 * i + 1] * mWindow[i]};
    }
    transform(mSpectrum, mTwiddles);

    for (size_t band = mFirstBand; band < mBands.size(); band++) {
        float power = 0;
        for (size_t bin = band * kBinsPerBand; bin < (band + 1) * kBinsPerBand; bin++) {
            power += (std::norm(mSpectrum[bin]) + std::norm(mSpectrum[kFftSize - bin])) / 2;
        }
        // The average of the fourth roots does not depend on single loud moments,
        // which have treble without a cutoff if they were clipped.
        mBands[band] += sqrtf(sqrtf(power));
    }

    if (++mBlocks < kBlocksPerResult) {
        return std::nullopt;
    }
    for (float& band : mBands) {
        band = 40 * log10f(band / kBlocksPerResult + 1e-6f);
    }
    const auto cutoff = findCutoff();
    std::fill(mBands.begin(), mBands.end(), 0);
    mBlocks = 0;
    return cutoff;
}

std::optional<float> CutoffDetector::findCutoff() const {
    float bestDrop = 0;
    size_t bestBand = 0;
    float loudest = -INFINITY;  // from here to the end
    for (size_t band = mLastBand - kBandsOfFilter; band >= mFirstBand + kBandsBelow; band--) {
        loudest = std::max(loudest, mBands[band + kBandsOfFilter]);
        float below = 0;
        for (size_t i = 1; i <= kBandsBelow; i++) {
            below += mBands[band - i] / kBandsBelow;
        }
        if (below > kMinLevel && below - loudest > bestDrop) {
            bestDrop = below - loudest;
            bestBand = band;
        }
    }
    if (bestDrop >= kMinDrop) {
        return bestBand * mBandWidth;
    }
    const bool hasTreble = mBands[mFirstBand + kBandsBelow] > kMinLevel;
    return hasTreble && bestDrop <= kMaxOtherDrop ? std::make_optional(0.0f) : std::nullopt;
}

}  // namespace dsee
