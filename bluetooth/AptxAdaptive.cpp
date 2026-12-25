/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AptxAdaptive.h"

#include <algorithm>
#include <bit>

namespace aptx_adaptive {
namespace {

// Where to find what in a shortened description
constexpr size_t kRate = 0;
constexpr size_t kChannels = 1;
constexpr size_t kDelays = 2;  // for low latency and high quality, from and to
constexpr size_t kVersion = 6;
constexpr size_t kFeatures = 7;

constexpr size_t kDelaysSize = kVersion - kDelays;
constexpr size_t kFeaturesSize = kShortSize - kFeatures;

// Where that is in the full one
constexpr size_t kFullEarbudDelays = 6;
constexpr size_t kFullVersion = 9;
constexpr size_t kFullFeatures = 10;
constexpr size_t kFullSetups = 14;

constexpr uint8_t kRate44100 = 0x40;
constexpr uint8_t kRate48000 = 0x10;
constexpr uint8_t kStereo = 0x02;
constexpr uint8_t kJointStereo = 0x08;
constexpr uint8_t kChannelModes = 0x3F;

// Set in the features of headphones that can do lossless audio
constexpr uint8_t kLossless = 0x80;

// What the version also says while a description passes the stack: The other
// device chose these settings, or they are for low latency.
constexpr uint8_t kChosen = 0x80;
constexpr uint8_t kLowLatency = 0x40;
constexpr uint8_t kMarks = kChosen | kLowLatency;

}  // namespace

// The same as stock, without 96 kHz. Stock only uses that if the user or the
// headphones want it.
const ShortDescription kCapabilities = {
        kRate44100 | kRate48000, kStereo | kJointStereo,
        0x50, 0x64, 0x64, 0x64, 0x01, 0x17, 0x00, 0x00, 0x0F,
};

std::optional<ShortDescription> shorten(const Description& description, bool chosen) {
    ShortDescription shortened;
    std::copy_n(description.begin(), kVersion, shortened.begin());
    std::copy_n(description.begin() + kFullVersion, kShortSize - kVersion,
                shortened.begin() + kVersion);
    if (shortened[kVersion] & kMarks) return {};

    // choose() replaces the rest, except for the first version, which has no such
    // part
    if (shortened[kVersion] == 0 && restore(shortened) != description) return {};

    if (chosen) shortened[kVersion] |= kChosen;
    return shortened;
}

Description restore(const ShortDescription& shortened) {
    Description description = {};
    std::copy_n(shortened.begin(), kVersion, description.begin());
    std::fill_n(description.begin() + kFullEarbudDelays, 2, 0xFF);
    description[kFullVersion] = shortened[kVersion] & ~kMarks;
    std::copy_n(shortened.begin() + kFeatures, kFeaturesSize, description.begin() + kFullFeatures);
    if (description[kFullVersion] > 0) {
        constexpr uint8_t kSetups[] = {0x02, 0x03, 0x03, 0x03, 0x00, 0xAA};
        std::copy(std::begin(kSetups), std::end(kSetups), description.begin() + kFullSetups);
    }
    return description;
}

std::optional<ShortDescription> choose(const ShortDescription& offered) {
    ShortDescription settings = offered;
    settings[kVersion] &= ~kMarks;

    // Settings that the other device chose get the same treatment, but have to
    // name one channel mode.
    const uint8_t channels = offered[kChannels] & kChannelModes;
    if ((offered[kVersion] & kChosen) && std::popcount(channels) != 1) return {};

    // Lossless audio has 44.1 kHz. The encoder uses it while the connection is
    // good enough, as the controller tells it. Otherwise, stock only takes
    // 44.1 kHz from headphones with the first version that have no 48 kHz.
    const uint8_t version = settings[kVersion];
    const bool lossless = version == 1 && (offered[kFeatures] & kLossless);
    const bool no48000 = version == 0 && !(offered[kRate] & kRate48000);
    if ((lossless || no48000) && (offered[kRate] & kRate44100)) {
        settings[kRate] = kRate44100;
    } else if (offered[kRate] & kRate48000) {
        settings[kRate] = kRate48000;
    } else {
        return {};
    }

    if (channels & kStereo) {
        settings[kChannels] = kStereo;
    } else if (channels & kJointStereo) {
        settings[kChannels] = kJointStereo;
    } else {
        return {};
    }

    if (version > 0) {
        settings[kVersion] = kCapabilities[kVersion];
        std::copy_n(kCapabilities.begin() + kDelays, kDelaysSize, settings.begin() + kDelays);
        // As stock does it, whatever the bits stand for
        settings[kFeatures] = (offered[kFeatures] & ~0x08) | 0x10;
    }
    return settings;
}

std::optional<ShortDescription> chooseLowLatency(const ShortDescription& offered) {
    auto settings = choose(offered);
    if (!settings || (*settings)[kRate] != kRate44100) return {};
    if (!(offered[kRate] & kRate48000)) return {};
    (*settings)[kRate] = kRate48000;
    (*settings)[kVersion] |= kLowLatency;
    return settings;
}

uint32_t getSampleRate(const ShortDescription& settings) {
    return settings[kRate] == kRate44100 ? 44100 : 48000;
}

bool isLowLatency(const ShortDescription& settings) { return settings[kVersion] & kLowLatency; }

}  // namespace aptx_adaptive
