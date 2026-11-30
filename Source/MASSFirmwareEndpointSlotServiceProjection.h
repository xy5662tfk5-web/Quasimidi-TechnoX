#pragma once

#include "MASSFirmwareEndpointSlotProjection.h"
#include "MASSResourceROM.h"

#include <cstdint>

namespace technox {

// Outcomes at the observed 0x0A57/0x0AAF/0x0AF3/0x0B3F boundaries.
// "directPage80Path" is intentionally a separate outcome from 0x0DB7;
// its read/modify/write protocol is not a mailbox packet.
enum class MASSFirmwareEndpointServiceStatus : std::uint8_t {
    returnedWithoutUpdate,
    page80DirectReadModifyWrite,
    page80PacketReady,
    page80ExtendedSlotPacketReady,
    page80PostServiceMarker,
    page80PostServiceRelease,
    malformedInput
};

struct MASSFirmwareEndpointSlotServiceInput {
    std::uint8_t page = 0;
    std::uint8_t slotBase = 0;
    std::uint8_t ram2B = 0;
    std::uint8_t ram30 = 0;

    // B enters 0x0A57 from the caller. The common 0x0D80 path leaves the
    // high byte from its second MUL AB here; a prior 0x1848 can replace it.
    std::uint8_t bRegister = 0;

    bool internalBit09 = false;
    bool internalBit07 = false;
    bool internalBit0C = false;
    bool internalBit0D = false;
    bool internalBit0A = false;
    bool internalBitE4 = false;
    // RAM[0x4A] is consumed by the shared 0x0BD1 post-service continuation.
    // Extended-slot execution replaces this with the value read at 0x0B00.
    std::uint8_t ram4A = 0;
    std::uint8_t ram2D = 0;
    // State consumed by the 0x03B1 slot-table/free-list helper.
    std::uint8_t ram46 = 0;
    std::uint8_t ram4B = 0;
    std::uint8_t ram4C = 0;
    std::uint8_t ram4D = 0;
    std::uint8_t directByte03 = 0;
    std::uint8_t directByte04 = 0;
    std::uint8_t slotIdentifierByteOffset = 0x44u;
};

struct MASSFirmwareEndpointPage80Write {
    std::uint8_t offset = 0;
    std::uint8_t value = 0;
};

struct MASSFirmwareEndpointSlotServiceResult {
    MASSFirmwareEndpointServiceStatus status =
        MASSFirmwareEndpointServiceStatus::malformedInput;

    std::uint8_t f0 = 0;
    std::uint8_t bRegister = 0;
    std::uint8_t r0 = 0;
    std::uint8_t r2 = 0;
    std::uint8_t r3 = 0;
    std::uint8_t r4 = 0;
    std::uint8_t r5 = 0;
    std::uint8_t directByte03 = 0;
    std::uint8_t directByte04 = 0;
    std::uint8_t directByte4A = 0;
    std::uint8_t computedPage80ByteOffset = 0;
    std::uint8_t computedPage80PageOffset = 0;

    bool comparedSlotPlusSeven = false;
    bool comparisonMismatch = false;
    bool called1848 = false;
    bool wroteSlotPlusSix = false;
    bool internalBit09 = false;
    bool internalBit07 = false;
    bool usedExtendedSlotPath = false;
    bool page80DirectPath = false;
    bool packetReady = false;
    bool internalBit0C = false;
    bool postServiceVisited = false;
    bool postServiceMarkerWritten = false;
    bool releaseCleanupTriggered = false;
    bool helper03B1Called = false;
    bool helper03B1Found = false;
    bool helper03B1ListWalkTerminated = false;
    std::uint8_t ram42Quotient = 0;
    std::uint8_t helper03B1ScanIndex = 0;
    std::uint16_t helper03B1ScanIterations = 0;
    std::uint16_t helper03B1ListWalkIterations = 0;
    std::uint8_t ram4B = 0;
    std::uint8_t ram4C = 0;
    std::uint8_t ram4D = 0;
    std::uint8_t page80R6 = 0;
    std::uint8_t page80R7 = 0;
    std::array<MASSFirmwareEndpointPage80Write, 10> page80Writes{};
    std::uint8_t page80WriteCount = 0;

