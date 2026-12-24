/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

// The Bluetooth stack only takes codecs from the audio HAL if the controller
// has version 1.04 of Android's HCI requirements, which starts them. The one in
// this phone has version 1.03, and starts aptX Adaptive with a command of
// Qualcomm's. This translates between the two.
class HciTranslator {
  public:
    using Packet = std::vector<uint8_t>;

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
    Event addCommand(const Packet& command, const Packet& answer);

    std::mutex mLock;
    // The controller reports the connection quality like in version 1.03.
    bool mOldQualityReport = false;
    // What the next answers from the controller have to be translated to
    uint8_t mOffloadCommand = 0;
    bool mQualityReportCommand = false;
    // A command that we added, and what the stack gets once that is answered
    uint16_t mAddedCommand = 0;
    Packet mHeldAnswer;
    // By connection
    std::map<uint16_t, Packet> mIncomplete;
};
