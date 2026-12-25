/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

// aptX Adaptive describes what a device can do, and what both devices agreed
// on, with 34 bytes. The Bluetooth stack only has room for 11. While a
// description passes the stack, it is shortened to what differs between devices.
namespace aptx_adaptive {

constexpr uint32_t kVendorId = 0xD7;
constexpr uint16_t kCodecId = 0xAD;

constexpr size_t kSize = 34;
constexpr size_t kShortSize = 11;

using Description = std::array<uint8_t, kSize>;
using ShortDescription = std::array<uint8_t, kShortSize>;

// What this phone offers
extern const ShortDescription kCapabilities;

// `chosen` tells the settings that the other device chose from what it can do.
// Returns nothing if the part that would be left out could matter.
std::optional<ShortDescription> shorten(const Description& description, bool chosen);
// Fills in stock's values for the part that was left out.
Description restore(const ShortDescription& shortened);

// Returns the settings for a device that offers or chose this, like stock.
std::optional<ShortDescription> choose(const ShortDescription& offered);
// The same with low latency. The encoder for lossless audio, which has 44.1 kHz,
// cannot do that, so stock changes to 48 kHz. Returns nothing if the sample rate
// would not be a different one, see AudioAdapter.cpp.
std::optional<ShortDescription> chooseLowLatency(const ShortDescription& offered);

uint32_t getSampleRate(const ShortDescription& settings);
bool isLowLatency(const ShortDescription& settings);

}  // namespace aptx_adaptive
