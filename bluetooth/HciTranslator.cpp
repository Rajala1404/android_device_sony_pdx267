/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "bluetooth_hci_adapter"

#include "HciTranslator.h"

#include <log/log.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>

#include "AptxAdaptive.h"

using aptx_adaptive::kCodecId;
using aptx_adaptive::kVendorId;

namespace {

using Packet = HciTranslator::Packet;

constexpr uint8_t kDisconnected = 0x05;
constexpr uint8_t kCommandComplete = 0x0E;
constexpr uint8_t kCommandStatus = 0x0F;
constexpr uint8_t kVendorEvent = 0xFF;

constexpr uint8_t kSuccess = 0x00;

// Commands of Android's HCI requirements
constexpr uint16_t kGetVendorCapabilities = 0xFD53;
constexpr uint16_t kOffload = 0xFD5D;
constexpr uint16_t kQualityReport = 0xFD5E;

constexpr uint8_t kStartOffloadV2 = 0x03;
constexpr uint8_t kStopOffloadV2 = 0x04;

// Commands of Qualcomm's that stock uses
constexpr uint16_t kQualcommOffload = 0xFC0A;
constexpr uint8_t kQualcommStart = 0x0A;
constexpr uint8_t kQualcommStop = 0x05;
constexpr uint8_t kQualcommSetMode = 0x13;
constexpr uint16_t kQualcommLink = 0xFC51;
constexpr uint8_t kQualcommSetFastMode = 0x01;
constexpr uint8_t kQualcommSetReports = 0x0F;

constexpr uint8_t kQualcommLinkEvent = 0x51;

constexpr uint16_t kVersion103 = 0x0103;
constexpr uint16_t kVersion104 = 0x0104;

constexpr std::array<uint8_t, 6> kCodec = {
        kVendorId, kVendorId >> 8, kVendorId >> 16, kVendorId >> 24, kCodecId, kCodecId >> 8,
};

uint16_t get16(const Packet& packet, size_t position) {
    return packet[position] | packet[position + 1] << 8;
}

void put16(Packet* packet, size_t position, uint16_t value) {
    (*packet)[position] = value;
    (*packet)[position + 1] = value >> 8;
}

bool isCodec(const Packet& packet, size_t position) {
    return packet.size() >= position + kCodec.size() &&
           std::equal(kCodec.begin(), kCodec.end(), packet.begin() + position);
}

Packet makeCommand(uint16_t opcode, std::initializer_list<uint8_t> parameters) {
    Packet packet = {static_cast<uint8_t>(opcode), static_cast<uint8_t>(opcode >> 8),
                     static_cast<uint8_t>(parameters.size())};
    packet.insert(packet.end(), parameters);
    return packet;
}

// Data packets, the L2CAP packets in them, and the AVDTP signals in those. This
// is how the two devices agree on a codec.
namespace data {

constexpr size_t kHeaderSize = 4;
constexpr size_t kSignal = 8;       // After the header of the L2CAP packet
constexpr size_t kMaxSignal = 256;  // Those with a codec are far smaller.

constexpr uint8_t kContinuation = 0x01;
constexpr uint16_t kFirstDynamicChannel = 0x0040;

constexpr uint8_t kSignalCommand = 0x00;
constexpr uint8_t kSignalAccept = 0x02;

constexpr uint8_t kGetCapabilities = 0x02;
constexpr uint8_t kSetConfiguration = 0x03;
constexpr uint8_t kGetConfiguration = 0x04;
constexpr uint8_t kReconfigure = 0x05;
constexpr uint8_t kGetAllCapabilities = 0x0C;

constexpr uint8_t kMediaCodec = 0x07;
constexpr uint8_t kAudio = 0x00;
constexpr uint8_t kVendorCodec = 0xFF;

uint16_t connection(const Packet& packet) { return get16(packet, 0) & 0x0FFF; }
bool isContinuation(const Packet& packet) { return (packet[1] >> 4 & 0x03) == kContinuation; }
size_t completeSize(const Packet& packet) { return kSignal + get16(packet, kHeaderSize); }

struct Services {
    size_t position;
    bool chosen;  // The settings, and not what a device can do
};

// Finds where a signal lists what a device can do, or the settings.
std::optional<Services> findServices(const Packet& packet) {
    if (packet.size() < kSignal + 2 || isContinuation(packet)) return {};
    if (get16(packet, 2) != packet.size() - kHeaderSize) return {};
    if (get16(packet, kHeaderSize + 2) < kFirstDynamicChannel) return {};
    if (packet.size() > completeSize(packet) || completeSize(packet) > kMaxSignal) return {};

    // The transaction is in the upper half. Signals in parts have a type here.
    const uint8_t type = packet[kSignal] & 0x0F;
    const uint8_t signal = packet[kSignal + 1];
    if (type == kSignalCommand) {
        if (signal == kSetConfiguration) return Services{kSignal + 4, true};
        if (signal == kReconfigure) return Services{kSignal + 3, true};
    } else if (type == kSignalAccept) {
        if (signal == kGetCapabilities) return Services{kSignal + 2, false};
        if (signal == kGetAllCapabilities) return Services{kSignal + 2, false};
        if (signal == kGetConfiguration) return Services{kSignal + 2, true};
    }
    return {};
}

// Finds a description of aptX Adaptive with this size.
std::optional<size_t> findDescription(const Packet& packet, size_t services, size_t size) {
    std::optional<size_t> description;
    size_t position = services;
    while (position + 2 <= packet.size()) {
        const uint8_t category = packet[position];
        const size_t end = position + 2 + packet[position + 1];
        if (end > packet.size()) return {};
        const size_t start = position + 4 + kCodec.size();
        if (category == kMediaCodec && end == start + size && packet[position + 2] == kAudio &&
            packet[position + 3] == kVendorCodec && isCodec(packet, position + 4)) {
            description = start;
        }
        position = end;
    }
    if (position != packet.size()) return {};
    return description;
}

std::string toString(const aptx_adaptive::Description& description) {
    std::string result;
    for (const uint8_t byte : description) {
        char hex[4];
        snprintf(hex, sizeof(hex), "%02x ", byte);
        result += hex;
    }
    return result;
}

template <typename Description>
Packet replaceDescription(const Packet& packet, size_t position, size_t oldSize,
                          const Description& description) {
    Packet result(packet.begin(), packet.begin() + position);
    result.insert(result.end(), description.begin(), description.end());
    result.insert(result.end(), packet.begin() + position + oldSize, packet.end());
    put16(&result, 2, result.size() - kHeaderSize);
    put16(&result, kHeaderSize, result.size() - kSignal);
    result[position - kCodec.size() - 3] = 2 + kCodec.size() + description.size();
    return result;
}

}  // namespace data

// Android's command only names the connection. What the codec needs is in the
// part that the audio HAL adds, see AudioAdapter.cpp.
std::optional<Packet> startAptxAdaptive(const Packet& packet, bool* lowLatency) {
    constexpr size_t kAdded = 14;
    constexpr size_t kAddedSize = kCodec.size() + aptx_adaptive::kShortSize;
    if (packet.size() != kAdded + kAddedSize || packet[kAdded - 1] != kAddedSize) return {};
    if (!isCodec(packet, kAdded)) return {};

    aptx_adaptive::ShortDescription shortened;
    std::copy_n(packet.begin() + kAdded + kCodec.size(), shortened.size(), shortened.begin());
    const auto settings = aptx_adaptive::restore(shortened);
    *lowLatency = aptx_adaptive::isLowLatency(shortened);

    constexpr uint8_t kAptxAdaptive = 0x0A;
    const uint32_t sampleRate = aptx_adaptive::getSampleRate(shortened);
    const uint8_t rate = sampleRate == 44100 ? 0x01 : 0x02;
    constexpr uint16_t kMediaHeaderSize = 12;
    const uint16_t mtu = get16(packet, 9) + kMediaHeaderSize;
    // The same bytes that stock sends, also where their meaning is not known
    Packet command = makeCommand(
            kQualcommOffload,
            {kQualcommStart, kAptxAdaptive, 0x00, kAptxAdaptive, 0x00, 0x00, 0x00,
             /* copy protection */ packet[11], 0x02, rate, 0x00,
             /* connection */ packet[4], packet[5], /* channel */ packet[6], packet[7],
             static_cast<uint8_t>(mtu), static_cast<uint8_t>(mtu >> 8), 0x01, 0x00, 0x00, 0x96,
             0x00});
    command.push_back(2 + kCodec.size() + settings.size());
    command.push_back(data::kAudio);
    command.push_back(data::kVendorCodec);
    command.insert(command.end(), kCodec.begin(), kCodec.end());
    command.insert(command.end(), settings.begin(), settings.end());
    command.push_back(0x00);
    command[2] = command.size() - 3;
    ALOGI("Starting aptX Adaptive with %u Hz and %s on connection 0x%03x", sampleRate,
          *lowLatency ? "low latency" : "high quality", get16(packet, 4) & 0x0FFF);
    return command;
}

}  // namespace

