/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace dsee {

// Finds out where a lossy codec cut off the treble. The encoder uses a steep
// filter for that, and nothing is left above it. In other music, the treble gets
// quieter gradually.
class CutoffDetector {
  public:
    explicit CutoffDetector(uint32_t sampleRate);

    void reset();
    // Takes one block of interleaved samples, with peaks near full scale. Returns
    // a result every 1.4 seconds: the frequency in Hz, or 0 if nothing was cut off.
    // Returns nothing in between, and if it is not clear.
    std::optional<float> addBlock(const float* samples);

  private:
    std::optional<float> findCutoff() const;

    const float mBandWidth;
    const size_t mFirstBand;
    const size_t mLastBand;
    std::vector<float> mWindow;
    std::vector<std::complex<float>> mTwiddles;
    std::vector<float> mSamples;
    std::vector<std::complex<float>> mSpectrum;
    std::vector<float> mBands;
    size_t mBlocks = 0;
};

}  // namespace dsee
