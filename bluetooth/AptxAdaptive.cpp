/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AptxAdaptive.h"

#include <algorithm>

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

constexpr uint8_t kRate48000 = 0x10;
constexpr uint8_t kStereo = 0x02;
constexpr uint8_t kJointStereo = 0x08;

// Set in the version of settings that the other device chose
constexpr uint8_t kChosen = 0x80;

}  // namespace

// The same as stock, without its other sample rates. It only uses them if the
// headphones have no 48 kHz, or for lossless audio. That needs a faster radio
// mode, which the Bluetooth stack does not know.
const ShortDescription kCapabilities = {
        kRate48000, kStereo | kJointStereo, 0x50, 0x64, 0x64, 0x64, 0x01, 0x17, 0x00, 0x00, 0x0F,
};

std::optional<ShortDescription> shorten(const Description& description, bool chosen) {
    ShortDescription shortened;
    std::copy_n(description.begin(), kVersion, shortened.begin());
    std::copy_n(description.begin() + kFullVersion, kShortSize - kVersion,
                shortened.begin() + kVersion);
    if (shortened[kVersion] & kChosen) return {};

    // choose() replaces the rest of what a device offers, except for the first
    // version, which has no such part
    if ((chosen || shortened[kVersion] == 0) && restore(shortened) != description) return {};

    if (chosen) shortened[kVersion] |= kChosen;
    return shortened;
}

Description restore(const ShortDescription& shortened) {
    Description description = {};
    std::copy_n(shortened.begin(), kVersion, description.begin());
    std::fill_n(description.begin() + kFullEarbudDelays, 2, 0xFF);
    description[kFullVersion] = shortened[kVersion] & ~kChosen;
    std::copy_n(shortened.begin() + kFeatures, kFeaturesSize, description.begin() + kFullFeatures);
    if (description[kFullVersion] > 0) {
        constexpr uint8_t kSetups[] = {0x02, 0x03, 0x03, 0x03, 0x00, 0xAA};
        std::copy(std::begin(kSetups), std::end(kSetups), description.begin() + kFullSetups);
    }
    return description;
}

std::optional<ShortDescription> choose(const ShortDescription& offered) {
    ShortDescription settings = offered;

    if (offered[kVersion] & kChosen) {
        if (offered[kRate] != kRate48000) return {};
        if (offered[kChannels] != kStereo && offered[kChannels] != kJointStereo) return {};
        settings[kVersion] &= ~kChosen;
        return settings;
    }

    if (!(offered[kRate] & kRate48000)) return {};
    settings[kRate] = kRate48000;

    if (offered[kChannels] & kStereo) {
        settings[kChannels] = kStereo;
    } else if (offered[kChannels] & kJointStereo) {
        settings[kChannels] = kJointStereo;
    } else {
        return {};
    }

    if (offered[kVersion] > 0) {
        settings[kVersion] = kCapabilities[kVersion];
        std::copy_n(kCapabilities.begin() + kDelays, kDelaysSize, settings.begin() + kDelays);
        // As stock does it, whatever the bits stand for
        settings[kFeatures] = (offered[kFeatures] & ~0x08) | 0x10;
    }
    return settings;
}

}  // namespace aptx_adaptive