std::optional<Packet> HciTranslator::command(const Packet& packet) {
    if (packet.size() < 4) return {};

    std::lock_guard lock(mLock);
    if (get16(packet, 0) == kOffload) {
        std::optional<Packet> translated;
        if (packet[3] == kStartOffloadV2) {
            translated = startAptxAdaptive(packet, &mLowLatency);
        } else if (packet[3] == kStopOffloadV2) {
            translated = makeCommand(kQualcommOffload, {kQualcommStop, 0x00});
        }
        if (translated) mOffloadCommand = packet[3];
        return translated;
    }

    // Version 1.04 added a number to this command, and to its answer.
    constexpr size_t kQualityReportSize = 22;
    if (get16(packet, 0) == kQualityReport && mOldQualityReport &&
        packet.size() == kQualityReportSize) {
        Packet old(packet.begin(), packet.end() - 4);
        old[2] = old.size() - 3;
        // It also added the reports on energy and radio statistics.
        constexpr uint16_t kNewReports = 0x0320;
        put16(&old, 4, get16(old, 4) & ~kNewReports);
        mQualityReportCommand = true;
        return old;
    }
    return {};
}

// The stack waits for the answer to its command, so there is never another one
// on the way.
HciTranslator::Event HciTranslator::addCommands(std::deque<Packet> commands, const Packet& answer) {
    mAddedCommands = std::move(commands);
    mHeldAnswer = answer;
    return Event{.command = mAddedCommands.front()};
}

