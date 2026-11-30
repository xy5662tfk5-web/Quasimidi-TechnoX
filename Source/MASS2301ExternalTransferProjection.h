#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

// Evidence-bounded projection of IC4 handler 0x2301. The firmware transfers
// three consecutive XDATA bytes to indirect XDATA ports F9, FA and FB.
// The third byte is restricted to its low three bits. Peripheral semantics
// of these writes and the SFR A0 strobes remain unknown.
struct MASS2301ExternalRegisterWrite {
    std::uint8_t address = 0;
    std::uint8_t value = 0;
};

struct MASS2301ExternalTransfer {
    std::array<MASS2301ExternalRegisterWrite, 3> writes{};
    // SFR A0 bits B5/B4/B1 cleared before transfer according to flag bits 0/1/2.
    std::uint8_t preTransferClearMask = 0;
    // Handler 0x2301 sets B4, B5 and B1 after all three writes.
    std::uint8_t postTransferSetMask = 0x32;
    // Final call to 0x0DB7: [RAM[2B]|0F, 07, 02, thirdPayload&07].
    std::array<std::uint8_t, 4> finalPacket{};
    // Bit 0D controls E7; helper 0x0DB7 maps E7 to internal bit 0C.
    bool setsInternalBit0C = false;
};

struct MASS2301PaddingPlan {
    std::array<MASS2301ExternalRegisterWrite, 32> writes{};
    std::size_t count = 0;
    std::uint8_t resultingCursor = 0;
    bool valid = false;
};

class MASS2301ExternalTransferProjection {
public:
    static constexpr std::array<std::uint8_t, 3> kPortAddresses{{
        0xf9u, 0xfau, 0xfbu
    }};
    static constexpr std::uint8_t kPostTransferSetMask = 0x32u;
    static constexpr std::uint8_t kPaddingEnd = 0xf8u;
    static constexpr std::uint8_t kPaddingStride = 8u;
    static constexpr std::uint8_t kPaddingValue = 0x38u;

    // payloadBytes are read from the external memory pointer after the
    // firmware's initial DPTR increment at 0x231E. firmwareFlags snapshots
    // the three bit-addressed flags tested at 0x2326..0x2330.
    static MASS2301ExternalTransfer build(
        const std::array<std::uint8_t, 3>& payloadBytes,
        std::uint8_t firmwareFlags,
        std::uint8_t ram2B,
        bool bit0D) noexcept {
        MASS2301ExternalTransfer result{};
        for (std::size_t i = 0; i < result.writes.size(); ++i) {
            result.writes[i].address = kPortAddresses[i];
            result.writes[i].value = i == 2u
                ? static_cast<std::uint8_t>(payloadBytes[i] & 0x07u)
                : payloadBytes[i];
        }

        if ((firmwareFlags & 0x01u) == 0u)
            result.preTransferClearMask |= 0x20u; // SFR A0.5
        if ((firmwareFlags & 0x02u) == 0u)
            result.preTransferClearMask |= 0x10u; // SFR A0.4
        if ((firmwareFlags & 0x04u) == 0u)
            result.preTransferClearMask |= 0x02u; // SFR A0.1

        result.finalPacket = {{
            static_cast<std::uint8_t>(ram2B | 0x0fu),
            0x07u,
            0x02u,
            static_cast<std::uint8_t>(payloadBytes[2] & 0x07u)
        }};
        result.setsInternalBit0C = bit0D;
        return result;
    }

    // Handler 0x2301's initial fill loop writes 0x38 at R1, R1+8, ...
    // until R1 reaches F8, then stores F8 in RAM[2E]. When flag0A is set,
    // the firmware skips this fill and leaves the cursor unchanged here.
    // Invalid/un-aligned cursors are rejected rather than emulating a wraparound
    // loop whose intended hardware bounds have not been established.
    static MASS2301PaddingPlan buildPaddingPlan(
        std::uint8_t currentCursor, bool flag0A) noexcept {
        MASS2301PaddingPlan result{};
        result.resultingCursor = currentCursor;
        if (flag0A) {
            result.valid = true;
            return result;
        }
        if (currentCursor > kPaddingEnd ||
            (currentCursor % kPaddingStride) != 0u)
            return result;

        auto address = currentCursor;
        while (address != kPaddingEnd) {
            if (result.count >= result.writes.size())
                return MASS2301PaddingPlan{};
            result.writes[result.count++] = {address, kPaddingValue};
            address = static_cast<std::uint8_t>(address + kPaddingStride);
        }
        result.resultingCursor = kPaddingEnd;
        result.valid = true;
        return result;
    }
};

} // namespace technox
