#pragma once

#include "MASSResourceROM.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

// This planner is deliberately downstream of firmware interpretation. Its
// inputs are register/flag snapshots captured at exact IC4 handler boundaries;
// it does not turn IC51 bytes directly into guessed SAM9407 register writes.
enum class MASSFirmwarePacketPlanStatus : std::uint8_t {
    ready,
    commandStreamExhausted,
    fillerSlotOnly,
    streamAdvanceOnly,
    recordWriteReady,
    extendedBranchSuppressed,
    requiresPitchHandlerState,
    requiresConditionalHandlerState,
    invalidCommand
};

struct MASSFirmwareCommandBoundaryState {
    // RAM[0x2B] carries the firmware's current parameter/slot selector here.
    // Its physical DSP meaning is intentionally not assigned.
    std::uint8_t ram2B = 0;

    // P2-selected XDATA page and current low-byte output-record offset
    // used by the 0x1BEF marker-record path (RAM[0x2D] / RAM[0x2E]).
    std::uint8_t ram2D = 0;
    std::uint8_t ram2E = 0;

    // Firmware flag bits as observed at the command-handler boundary.
    bool flag08 = false;
    bool flag0A = false;
    bool flag0C = false;

    // State after the handler's transformations, at 0x20CC..0x210B packet
    // construction. These are IC4 register values, not inferred DSP fields.
    std::array<std::uint8_t, 3> recordTail{};
    std::uint8_t r2 = 0;
    std::uint8_t r3 = 0;
    std::uint8_t r4 = 0;
    std::uint8_t r5 = 0;
    std::uint8_t r6 = 0;
    std::uint8_t r7 = 0;

    // Values read from the direct-RAM operands used by handler 0x2301.
    std::uint8_t direct02 = 0;
    std::uint8_t direct07 = 0;
};

struct MASSFirmwarePlannedPacket {
    std::array<std::uint8_t, 4> bytes{};
    // IC4 helper 0x0DB7 copies outgoing R4.7 into internal bit 0x0C.
    bool setsInternalBit0C = false;
};

struct MASSFirmwarePacketPlan {
    MASSFirmwarePacketPlanStatus status = MASSFirmwarePacketPlanStatus::invalidCommand;
    std::array<MASSFirmwarePlannedPacket, 3> packets{};
    std::uint8_t packetCount = 0;

    // 0x1BEF writes a marker-prefixed memory record, not a 0x0DB7 packet.
    bool writesRecord = false;
    std::uint8_t recordPage = 0;
    std::uint8_t recordOffset = 0;
    std::array<std::uint8_t, 4> recordBytes{};

    // Common 0x19C2 continuation: RAM[0x2B] increments and RAM[0x2E]
    // advances by one eight-byte destination-record stride.
    bool advancesRecordWalker = false;
    std::uint8_t nextRam2B = 0;
    std::uint8_t nextRam2E = 0;

    bool finalInternalBit0C = false;

    bool ready() const noexcept {
        return status == MASSFirmwarePacketPlanStatus::ready;
    }
};

