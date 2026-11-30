#pragma once
#include <JuceHeader.h>
#include "TechnoXPartModel.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace technox {
struct OpaqueSysExBlock {
    std::uint8_t blockSelector = 0;
    std::vector<std::uint8_t> completeMessage; // Original F0...F7 bytes, including unknown fields.
};

struct Performance {
    std::uint8_t sourceIndex = 0;
    std::string name;
    OpaqueSysExBlock nameBlock;
    OpaqueSysExBlock commonBlock;
    std::array<OpaqueSysExBlock, 4> parts;
    // Typed, lossless views of stored Parts 13..16; opaque frames remain authoritative.
    std::array<PartEditModel, 4> partModels{};

    PartEditModel makePartEditModel(std::size_t partIndex) const {
        return partIndex < partModels.size() ? partModels[partIndex] : PartEditModel{};
    }
    const PartEditModel* partModel(std::size_t partIndex) const noexcept {
        return partIndex < partModels.size() ? &partModels[partIndex] : nullptr;
    }
};

class PerformanceBank {
public:
    static constexpr std::size_t kExpectedPerformances = 50;
    static constexpr std::size_t kFramesPerPerformance = 6;
    static constexpr std::size_t kExpectedFrames = kExpectedPerformances * kFramesPerPerformance;

    // Direct import of concatenated F0...F7 messages. Payload bytes are not rewritten.
    bool loadFromSysEx(const void* sysexBytes, std::size_t byteCount) {
        if (sysexBytes == nullptr || byteCount == 0)
            return false;
        const auto* bytes = static_cast<const std::uint8_t*>(sysexBytes);
        std::vector<std::vector<std::uint8_t>> frames;
        frames.reserve(kExpectedFrames);
        std::size_t cursor = 0;
        while (cursor < byteCount) {
            if (bytes[cursor] != 0xf0u)
                return false;
            const auto frameStart = cursor++;
            while (cursor < byteCount && bytes[cursor] != 0xf7u) {
                if ((bytes[cursor] & 0x80u) != 0u)
                    return false;
                ++cursor;
            }
            if (cursor >= byteCount)
                return false;
            frames.emplace_back(bytes + frameStart, bytes + cursor + 1u);
            ++cursor;
            if (frames.size() > kExpectedFrames)
                return false;
        }
        return loadFromFrames(std::move(frames));
    }

    // Compatibility loader; both paths use the same strict frame validator.
    bool loadFromMidi(const void* midiBytes, int byteCount) {
        if (midiBytes == nullptr || byteCount <= 0)
            return false;
        juce::MemoryInputStream input(midiBytes, static_cast<std::size_t>(byteCount), false);
        juce::MidiFile midi;
        if (!midi.readFrom(input, false))
            return false;

        std::vector<std::vector<std::uint8_t>> frames;
        for (int trackIndex = 0; trackIndex < midi.getNumTracks(); ++trackIndex) {
            const auto* track = midi.getTrack(trackIndex);
            if (track == nullptr)
                continue;
            for (int eventIndex = 0; eventIndex < track->getNumEvents(); ++eventIndex) {
                const auto* event = track->getEventPointer(eventIndex);
                if (event == nullptr || !event->message.isSysEx())
                    continue;
                const auto* payload = event->message.getSysExData();
                const int payloadSize = event->message.getSysExDataSize();
                if (payload == nullptr || payloadSize < 0)
                    return false;
                std::vector<std::uint8_t> raw;
                raw.reserve(static_cast<std::size_t>(payloadSize) + 2u);
                raw.push_back(0xf0u);
                raw.insert(raw.end(), payload, payload + payloadSize);
                raw.push_back(0xf7u);
                frames.push_back(std::move(raw));
            }
        }
        return loadFromFrames(std::move(frames));
    }

    std::size_t count() const noexcept { return records_.size(); }
    std::size_t selectedIndex() const noexcept {
        return selected_.load(std::memory_order_acquire);
    }
    const Performance* current() const noexcept {
        const auto index = selectedIndex();
        return index < records_.size() ? &records_[index] : nullptr;
    }
    const Performance* at(std::size_t index) const noexcept {
        return index < records_.size() ? &records_[index] : nullptr;
    }
    bool select(std::size_t index) noexcept {
        if (index >= records_.size())
            return false;
        selected_.store(index, std::memory_order_release);
        return true;
    }
    bool selectSourceIndex(std::uint8_t sourceIndex) noexcept {
        for (std::size_t index = 0; index < records_.size(); ++index) {
            if (records_[index].sourceIndex == sourceIndex)
                return select(index);
        }
        return false;
    }

private:
    bool loadFromFrames(std::vector<std::vector<std::uint8_t>> frames) {
        if (frames.size() != kExpectedFrames)
            return false;
        std::vector<Performance> parsed;
        parsed.reserve(kExpectedPerformances);
        constexpr std::array<std::uint8_t, 5> header{{0xf0, 0x3f, 0x00, 0x22, 0x44}};
        constexpr std::array<std::uint8_t, 6> types{{0x05, 0x00, 0x01, 0x02, 0x03, 0x04}};
        constexpr std::array<std::size_t, 6> sizes{{17, 74, 33, 33, 33, 33}};

        for (std::size_t record = 0; record < kExpectedPerformances; ++record) {
            const auto base = record * kFramesPerPerformance;
            const auto& nameFrame = frames[base];
            if (nameFrame.size() != sizes[0])
                return false;
            const auto sourceIndex = nameFrame[5];
            if (sourceIndex != static_cast<std::uint8_t>(record + 5u))
                return false;

            for (std::size_t block = 0; block < kFramesPerPerformance; ++block) {
                const auto& frame = frames[base + block];
                if (frame.size() != sizes[block] || frame.back() != 0xf7u ||
                    !std::equal(header.begin(), header.end(), frame.begin()) ||
                    frame[5] != sourceIndex || frame[6] != types[block])
                    return false;
                for (std::size_t byte = 1; byte + 1u < frame.size(); ++byte)
                    if (frame[byte] > 0x7fu)
                        return false;
            }

            Performance performance;
            performance.sourceIndex = sourceIndex;
            performance.name.assign(nameFrame.begin() + 8, nameFrame.begin() + 16);
            while (!performance.name.empty() &&
                   (performance.name.back() == ' ' || performance.name.back() == '\0'))
                performance.name.pop_back();
            performance.nameBlock = {types[0], nameFrame};
            performance.commonBlock = {types[1], frames[base + 1u]};

            for (std::size_t part = 0; part < performance.parts.size(); ++part) {
                performance.parts[part] = {types[part + 2u], frames[base + part + 2u]};
                if (!performance.partModels[part].load(performance.parts[part].completeMessage))
                    return false;
                if (performance.partModels[part].sourcePerformanceIndex() != sourceIndex ||
                    performance.partModels[part].partNumber() != 13u + part)
                    return false;
            }
            parsed.push_back(std::move(performance));
        }

        // Replace state only after every frame and every typed Part has passed.
        records_ = std::move(parsed);
        selected_.store(0, std::memory_order_release);
        return true;
    }

    std::vector<Performance> records_;
    std::atomic<std::size_t> selected_{0};
};
} // namespace technox
