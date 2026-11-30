#pragma once

#include "MASSFirmwareXDataPageMemory.h"
#include "MASSResourceROM.h"

#include <array>
#include <cstdint>

namespace technox {

// The 0x1EDD handler's final output stage, beginning at 0x2085. The projection
// stops at the four-byte external-window transactions: it does not assign
// those bytes to a particular sound IC or interpret them as DSP registers.
enum class MASS1EDDDescriptorOutputRoute : std::uint8_t {
    helper0DB7,
    directThreePacketPath
};

struct MASS1EDDDescriptorOutputInput {
    // Current P2/XDATA page (RAM[0x2D]) and record offset (RAM[0x2E]).
    std::uint8_t p2Page = 0;
    std::uint8_t recordOffset = 0;

    // State at the 0x2085 boundary.
    std::uint8_t ram2B = 0;
    std::uint8_t ram3E = 0;
    std::uint8_t direct04 = 0;
    std::uint8_t f0 = 0;

    bool internalBit0A = false;
    bool internalBit0D = false;
};

struct MASS1EDDDescriptorOutputResult {
    MASS1EDDDescriptorOutputRoute route =
        MASS1EDDDescriptorOutputRoute::helper0DB7;

    std::uint8_t recordFlagByte = 0;
    std::uint8_t r2 = 0;
    std::uint8_t r3 = 0;
    std::uint8_t r4 = 0;
    std::uint8_t r5 = 0;
    std::uint8_t r6 = 0;
    std::uint8_t r7 = 0;

    std::array<std::uint8_t, 3> recordTailOffsets{};
    std::array<std::uint8_t, 3> recordTailBytes{};
    bool readOptionalRecordTail = false;
    bool used0DB7 = false;
    bool usedDirectPortWrites = false;
    bool p2RestoredToRAM2D = false;
    bool finalInternalBit0C = false;

    MASS0DB7PacketResult helperPacket{};
    MASS1EDDRecordPacketSequence transactions{};
};

// Projects the actual 0x2092 fork and the downstream writes at 0x20CC..0x2125.
// Bit E2 here is ACC.2 from the byte read at P2:RAM[0x2E]; bit E7 is ACC.7.
// The normal arm emits two or three direct writes to XDATA 0x8000..0x8003.
// The alternate arm calls 0x0DB7 with A0=0x80, then restores P2 from RAM[0x2D].
class MASS1EDDDescriptorOutputProjection {
public:
    static constexpr std::uint16_t kExternalWindowBase = 0x8000u;

    static MASS1EDDDescriptorOutputResult execute(
        const MASSFirmwareXDataPageMemory& memory,
        const MASS1EDDDescriptorOutputInput& input) noexcept {
        MASS1EDDDescriptorOutputResult result{};

        // 0x2085..0x2091: snapshot the initial direct byte before R4 is
        // overwritten, then derive R4:R3 from the temporary F0 byte.
        result.r4 = rotateRight(swapNibbles(input.f0));
        result.r3 = static_cast<std::uint8_t>(result.r4 & 0xf8u);
        result.recordFlagByte = memory.read(input.p2Page, input.recordOffset);

        // JNB ACC.2,0x210F. The simple branch bypasses the three-block writer.
        if ((result.recordFlagByte & 0x04u) == 0u) {
            result.route = MASS1EDDDescriptorOutputRoute::helper0DB7;
            result.r2 = 0u;
            result.r5 = input.ram2B;
            result.r4 = static_cast<std::uint8_t>(result.r4 & 0x07u);
            if (input.internalBit0D)
                result.r4 = static_cast<std::uint8_t>(result.r4 | 0x80u);

            result.helperPacket = MASS0DB7PacketBuilder::build(
                result.r5, result.r2, result.r3, result.r4);
            result.transactions.count = 1u;
            result.transactions.packets[0].bytes = result.helperPacket.bytes;
            result.used0DB7 = true;
            result.p2RestoredToRAM2D = true;
            result.finalInternalBit0C = result.helperPacket.setsInternalBit0C;
            return result;
        }

        // 0x2095..0x209B: convert the saved direct-IRAM byte to R2 and
        // constrain the F0-derived R4 to its low three bits.
        result.route = MASS1EDDDescriptorOutputRoute::directThreePacketPath;
        result.r2 = static_cast<std::uint8_t>(
            rotateLeft(swapNibbles(input.direct04)) & 0x1fu);
        result.r4 = static_cast<std::uint8_t>(result.r4 & 0x07u);

        // 0x209E..0x20B5. RLC R3 feeds its old bit 7 into RLC R4.
        if (input.ram3E != 0u) {
            result.r5 = input.ram3E;
            result.r6 = static_cast<std::uint8_t>(
                (static_cast<unsigned>(result.r3) << 1u) & 0xfcu);
            result.r7 = static_cast<std::uint8_t>(
                (static_cast<unsigned>(result.r4) << 1u) |
                (result.r3 >> 7u));
            result.r3 = 0u;
            result.r4 = 0u;
        } else {
            result.r5 = 0u;
            result.r6 = 0u;
            result.r7 = 0u;
        }

        // 0x20B6..0x20C4 clears the software phase flag, then bit 0D
        // optionally sets it and ACC.7 in the outgoing R4 and R7 values.
        result.finalInternalBit0C = false;
        if (input.internalBit0D) {
            result.finalInternalBit0C = true;
            result.r4 = static_cast<std::uint8_t>(result.r4 | 0x80u);
            result.r7 = static_cast<std::uint8_t>(result.r7 | 0x80u);
        }

        // 0x20CC..0x20E8 is the optional record-derived transaction.
        std::array<std::uint8_t, 3> tail{};
        if (input.internalBit0A) {
            result.readOptionalRecordTail = true;
            auto offset = static_cast<std::uint8_t>(input.recordOffset - 0x0fu);
            for (std::size_t i = 0; i < tail.size(); ++i) {
                result.recordTailOffsets[i] = offset;
                tail[i] = memory.read(input.p2Page, offset);
                result.recordTailBytes[i] = tail[i];
                offset = static_cast<std::uint8_t>(offset + 1u);
            }
        }

        result.transactions = MASS1EDDRecordPacketSequenceBuilder::build(
            input.internalBit0A,
            input.ram2B,
            tail,
            result.finalInternalBit0C,
            result.r5,
            result.r6,
            result.r7,
            result.r2,
            result.r3,
            result.r4);
        result.usedDirectPortWrites = true;
        return result;
    }

private:
    static constexpr std::uint8_t swapNibbles(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(value) << 4u) | (value >> 4u));
    }

    static constexpr std::uint8_t rotateLeft(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(value) << 1u) | (value >> 7u));
    }

    static constexpr std::uint8_t rotateRight(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (value >> 1u) | (static_cast<unsigned>(value) << 7u));
    }
};

} // namespace technox