// Connects decoded IC51 stream command kinds to the packet builders whose
// byte ordering and masks have already been recovered from IC4. This is a
// packetization layer only: pitch records still require their full 1C61/
// pitch-handler snapshot, and no output packet is assigned SAM9407 semantics.
class MASSFirmwareResourceCommandPlanner {
private:
    static void projectRecordWalkerAdvance(
        MASSFirmwarePacketPlan& plan,
        const MASSFirmwareCommandBoundaryState& state) noexcept {
        plan.advancesRecordWalker = true;
        plan.nextRam2B = static_cast<std::uint8_t>(state.ram2B + 1u);
        plan.nextRam2E = static_cast<std::uint8_t>(state.ram2E + 8u);
    }

public:
    static MASSFirmwarePacketPlan plan(
        const MASSResourceCommand& command,
        const MASSFirmwareCommandBoundaryState& state) noexcept {
        MASSFirmwarePacketPlan result{};
        // Commands that do not write through 0x0DB7 leave the phase latch as-is.
        result.finalInternalBit0C = state.flag0C;

        switch (command.kind) {
            case MASSResourceCommandKind::conditionalRecord: {
                if ((command.opcode & 0x38u) != 0x00u)
                    return result;

                if (!command.branchesToExtendedCommand) {
                    if (command.length != 4u)
                        return result;

                    if (state.flag0A) {
                        // IC4 0x1C2B takes the flag-0x0A edge to 0x1BEF.
                        // It writes [0x38,R2,R3,R4] into the current output
                        // record at XDATA page RAM[0x2D], offset RAM[0x2E].
                        // Byte +3 bit 3 does not select 0x224C on this edge.
                        result.writesRecord = true;
                        result.recordPage = state.ram2D;
                        result.recordOffset = state.ram2E;
                        result.recordBytes = {{
                            0x38u, command.bytes[1], command.bytes[2], command.bytes[3]
                        }};
                        projectRecordWalkerAdvance(result, state);
                        result.status = MASSFirmwarePacketPlanStatus::recordWriteReady;
                        return result;
                    }

                    // Ordinary 0x1C2B short path: byte +3 bit 3 is clear,
                    // the descriptor cursor advances, and no 0x0DB7 packet
                    // is emitted before the common 0x19C2 record stride.
                    if ((command.bytes[3] & 0x08u) != 0u)
                        return result;
                    projectRecordWalkerAdvance(result, state);
                    result.status = MASSFirmwarePacketPlanStatus::streamAdvanceOnly;
                    return result;
                }

                if (state.flag0A || command.length != 7u ||
                    (command.bytes[3] & 0x08u) == 0u)
                    return result;

                if (state.flag08) {
                    projectRecordWalkerAdvance(result, state);
                    result.status =
                        MASSFirmwarePacketPlanStatus::extendedBranchSuppressed;
                    return result;
                }
                MASSHardwareCommandPacket packet{};
                if (!MASSResourceHardwareCommandBuilder::buildConditionalExtendedPacket(
                        command, state.ram2B, false, packet))
                    return result;
                appendTransportPacket(result, packet);
                projectRecordWalkerAdvance(result, state);
                result.status = MASSFirmwarePacketPlanStatus::ready;
                return result;
            }

            case MASSResourceCommandKind::pitchParameter: {
                MASSPitchParameterRegisterFields decoded{};
                if (!MASSResourceCommandFieldDecoder::decodePitchParameter(
                        command, decoded))
                    return result;
                // Group 0x08 enters the pitch/interpolation path. Its required
                // pointer, table, slot and bus-derived input state is not
                // represented by this packet-boundary snapshot.
                result.status = MASSFirmwarePacketPlanStatus::requiresPitchHandlerState;
                return result;
            }

            case MASSResourceCommandKind::multiParameter: {
                MASSMultiParameterRegisterFields decoded{};
                if (!MASSResourceCommandFieldDecoder::decodeMultiParameter(
                        command, decoded))
                    return result;
                if (decoded.takesFillerPath()) {
                    result.status = MASSFirmwarePacketPlanStatus::fillerSlotOnly;
                    return result;
                }
                const auto sequence = MASS1EDDRecordPacketSequenceBuilder::build(
                    state.flag0A, state.ram2B, state.recordTail, state.flag0C,
                    state.r5, state.r6, state.r7,
                    state.r2, state.r3, state.r4);
                if (sequence.count == 0u ||
                    sequence.count > result.packets.size())
                    return result;
                for (std::size_t i = 0; i < sequence.count; ++i)
                    appendTransportPacket(result, sequence.packets[i]);
                result.status = MASSFirmwarePacketPlanStatus::ready;
                return result;
            }

            case MASSResourceCommandKind::emptyMultiParameter: {
                MASSMultiParameterRegisterFields decoded{};
                if (!MASSResourceCommandFieldDecoder::decodeMultiParameter(
                        command, decoded) || !decoded.takesFillerPath())
                    return result;
                result.status = MASSFirmwarePacketPlanStatus::fillerSlotOnly;
                return result;
            }

            case MASSResourceCommandKind::fourByteCommand: {
                MASSHardwareCommandPacket packet{};
                if (state.flag08) {
                    result.status = MASSFirmwarePacketPlanStatus::extendedBranchSuppressed;
                    return result;
                }
                if (!MASSResourceHardwareCommandBuilder::buildFourByteParameterPacket(
                        command, state.ram2B, false, packet))
                    return result;
                appendTransportPacket(result, packet);
                result.status = MASSFirmwarePacketPlanStatus::ready;
                return result;
            }

            case MASSResourceCommandKind::threePayloadCommand: {
                MASSHardwareCommandPacket packet{};
                if (!MASSResourceHardwareCommandBuilder::buildTerminalPacket(
                        command, state.ram2B, state.direct07, state.direct02, packet))
                    return result;
                appendTransportPacket(result, packet);
                result.status = MASSFirmwarePacketPlanStatus::ready;
                return result;
            }

            case MASSResourceCommandKind::marker:
                if (command.length != 1u || (command.opcode & 0x38u) != 0x38u)
                    return result;
                result.status = MASSFirmwarePacketPlanStatus::fillerSlotOnly;
                return result;

            case MASSResourceCommandKind::singleByteAdvance:
                if (command.length != 1u ||
                    ((command.opcode & 0x38u) != 0x28u &&
                     (command.opcode & 0x38u) != 0x30u))
                    return result;
                result.status = MASSFirmwarePacketPlanStatus::streamAdvanceOnly;
                return result;
        }

        return result;
    }

private:
    template <typename Packet>
    static void appendTransportPacket(
        MASSFirmwarePacketPlan& plan,
        const Packet& packet) noexcept {
        const auto transport = MASS0DB7PacketBuilder::build(
            packet.bytes[0], packet.bytes[1], packet.bytes[2], packet.bytes[3]);
        auto& destination = plan.packets[plan.packetCount];
        destination.bytes = transport.bytes;
        destination.setsInternalBit0C = transport.setsInternalBit0C;
        plan.finalInternalBit0C = transport.setsInternalBit0C;
        ++plan.packetCount;
    }
};

} // namespace technox