    MASS1848Result last1848{};
    MASS0DB7PacketResult packet{};
};

// Executes the byte-level slot service following the 0x0D80 update.
// This is deliberately a firmware-state projection, not a sound-chip model.
class MASSFirmwareEndpointSlotServiceProjection {
public:
    static MASSFirmwareEndpointSlotServiceResult execute(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input) noexcept {
        MASSFirmwareEndpointSlotServiceResult result{};
        result.f0 = memory.read(input.page, add(input.slotBase, 1u));
        result.bRegister = input.bRegister;
        result.internalBit09 = input.internalBit09;
        result.internalBit07 = input.internalBit07;
        result.internalBit0C = input.internalBit0C;
        result.directByte03 = input.directByte03;
        result.directByte04 = input.directByte04;
        result.directByte4A = input.ram4A;
        result.ram4B = input.ram4B;
        result.ram4C = input.ram4C;
        result.ram4D = input.ram4D;

        const auto slot4 = memory.read(input.page, add(input.slotBase, 4u));
        if (slot4 != 0u) {
            const auto compareOffset = static_cast<std::uint8_t>(
                0x40u + input.ram30);
            const auto page20Value = memory.read(0x20u, compareOffset);
            const auto slot7 = memory.read(input.page, add(input.slotBase, 7u));
            result.comparedSlotPlusSeven = true;
            result.comparisonMismatch = (page20Value != slot7);
            if (result.comparisonMismatch) {
                result.last1848 = MASS1848Arithmetic::execute(
                    page20Value, slot4, result.f0);
                result.called1848 = true;
                result.f0 = result.last1848.value;
                result.bRegister = result.last1848.bRegister;
                result.internalBit09 = true;
            }
        }

        const auto slot3 = memory.read(input.page, add(input.slotBase, 3u));
        if (slot3 != 0u) {
            // 0x0AAF: R2=F0; R0=((slot+2 & 0x0C) RL)+4.
            const auto slot2 = memory.read(input.page, add(input.slotBase, 2u));
            const auto masked = static_cast<std::uint8_t>(slot2 & 0x0cu);
            const auto rotated = rotateLeft(masked);
            result.r0 = static_cast<std::uint8_t>(rotated + 4u);
            result.r2 = result.f0;

            auto multiplier = slot3;
            if ((multiplier & 0x80u) != 0u) {
                multiplier = static_cast<std::uint8_t>(0u - multiplier);
                if (multiplier == 0x80u)
                    multiplier = static_cast<std::uint8_t>(multiplier - 1u);
            }
            const auto product = static_cast<std::uint16_t>(
                static_cast<unsigned>(multiplier) * result.bRegister);
            result.bRegister = static_cast<std::uint8_t>(product >> 8u);
            result.r2 = static_cast<std::uint8_t>(
                static_cast<unsigned>(result.r2) - result.bRegister);

            result.f0 = memory.read(input.page, add(input.slotBase, 3u));
            result.r3 = memory.read(input.page, add(input.slotBase, 6u));
            const auto externalByte = memory.read(input.page, result.r0);
            if (externalByte != result.r3) {
                result.internalBit09 = true;
                memory.write(input.page, add(input.slotBase, 6u), externalByte);
                result.wroteSlotPlusSix = true;
            }

            result.last1848 = MASS1848Arithmetic::execute(
                externalByte, result.f0, result.r2);
            result.called1848 = true;
            result.f0 = result.last1848.value;
            result.bRegister = result.last1848.bRegister;

            const auto slot2After = memory.read(input.page, add(input.slotBase, 2u));
            if ((slot2After & 0x40u) != 0u)
                return executeExtended(memory, input, result);
            if (result.internalBit09)
                return prepareShortPacket(memory, input, result);
            result.status = MASSFirmwareEndpointServiceStatus::returnedWithoutUpdate;
            return result;
        }

        const auto slot2 = memory.read(input.page, add(input.slotBase, 2u));
        if ((slot2 & 0x40u) != 0u)
            return executeExtended(memory, input, result);
        if (result.internalBit09)
            return prepareShortPacket(memory, input, result);

        result.status = MASSFirmwareEndpointServiceStatus::returnedWithoutUpdate;
        return result;
    }

private:
    static constexpr std::uint8_t add(std::uint8_t base,
                                      unsigned offset) noexcept {
        return static_cast<std::uint8_t>(static_cast<unsigned>(base) + offset);
    }