std::optional<HciTranslator::Event> HciTranslator::commandComplete(const Packet& packet) {
    constexpr size_t kStatus = 5;
    if (packet.size() <= kStatus) return {};

    switch (get16(packet, 3)) {
        case kGetVendorCapabilities: {
            constexpr size_t kVersion = 14;
            constexpr size_t kOffloadV2 = 30;
            if (packet[kStatus] != kSuccess || packet.size() < kOffloadV2) return {};
            const uint16_t version = get16(packet, kVersion);
            if (version < kVersion103) return {};

            mOldQualityReport = version < kVersion104;
            Packet capabilities = packet;
            put16(&capabilities, kVersion, std::max(version, kVersion104));
            if (capabilities.size() == kOffloadV2) capabilities.push_back(0);
            capabilities[kOffloadV2] = 1;
            capabilities[1] = capabilities.size() - 2;

            // Lossless audio needs a fast radio mode. Like on stock, the
            // controller decides about it unless there is a setting. Let it
            // report the mode, for the log.
            std::deque<Packet> commands;
            if (mFastRadioMode != kControllerDecides) {
                constexpr uint8_t kClassic = 0x00;
                const uint8_t mode = mFastRadioMode & 1 ? 0x03 : 0x04;
                commands.push_back(
                        makeCommand(kQualcommLink, {kQualcommSetFastMode, kClassic, mode}));
            }
            commands.push_back(makeCommand(kQualcommLink, {kQualcommSetReports, 0x4A, 0x02, 0x00,
                                                           0x00, 0x00, 0x00, 0x00, 0x00}));
            return addCommands(std::move(commands), capabilities);
        }
        case kQualcommOffload: {
            if (mOffloadCommand == 0) return {};
            Packet answer(packet.begin(), packet.begin() + kStatus + 1);
            put16(&answer, 3, kOffload);
            answer.push_back(mOffloadCommand);
            answer[1] = answer.size() - 2;
            const uint8_t command = std::exchange(mOffloadCommand, 0);
            if (command != kStartOffloadV2 || packet[kStatus] != kSuccess) {
                return Event{.event = answer};
            }
            const uint8_t mode = mLowLatency ? 0x20 : 0x10;
            return addCommands({makeCommand(kQualcommOffload,
                                            {kQualcommSetMode, 0x01, 0x05, 0x02, 0x00, mode})},
                               answer);
        }
        case kQualityReport: {
            constexpr size_t kAnswerSize = 18;
            if (!mQualityReportCommand) return {};
            mQualityReportCommand = false;
            if (packet.size() != kAnswerSize) return {};
            Packet answer = packet;
            answer.insert(answer.end(), 4, 0);
            answer[1] = answer.size() - 2;
            return Event{.event = answer};
        }
        default:
            return {};
    }
}

