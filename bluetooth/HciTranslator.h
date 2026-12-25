/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

#include "AptxAdaptive.h"

// The Bluetooth stack only takes codecs from the audio HAL if the controller
// has version 1.04 of Android's HCI requirements, which starts them. The one in
// this phone has version 1.03, and starts aptX Adaptive with a command of
// Qualcomm's. This translates between the two.
class HciTranslator {
  public:
    using Packet = std::vector<uint8_t>;

    // The setting of stock's stack for the fast radio mode (QHS): a mask whose
    // bit 0 allows it for classic Bluetooth, or this if the controller decides
    static constexpr int kControllerDecides = 0xFF;

    explicit HciTranslator(int fastRadioMode = kControllerDecides)
        : mFastRadioMode(fastRadioMode) {}

    // What to do instead of passing on an event
    struct Event {
        std::optional<Packet> event = {};    // for the stack
        std::optional<Packet> command = {};  // for the controller
    };

    // Return what to pass on instead, if there has to be something else.
    std::optional<Packet> command(const Packet& packet);
    std::optional<Event> event(const Packet& packet);
    std::optional<Packet> dataToController(const Packet& packet);

    // The same, but there can be several packets, or none while one that comes
    // in parts is not complete.
    std::optional<std::vector<Packet>> dataFromController(const Packet& packet);

  private:
    std::optional<Event> commandComplete(const Packet& packet);
    Event addCommands(std::deque<Packet> commands, const Packet& answer);
    std::optional<Packet> shorten(const Packet& packet);

    const int mFastRadioMode;
    std::mutex mLock;
    // The controller reports the connection quality like in version 1.03.
    bool mOldQualityReport = false;
    // What the next answers from the controller have to be translated to
    uint8_t mOffloadCommand = 0;
    bool mLowLatency = false;  // The mode of the codec that starts
    bool mQualityReportCommand = false;
    // Commands that we added, and what the stack gets once they are answered
    std::deque<Packet> mAddedCommands;
    Packet mHeldAnswer;
    // By connection
    std::map<uint16_t, Packet> mIncomplete;
    // Settings that the other device chose, as the stack knows them and in full.
    // The other device may ask for them.
    aptx_adaptive::ShortDescription mChosen = {};
    aptx_adaptive::Description mChosenInFull = {};
};
