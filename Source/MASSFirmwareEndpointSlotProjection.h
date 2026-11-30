#pragma once

#include "MASSFirmwareXDataPageMemory.h"
#include "MASSResourceROM.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

// Byte-level projection of IC4 0x0D0E -> 0x0D80.
// No endpoint byte is assigned a DSP-register or musical-parameter meaning.
struct MASSFirmwareEndpointSlotUpdate {
    std::uint8_t page = 0;
    std::uint8_t slotIdentifier = 0;
    std::uint8_t slotBaseOffset = 0;
    std::uint8_t slotStatusByte = 0;
    std::uint8_t slotMultiplierByte = 0;
    std::uint8_t computedOffsetPlusOne = 0;
};

struct MASSFirmwareEndpointServiceInput {
    std::uint8_t ram28 = 0;
    std::uint8_t ram50 = 0xffu;
    std::uint8_t ram51 = 0xffu;
    std::uint8_t ram29 = 0;
    std::uint8_t ram2A = 0;
    bool internalBit0D = false;
    bool internalBitE4 = false;
};

struct MASSFirmwareEndpointServiceResult {
    bool valid = false;
    bool selectorLookupComplete = false;
    bool stoppedByNullPage = false;
    bool reachedTerminalPage = false;
    bool pageChainCycleDetected = false;
    bool slotIdListTerminated = false;
    bool slotIdListWrappedWithoutTerminator = false;
    bool anyPageModeMatched = false;
    bool finalInternalBit0D = false;

    std::uint8_t mappedRam29 = 0;
    std::uint8_t mappedRam2A = 0;
    std::uint8_t finalPage = 0xffu;

    std::uint16_t pagesVisited = 0;
    std::uint16_t pageLinksFollowed = 0;
    std::uint32_t slotIdsVisited = 0;
    std::uint32_t reservedSlotIdsSkipped = 0;
    std::uint32_t slotRecordsRejected = 0;
    std::uint32_t slotRecordsUpdated = 0;
    std::size_t storedUpdateCount = 0;
    bool updateLogTruncated = false;
    std::array<MASSFirmwareEndpointSlotUpdate, 256> updates{};
};

class MASSFirmwareEndpointSlotProjection {
public:
    static constexpr std::uint8_t kPageModeOffset = 0xfcu;
    static constexpr std::uint8_t kPageLinkOffsetBias = 0x7eu;
    static constexpr std::uint8_t kSlotIdListFirstOffset = 0x70u;
    static constexpr std::uint8_t kSlotIdentifierSentinel = 0xffu;
    static constexpr std::uint8_t kReservedSlotIdentifier = 0x0fu;
    static constexpr std::uint8_t kSlotRecordFirstOffset = 0x80u;

    // 0x0D11..0x0D19 performs two MOVC reads from code address 0x1208.
    // Raw code-space addressing retains the full accumulator index byte.
    static bool mapSelectors(const MASSFirmwareROMView& firmware,
                             std::uint8_t rawRam29,
                             std::uint8_t rawRam2A,
                             std::uint8_t& mappedRam29,
                             std::uint8_t& mappedRam2A) noexcept {
        std::uint8_t first = 0;
        std::uint8_t second = 0;
        constexpr std::uint16_t table = 0x1208u;
        if (!firmware.readCodeByte(
                static_cast<std::uint16_t>(table + rawRam29), first) ||
            !firmware.readCodeByte(
                static_cast<std::uint16_t>(table + rawRam2A), second))
            return false;
        mappedRam29 = first;
        mappedRam2A = second;
        return true;
    }

    // 0x0D27..0x0D2B: SWAP A; ANL A,#0x0F.
    static constexpr std::uint8_t pageModeNibble(std::uint8_t pageByteFC) noexcept {
        return static_cast<std::uint8_t>((pageByteFC >> 4u) & 0x0fu);
    }

    static constexpr bool pageModeMatches(std::uint8_t pageByteFC,
                                          std::uint8_t ram28) noexcept {
        return pageModeNibble(pageByteFC) == ram28;
    }

    // 0x0D32..0x0D3B follows a linked page using R1=(page+0x7E) modulo 256.
    static constexpr std::uint8_t pageLinkOffset(std::uint8_t currentPage) noexcept {
        return static_cast<std::uint8_t>(
            static_cast<unsigned>(currentPage) + kPageLinkOffsetBias);
    }

    // 0x0D5D..0x0D63: SWAP identifier; ANL #0xF0; RR A; ORL #0x80.
    static constexpr std::uint8_t slotBaseFromIdentifier(
        std::uint8_t identifier) noexcept {
        const auto lowNibble = static_cast<std::uint8_t>(identifier & 0x0fu);
        return static_cast<std::uint8_t>(
            kSlotRecordFirstOffset | (static_cast<unsigned>(lowNibble) << 3u));
    }

    // Ordered 0x0D68..0x0D78 signature tests on endpoint-record byte +0.
    static constexpr bool slotStatusMatches(std::uint8_t slotByte0) noexcept {
        const auto group = static_cast<std::uint8_t>(slotByte0 & 0x38u);
        if (group == 0x38u)
            return false;
        if (group != 0x10u)
            return false;
        return static_cast<std::uint8_t>(slotByte0 & 0x7au) == 0x12u;
    }

