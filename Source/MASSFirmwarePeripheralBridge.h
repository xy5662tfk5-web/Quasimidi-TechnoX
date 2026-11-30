#pragma once

#include "MASSAudioEngine.h"
#include "TechnoX8032Machine.h"

#include <cstdint>

namespace technox {

// Bridges the executing IC4 bus into the currently installed M.A.S.S. voice
// backend. It forwards raw bytes and pin/mode snapshots only; an attached
// backend must explicitly opt into read responses before it can replace the
// 8032 machine's existing open-bus or XDATA fallback.
class MASSFirmwarePeripheralBridge final
    : public TechnoX8032Machine::ISoundHostPeripheral {
public:
    explicit MASSFirmwarePeripheralBridge(MASSAudioEngine& engine) noexcept
        : engine_(engine) {}

    std::uint8_t readRegister(
        const TechnoX8032Machine::SoundHostBusContext&,
        std::uint8_t) noexcept override {
        return 0xffu;
    }

    bool tryReadRegister(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint8_t registerIndex,
        std::uint8_t& value) noexcept override {
        auto* backend = engine_.backend();
        return backend != nullptr &&
            backend->tryReadFirmwareHostRegister(
                translate(context), registerIndex, value);
    }

    void writeRegister(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint8_t registerIndex,
        std::uint8_t value) noexcept override {
        if (auto* backend = engine_.backend())
            backend->writeFirmwareHostRegister(
                translate(context), registerIndex, value);
    }

    void writeCommandPacket(
        const TechnoX8032Machine::SoundCommandPacket& source) noexcept override {
        auto* backend = engine_.backend();
        if (backend == nullptr)
            return;
        MASSFirmwareHostCommandPacket packet{};
        for (std::size_t i = 0; i < packet.byteContext.size(); ++i)
            packet.byteContext[i] = translate(source.byteContext[i]);
        packet.bytes = source.bytes;
        packet.instructionPC = source.instructionPC;
        packet.returnPC = source.returnPC;
        packet.machineCycle = source.machineCycle;
        packet.eventSequence = source.eventSequence;
        packet.deviceIndex = source.deviceIndex;
        packet.port2 = source.port2;
        packet.port3 = source.port3;
        packet.soundBusMode = source.soundBusMode;
        packet.ic51Selected = source.ic51Selected;
        packet.soundDeviceResetReleased = source.soundDeviceResetReleased;
        backend->writeFirmwareHostCommandPacket(packet);
    }

    std::uint8_t readFF10DataPort(
        const TechnoX8032Machine::SoundHostBusContext&) noexcept override {
        return 0xffu;
    }

    bool tryReadFF10DataPort(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint8_t& value) noexcept override {
        auto* backend = engine_.backend();
        return backend != nullptr &&
            backend->tryReadFirmwareFF10DataPort(translate(context), value);
    }

    void writeFF10DataPort(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint8_t value) noexcept override {
        if (auto* backend = engine_.backend())
            backend->writeFirmwareFF10DataPort(translate(context), value);
    }

    bool readExternalSoundMemory(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint16_t address,
        std::uint8_t& value) noexcept override {
        auto* backend = engine_.backend();
        return backend != nullptr &&
            backend->tryReadFirmwareExternalSoundMemory(
                translate(context), address, value);
    }

    void writeExternalSoundMemory(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint16_t address,
        std::uint8_t value) noexcept override {
        if (auto* backend = engine_.backend())
            backend->writeFirmwareExternalSoundMemory(
                translate(context), address, value);
    }

    void onBusControlState(
        const TechnoX8032Machine::SoundHostBusContext& context,
        std::uint8_t previousPort2,
        std::uint8_t previousPort3,
        std::uint8_t previousSoundBusMode) noexcept override {
        if (auto* backend = engine_.backend())
            backend->onFirmwareBusControlState(
                translate(context), previousPort2, previousPort3,
                previousSoundBusMode);
    }

private:
    MASSAudioEngine& engine_;

    static MASSFirmwareHostBusContext translate(
        const TechnoX8032Machine::SoundHostBusContext& source) noexcept {
        MASSFirmwareHostBusContext result{};
        result.instructionPC = source.instructionPC;
        result.machineCycle = source.machineCycle;
        result.eventSequence = source.eventSequence;
        result.deviceIndex = source.deviceIndex;
        result.port2 = source.port2;
        result.port3 = source.port3;
        result.soundBusMode = source.soundBusMode;
        result.ic51Selected = source.ic51Selected;
        result.soundDeviceResetReleased = source.soundDeviceResetReleased;
        return result;
    }
};

} // namespace technox