    static constexpr std::uint8_t rotateLeft(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(value) << 1u) | (value >> 7u));
    }

    static constexpr std::uint8_t swapNibbles(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(value) << 4u) | (value >> 4u));
    }

    static constexpr std::uint8_t rotateRight(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (value >> 1u) | (static_cast<unsigned>(value) << 7u));
    }

    static MASSFirmwareEndpointSlotServiceResult prepareShortPacket(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result) noexcept {
        // 0x0A9D..0x0AAC: clear bit 09, SWAP/RR F0 to R4, derive R3,
        // mask direct byte 04, then set R2=0.
        result.internalBit09 = false;
        result.r4 = rotateRight(swapNibbles(result.f0));
        result.r3 = static_cast<std::uint8_t>(result.r4 & 0xf8u);
        result.directByte04 = static_cast<std::uint8_t>(
            result.directByte04 & 0x07u);
        result.r2 = 0;
        return preparePacketOrDirect(memory, input, result, false);
    }

    static MASSFirmwareEndpointSlotServiceResult executeExtended(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result) noexcept {
        result.usedExtendedSlotPath = true;
        const auto selector = static_cast<std::uint8_t>(
            memory.read(input.page, add(input.slotBase, 2u)) & 0x03u);
        // 0x0AF9..0x0AFF: SWAP A; RR A; ADD #0x35 gives 0x35,3D,45,4D.
        const auto lookupOffset = static_cast<std::uint8_t>(
            0x35u + static_cast<unsigned>(selector << 3u));
        result.directByte4A = memory.read(input.page, lookupOffset);
        const auto byteAtLookupMinusOne = memory.read(
            input.page, static_cast<std::uint8_t>(lookupOffset - 1u));
        const auto pageFB = memory.read(input.page, 0xfbu);

        // 0x0B05/0x0B0A test bit 7 of the two values; either sets internal 09.
        if ((byteAtLookupMinusOne & 0x80u) != 0u || (pageFB & 0x80u) != 0u)
            result.internalBit09 = true;

        if (!result.internalBit09) {
            // 0x0B11 jumps directly to 0x0BD4, bypassing only the 0x0BD1
            // bit-09 gate. Execute the common continuation from that point.
            return executePostService(memory, input, result, true);
        }

        // 0x0B16..0x0B1F: read +4? no semantic label is assigned; these
        // are three code-defined adjacent page bytes used to build R2/R3.
        result.r4 = result.f0;
        result.r3 = memory.read(
            input.page, static_cast<std::uint8_t>(lookupOffset - 2u));
        auto highNibble = static_cast<std::uint8_t>(
            memory.read(input.page, static_cast<std::uint8_t>(lookupOffset - 3u)) & 0xf0u);

        // 0x0B22..0x0B25 is XCHD A,@R1 where R1=0x03, then SWAP A.
        const auto directLowNibble = static_cast<std::uint8_t>(
            result.directByte03 & 0x0fu);
        const auto recordLowNibble = static_cast<std::uint8_t>(
            highNibble & 0x0fu);
        result.directByte03 = static_cast<std::uint8_t>(
            (result.directByte03 & 0xf0u) | recordLowNibble);
        highNibble = static_cast<std::uint8_t>(
            (highNibble & 0xf0u) | directLowNibble);
        result.r2 = swapNibbles(highNibble);
        result.r3 = static_cast<std::uint8_t>(
            swapNibbles(result.r3) & 0x0fu);

        // 0x0B2B..0x0B3E: two MUL AB operations and carry propagation.
        const auto product0 = static_cast<std::uint16_t>(
            static_cast<unsigned>(result.r4) * result.r2);
        result.r2 = static_cast<std::uint8_t>(product0 & 0xe0u);
        const auto product0High = static_cast<std::uint8_t>(product0 >> 8u);
        const auto product1 = static_cast<std::uint16_t>(
            static_cast<unsigned>(result.r4) * result.r3);
        const auto sumLow = static_cast<unsigned>(
            static_cast<std::uint8_t>(product1)) + product0High;
        result.r3 = static_cast<std::uint8_t>(sumLow);
        result.r4 = static_cast<std::uint8_t>(
            static_cast<std::uint8_t>(product1 >> 8u) + (sumLow > 0xffu ? 1u : 0u));
        return preparePacketOrDirect(memory, input, result, true);
    }


    static void writePage80(
        MASSFirmwareXDataPageMemory& memory,
        MASSFirmwareEndpointSlotServiceResult& result,
        std::uint8_t offset,
        std::uint8_t value) noexcept {
        memory.write(0x80u, offset, value);
        if (result.page80WriteCount < result.page80Writes.size()) {
            result.page80Writes[result.page80WriteCount++] = {offset, value};
        }
    }

    static MASSFirmwareEndpointSlotServiceResult executePage80Direct(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result) noexcept {
        // 0x0B5C..0x0B76 phase/control preamble:
        // bit0D=1 and bit0C=0 writes C0 to 0x8003 and sets bit0C;
        // bit0D=0 and bit0C=1 writes 40 to 0x8003 and clears bit0C.
        if (input.internalBit0D && !result.internalBit0C) {
            result.internalBit0C = true;
            writePage80(memory, result, 0x03u, 0xc0u);
        } else if (!input.internalBit0D && result.internalBit0C) {
            result.internalBit0C = false;
            writePage80(memory, result, 0x03u, 0x40u);
        }

        // 0x0B77 first writes RAM[0x2B]-1 to 0x8000, then later replaces it.
        writePage80(memory, result, 0x00u,
                    static_cast<std::uint8_t>(input.ram2B - 1u));

        // 0x0B7F..0x0B8D read 0x8002/0x8003 as a signed two-byte adjustment.
        const auto page80Byte2 = memory.read(0x80u, 0x02u);
        const auto negated2 = static_cast<std::uint16_t>(
            static_cast<std::uint8_t>(~page80Byte2)) + 1u;
        auto r6 = static_cast<std::uint8_t>(negated2);
        const bool carryFromNegate2 = negated2 > 0xffu;

        const auto page80Byte3 = memory.read(0x80u, 0x03u);
        const auto addend3 = static_cast<std::uint16_t>(
            static_cast<std::uint8_t>(~page80Byte3)) +
            (carryFromNegate2 ? 1u : 0u);
        auto r7 = static_cast<std::uint8_t>(addend3) & 0x07u;

        // 0x0B8E..0x0B95 add the computed three-byte value to R3:R4.
        const auto sum6 = static_cast<unsigned>(r6) + result.r3;
        r6 = static_cast<std::uint8_t>(sum6);
        const auto sum7 = static_cast<unsigned>(r7) + result.r4 +
                          (sum6 > 0xffu ? 1u : 0u);
        r7 = static_cast<std::uint8_t>(sum7) & 0x07u;

        // 0x0B96..0x0BA1 retains a nonzero R6 low-six-bit contribution.
        if (((r6 & 0xc0u) | r7) == 0u && (r6 & 0x3fu) != 0u)
            r6 = 0x40u;
        result.page80R6 = r6;
        result.page80R7 = r7;

        // 0x0BA3..0x0BA7 writes RAM[0x2B] to the command index.
        writePage80(memory, result, 0x00u, input.ram2B);

        // 0x0BA8..0x0BBB forms offset 1. E4 gates the E0 bias and the
        // carry which is consumed by the following RLC of R3.
        auto offset1 = static_cast<std::uint8_t>(
            (static_cast<unsigned>(r6) << 2u) & 0x03u);
        const auto r7Contribution = static_cast<std::uint8_t>(
            (static_cast<unsigned>(r7) << 2u) & 0x1cu);
        offset1 = static_cast<std::uint8_t>(offset1 + r7Contribution);
        bool carryToRlc = false;
        if (input.internalBitE4) {
            const auto biased = static_cast<unsigned>(offset1) + 0xe0u;
            offset1 = static_cast<std::uint8_t>(biased);
            carryToRlc = true;
        }
        writePage80(memory, result, 0x01u, offset1);

        // 0x0BBD..0x0BC2 performs RLC R3; ANL #FD; then writes offset 2.
        const auto carryFromR3 = (result.r3 & 0x80u) != 0u;
        const auto offset2 = static_cast<std::uint8_t>(
            ((static_cast<unsigned>(result.r3) << 1u) |
             (carryToRlc ? 1u : 0u)) & 0xfdu);
        writePage80(memory, result, 0x02u, offset2);

        // 0x0BC3..0x0BCD performs RLC R4, conditionally sets ACC.7,
        // clears ACC.6, and writes the fourth byte.
        auto offset3 = static_cast<std::uint8_t>(
            (static_cast<unsigned>(result.r4) << 1u) |
            (carryFromR3 ? 1u : 0u));
        if (input.internalBit0D)
            offset3 = static_cast<std::uint8_t>(offset3 | 0x80u);
        offset3 = static_cast<std::uint8_t>(offset3 & 0xbfu);
        writePage80(memory, result, 0x03u, offset3);
        return result;
    }

    static std::uint8_t readAbsoluteXData(
        const MASSFirmwareXDataPageMemory& memory,
        std::uint16_t address) noexcept {
        return memory.read(
            static_cast<std::uint8_t>(address >> 8u),
            static_cast<std::uint8_t>(address));
    }

    static MASSFirmwareEndpointSlotServiceResult executeHelper03B1(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result) noexcept {
        // 0x03B1..0x03DD scans the absolute XDATA list at 0x29D8.
        const std::uint8_t mask = result.ram42Quotient == 0u ? 0x20u :
            (result.ram42Quotient == 2u ? 0x80u : 0x40u);
        std::uint8_t remaining = static_cast<std::uint8_t>(input.ram46 / 3u);
        std::uint8_t scanIndex = 0u;
        std::uint16_t scanAddress = 0x29d8u;
        std::uint8_t matchedByte = 0u;

        // DJNZ executes after the first read. An initial zero therefore wraps
        // and permits 256 reads, exactly as the 8051 byte counter does.
        for (;;) {
            const auto value = readAbsoluteXData(memory, scanAddress);
            ++result.helper03B1ScanIterations;
            if ((value & mask) != 0u &&
                (value & 0x1fu) == input.ram2D) {
                result.helper03B1Found = true;
                matchedByte = value;
                break;
            }
            ++scanIndex;
            ++scanAddress;
            remaining = static_cast<std::uint8_t>(remaining - 1u);
            if (remaining == 0u)
                return result;
        }

        result.helper03B1ScanIndex = scanIndex;
        memory.write(static_cast<std::uint8_t>(scanAddress >> 8u),
                     static_cast<std::uint8_t>(scanAddress),
                     static_cast<std::uint8_t>(matchedByte & ~mask));

        // 0x03E6..0x03F9 selects P2=RAM[0x2D], clears its category marker,
        // and writes 0x0F to the corresponding type byte.
        auto transformed = static_cast<std::uint8_t>(
            (static_cast<unsigned>(result.ram42Quotient) << 4u) |
            (result.ram42Quotient >> 4u));
        transformed = static_cast<std::uint8_t>(
            (transformed >> 1u) | (static_cast<unsigned>(transformed) << 7u));
        const auto markerOffset = static_cast<std::uint8_t>(transformed + 0x35u);
        const auto typeOffset = static_cast<std::uint8_t>(
            0x70u + result.ram42Quotient);
        memory.write(input.ram2D, markerOffset, 0x00u);
        memory.write(input.ram2D, typeOffset, 0x0fu);

        // 0x03FA..0x0407 clears the selected three-byte slot at page 0x29.
        const auto slotIndex = static_cast<std::uint8_t>(
            static_cast<unsigned>(scanIndex) * 3u + result.ram42Quotient);
        memory.write(0x29u,
                     static_cast<std::uint8_t>(0xc0u + slotIndex), 0x00u);
        result.ram4B = static_cast<std::uint8_t>(input.ram4B - 1u);

        // 0x040A..0x044A treats 0x07 as the linked-list terminator.
        // First test RAM[0x4C] against that sentinel, not against slotIndex.
        if (input.ram4C == 0x07u) {
            if (input.ram4D == 0x07u) {
                result.ram4D = 0xffu;
                result.ram4C = 0xffu;
            } else {
                result.ram4C = memory.read(
                    0x29u, static_cast<std::uint8_t>(0xe0u + slotIndex));
            }
            return result;
        }

        // Otherwise follow E0+RAM[4C] until the link byte itself is 0x07.
        auto linkIndex = input.ram4C;
        std::uint8_t linkValue = 0u;
        for (unsigned step = 0u; step < 256u; ++step) {
            linkValue = memory.read(
                0x29u, static_cast<std::uint8_t>(0xe0u + linkIndex));
            ++result.helper03B1ListWalkIterations;
            if (linkValue == 0x07u) {
                result.helper03B1ListWalkTerminated = true;
                break;
            }
            linkIndex = linkValue;
        }
        if (!result.helper03B1ListWalkTerminated)
            return result;

        if (input.ram4D == 0x07u) {
            result.ram4D = linkIndex;
        } else {
            const auto nextLink = memory.read(
                0x29u, static_cast<std::uint8_t>(0xe0u + slotIndex));
            memory.write(0x29u,
                         static_cast<std::uint8_t>(0xe0u + linkIndex),
                         nextLink);
        }
        return result;
    }

    // 0x0BD1..0x0C10 is shared by the normal packet/direct paths. The
    // 0x0B11 branch can enter at 0x0BD4, so forcedEntry skips only JNB 0x09.
    // This models the exact observable page writes and executes the bounded
    // 0x03B1 table/free-list projection using the caller's RAM snapshot.
    static MASSFirmwareEndpointSlotServiceResult executePostService(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result,
        bool forcedEntry) noexcept {
        if (!forcedEntry && !result.internalBit09)
            return result;

        result.postServiceVisited = true;
        if ((result.directByte4A & 0x80u) != 0u) {
            // MOV R1,0x2E loads the offset held in RAM[0x2E] (slotBase);
            // MOVX then reads the current P2 page and tests ACC.1.
            if ((memory.read(input.ram2D, input.slotBase) & 0x02u) != 0u)
                result.internalBit07 = true;
            if (forcedEntry)
                result.status = MASSFirmwareEndpointServiceStatus::page80PostServiceMarker;
            return result;
        }

        // 0x0BD9..0x0BDD: write the slot-service marker to P2:0x44.
        memory.write(input.ram2D, input.slotIdentifierByteOffset, 0x0fu);
        result.postServiceMarkerWritten = true;

        if (!input.internalBit0A) {
            if (forcedEntry)
                result.status = MASSFirmwareEndpointServiceStatus::page80PostServiceMarker;
            return result;
        }

        // 0x0BE2..0x0BEC computes RAM[0x42] = (RAM[0x2B] & 0x0F) / 5,
        // then executes the bounded 0x03B1 slot-table/free-list projection.
        result.ram42Quotient = static_cast<std::uint8_t>(
            (input.ram2B & 0x0fu) / 5u);
        result.helper03B1Called = true;
        result.releaseCleanupTriggered = true;
        result = executeHelper03B1(memory, input, result);

        // 0x0BF2..0x0C0D: select XDATA page 0x80 and send the cleanup tuple.
        result.internalBit0C = input.internalBitE4;
        writePage80(memory, result, 0x00u,
                    static_cast<std::uint8_t>(input.ram2B - 1u));
        writePage80(memory, result, 0x01u, 0x00u);
        writePage80(memory, result, 0x02u, 0x00u);
        writePage80(memory, result, 0x03u,
                    input.internalBitE4 ? 0x80u : 0x00u);
        if (forcedEntry)
            result.status = MASSFirmwareEndpointServiceStatus::page80PostServiceRelease;
        return result;
    }

    static MASSFirmwareEndpointSlotServiceResult preparePacketOrDirect(
        MASSFirmwareXDataPageMemory& memory,
        const MASSFirmwareEndpointSlotServiceInput& input,
        MASSFirmwareEndpointSlotServiceResult result,
        bool extended) noexcept {
        // 0x0B3F reads status byte +0; bit 2 chooses the direct 0x0B5C path.
        const auto slotStatus = memory.read(input.page, input.slotBase);
        if ((slotStatus & 0x04u) != 0u) {
            result.status = MASSFirmwareEndpointServiceStatus::page80DirectReadModifyWrite;
            result.page80DirectPath = true;
            result.packetReady = false;
            result = executePage80Direct(memory, input, result);
            return executePostService(memory, input, result, false);
        }

        // 0x0B45..0x0B53 builds the 0x0DB7 tuple. R4 low three bits are
        // retained; internal bit 0D sets R4.7 before the mailbox write.
        result.r5 = input.ram2B;
        result.r4 = static_cast<std::uint8_t>(
            (result.r4 & 0x07u) | (input.internalBit0D ? 0x80u : 0u));
        result.packet = MASS0DB7PacketBuilder::build(
            result.r5, result.r2, result.r3, result.r4);
        result.packetReady = true;
        result.status = extended
            ? MASSFirmwareEndpointServiceStatus::page80ExtendedSlotPacketReady
            : MASSFirmwareEndpointServiceStatus::page80PacketReady;
        return executePostService(memory, input, result, false);
    }
};

} // namespace technox