    static constexpr std::uint8_t rotateLeft(std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(value) << 1u) | (value >> 7u));
    }

    // Exact byte-width projection of the two MUL AB operations at 0x0D8C-0x0DA4.
    static constexpr std::uint8_t computeOffsetPlusOne(
        std::uint8_t slotByte5,
        std::uint8_t mappedRam29,
        std::uint8_t mappedRam2A) noexcept {
        if (slotByte5 == 0u)
            return 0u;

        const auto firstOperand = rotateLeft(slotByte5);
        const auto firstProduct = static_cast<std::uint16_t>(
            static_cast<unsigned>(firstOperand) * mappedRam29);
        const auto firstHigh = static_cast<std::uint8_t>(firstProduct >> 8u);

        const auto secondOperand = rotateLeft(firstHigh);
        const auto secondProduct = static_cast<std::uint16_t>(
            static_cast<unsigned>(secondOperand) * mappedRam2A);
        auto result = static_cast<std::uint8_t>(secondProduct >> 8u);
        if (result == 0u && mappedRam29 != 0u && mappedRam2A != 0u)
            result = 1u;
        return result;
    }

    // Models the 0x0D0E page-chain and slot-ID walk, then the 0x0D80 slot[+1]
    // write. The 0x0A57 handoff is deliberately kept separate.
    static bool execute(MASSFirmwareXDataPageMemory& memory,
                        const MASSFirmwareROMView& firmware,
                        const MASSFirmwareEndpointServiceInput& input,
                        MASSFirmwareEndpointServiceResult& result) noexcept {
        MASSFirmwareEndpointServiceResult projected{};
        projected.finalInternalBit0D = input.internalBit0D;
        if (!mapSelectors(firmware, input.ram29, input.ram2A,
                          projected.mappedRam29, projected.mappedRam2A))
            return false;
        projected.selectorLookupComplete = true;
        projected.valid = true;

        // 0x0D1B..0x0D20 maps selectors first, then returns for RAM[0x50]==FF.
        if (input.ram50 == 0xffu) {
            projected.stoppedByNullPage = true;
            projected.finalPage = input.ram50;
            result = projected;
            return true;
        }

        std::array<bool, 256> visitedPages{};
        auto page = input.ram50;
        for (std::size_t pageStep = 0; pageStep < 256u; ++pageStep) {
            if (visitedPages[page]) {
                projected.pageChainCycleDetected = true;
                projected.finalPage = page;
                break;
            }
            visitedPages[page] = true;
            ++projected.pagesVisited;
            projected.finalPage = page;

            // 0x0D27 reads P2:FC and compares its high nibble to RAM[0x28].
            if (pageModeMatches(memory.read(page, kPageModeOffset), input.ram28)) {
                projected.anyPageModeMatched = true;
                // 0x0D3E..0x0D47 copies internal bit E4 to internal bit 0D.
                projected.finalInternalBit0D = input.internalBitE4;

                // RAM[0x44] starts at 0x6F and increments before each read.
                // Guard one full byte-address pass against a missing FF marker.
                auto offset = kSlotIdListFirstOffset;
                bool terminated = false;
                for (std::size_t item = 0; item < 256u; ++item) {
                    const auto identifier = memory.read(page, offset);
                    ++projected.slotIdsVisited;
                    if (identifier == kSlotIdentifierSentinel) {
                        terminated = true;
                        projected.slotIdListTerminated = true;
                        break;
                    }
                    if (identifier == kReservedSlotIdentifier) {
                        ++projected.reservedSlotIdsSkipped;
                    } else {
                        const auto base = slotBaseFromIdentifier(identifier);
                        const auto status = memory.read(page, base);
                        if (!slotStatusMatches(status)) {
                            ++projected.slotRecordsRejected;
                        } else {
                            const auto multiplier = memory.read(
                                page, static_cast<std::uint8_t>(base + 5u));
                            const auto nextValue = computeOffsetPlusOne(
                                multiplier, projected.mappedRam29,
                                projected.mappedRam2A);
                            memory.write(
                                page, static_cast<std::uint8_t>(base + 1u), nextValue);
                            ++projected.slotRecordsUpdated;

                            if (projected.storedUpdateCount < projected.updates.size()) {
                                auto& update = projected.updates[projected.storedUpdateCount++];
                                update.page = page;
                                update.slotIdentifier = identifier;
                                update.slotBaseOffset = base;
                                update.slotStatusByte = status;
                                update.slotMultiplierByte = multiplier;
                                update.computedOffsetPlusOne = nextValue;
                            } else {
                                projected.updateLogTruncated = true;
                            }
                        }
                    }
                    offset = static_cast<std::uint8_t>(
                        static_cast<unsigned>(offset) + 1u);
                }
                if (!terminated) {
                    projected.slotIdListWrappedWithoutTerminator = true;
                    result = projected;
                    return true;
                }
            }

            // 0x0D32 compares current RAM[0x2D] with RAM[0x51] before
            // following the byte at P2:(RAM[0x2D] + 0x7E).
            if (page == input.ram51) {
                projected.reachedTerminalPage = true;
                break;
            }
            const auto linkOffset = pageLinkOffset(page);
            page = memory.read(page, linkOffset);
            ++projected.pageLinksFollowed;
        }

        result = projected;
        return true;
    }
};

} // namespace technox