std::optional<HciTranslator::Event> HciTranslator::event(const Packet& packet) {
    if (packet.size() < 3) return {};

    std::lock_guard lock(mLock);
    if (packet[0] == kCommandComplete || packet[0] == kCommandStatus) {
        const size_t opcode = packet[0] == kCommandComplete ? 3 : 4;
        const size_t status = packet[0] == kCommandComplete ? 5 : 2;
        if (packet.size() < opcode + 2) return {};
        if (!mAddedCommands.empty() && get16(packet, opcode) == get16(mAddedCommands.front(), 0)) {
            // Go on, whatever the controller says to our command.
            if (packet.size() <= status || packet[status] != kSuccess) {
                ALOGW("The controller refuses command 0x%04x 0x%02x", get16(packet, opcode),
                      mAddedCommands.front()[3]);
            }
            mAddedCommands.pop_front();
            if (!mAddedCommands.empty()) return Event{.command = mAddedCommands.front()};
            // The stack may send as many commands as the controller takes now.
            mHeldAnswer[2] = packet[opcode - 1];
            return Event{.event = std::exchange(mHeldAnswer, {})};
        }
    }

    switch (packet[0]) {
        case kCommandComplete:
            return commandComplete(packet);
        case kCommandStatus: {
            constexpr size_t kOpcode = 4;
            if (get16(packet, kOpcode) != kQualcommOffload || mOffloadCommand == 0) return {};
            mOffloadCommand = 0;
            Packet answer = packet;
            put16(&answer, kOpcode, kOffload);
            return Event{.event = answer};
        }
        case kDisconnected:
            if (packet.size() >= 5) mIncomplete.erase(get16(packet, 3) & 0x0FFF);
            return {};
        case kVendorEvent: {
            if (packet[2] == kQualcommLinkEvent) {
                constexpr uint8_t kRadioMode = 0x01;
                if (packet.size() >= 8 && packet[3] == kRadioMode) {
                    const bool fast = packet[4] == kSuccess && packet[7] == 0x01;
                    ALOGI("Fast radio mode (QHS) of connection 0x%03x: %s, status 0x%02x",
                          get16(packet, 5) & 0x0FFF, fast ? "on" : "off", packet[4]);
                }
                return Event{};  // The stack does not know these.
            }

            // Version 1.04 added six bytes to what these reports have in common.
            constexpr uint8_t kQualityReportEvent = 0x58;
            constexpr std::array<uint8_t, 6> kReports = {0x01, 0x02, 0x03, 0x04, 0x07, 0x08};
            constexpr size_t kAdded = 3 + 79;
            if (!mOldQualityReport || packet[2] != kQualityReportEvent) return {};
            if (packet.size() < kAdded || packet.size() > 2 + UINT8_MAX - 6) return {};
            if (std::find(kReports.begin(), kReports.end(), packet[3]) == kReports.end()) return {};
            Packet report = packet;
            report.insert(report.begin() + kAdded, 6, 0);
            report[1] = report.size() - 2;
            return Event{.event = report};
        }
        default:
            return {};
    }
}

// Shortens a description of aptX Adaptive for the stack.
std::optional<Packet> HciTranslator::shorten(const Packet& packet) {
    const auto services = data::findServices(packet);
    if (!services) return {};
    aptx_adaptive::Description description;
    const auto position = data::findDescription(packet, services->position, description.size());
    if (!position) return {};
    std::copy_n(packet.begin() + *position, description.size(), description.begin());
    const auto shortened = aptx_adaptive::shorten(description, services->chosen);
    ALOGI("The other device %s aptX Adaptive: %s%s", services->chosen ? "chose" : "offers",
          data::toString(description).c_str(), shortened ? "" : "(unknown)");
    if (!shortened) return {};
    if (services->chosen) {
        mChosen = *shortened;
        mChosenInFull = description;
    }
    return data::replaceDescription(packet, *position, description.size(), *shortened);
}

std::optional<Packet> HciTranslator::dataToController(const Packet& packet) {
    const auto services = data::findServices(packet);
    if (!services) return {};
    aptx_adaptive::ShortDescription shortened;
    const auto position = data::findDescription(packet, services->position, shortened.size());
    if (!position) return {};
    std::copy_n(packet.begin() + *position, shortened.size(), shortened.begin());

    std::lock_guard lock(mLock);
    // Nothing that this phone offers or chose looks like mChosen.
    const auto description =
            shortened == mChosen ? mChosenInFull : aptx_adaptive::restore(shortened);
    return data::replaceDescription(packet, *position, shortened.size(), description);
}

std::optional<std::vector<Packet>> HciTranslator::dataFromController(const Packet& packet) {
    if (packet.size() < data::kHeaderSize) return {};

    std::lock_guard lock(mLock);
    const auto incomplete = mIncomplete.find(data::connection(packet));

    if (data::isContinuation(packet)) {
        if (incomplete == mIncomplete.end()) return {};
        Packet& whole = incomplete->second;
        whole.insert(whole.end(), packet.begin() + data::kHeaderSize, packet.end());
        put16(&whole, 2, whole.size() - data::kHeaderSize);
        if (whole.size() < data::completeSize(whole)) return std::vector<Packet>{};

        std::vector<Packet> packets;
        packets.push_back(shorten(whole).value_or(whole));
        mIncomplete.erase(incomplete);
        return packets;
    }

    std::vector<Packet> packets;
    if (incomplete != mIncomplete.end()) {
        // Something is missing. The stack knows what to do then.
        packets.push_back(std::move(incomplete->second));
        mIncomplete.erase(incomplete);
    }

    if (data::findServices(packet) && packet.size() < data::completeSize(packet)) {
        mIncomplete.emplace(data::connection(packet), packet);
        return packets;
    }

    const auto shortened = shorten(packet);
    if (packets.empty() && !shortened) return {};
    packets.push_back(shortened.value_or(packet));
    return packets;
}
