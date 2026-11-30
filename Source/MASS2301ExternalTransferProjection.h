#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

// Evidence-bounded projection of IC4 handler 0x2301's three external-window
// transfers. At 0x2318..0x234A the firmware reads three consecutive XDATA
// bytes through DPTR and writes them to indirect XDATA ports F9, FA and FB.
// The third byte is restricted to its low three bits. The surrounding SFR
// bit transitions are retained as masks; their peripheral meaning is unknown.
struct MASS2301ExternalRegisterWrite {
    std::uint8_t address = 0;
    std::uint8_t value = 0;
};

struct MASS2301ExternalTransfer {
    std::array<MASS2301ExternalRegisterWrite, 3> writes{};
    // Bits cleared in SFR 0xA0 before the transfer according to flags 0, 1, 2.
    // The corresponding bit masks are B5, B4 and B1.
    std::uint8_t preTransferClearMask = 0;
    // Handler 0x2301 sets B4, B5 and B1 after all three writes.
    std::uint8_t postTransferSetMask = 0x32;
};

class MASS2301ExternalTransferProjection {
public:
    static constexpr std::array<std::uint8_t, 3> kPortAddresses{{
        0xf9u, 0xfau, 0xfbu
    }};
    static constexpr std::uint8_t kPostTransferSetMask = 0x32u;

    // payloadBytes are the three bytes read from the external memory pointer
    // after the firmware's initial DPTR increment (0x231E).
    static MASS2301ExternalTransfer build(
        const std::array<std::uint8_t, 3>& payloadBytes,
        std::uint8_t firmwareFlags) noexcept {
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
        return result;
    }
};

} // namespace technox
