#pragma once

#include "MASSFirmwarePitchParameterExecution.h"

#include <cstdint>

namespace technox {

// Captured at the 0x1E4B guard/writeback boundary. IC4 routine 0x02D1
// computes a per-slot two-byte indexed curve value and routine 0x0392 stores
// it at XDATA[0x2000 + 2*slot] (high byte) and the following address (low byte).
// For slot 0x0C those addresses are 0x2018/0x2019. The 1E4B/1E51 reader
// consumes low then high and uses their OR only as a slot-write guard; it does
// not turn this pair into an assumed DSP pitch register or frequency.

struct MASSFirmwarePitchSlotCorrectionSnapshot {
    std::uint8_t xdata2018 = 0;
    std::uint8_t xdata2019 = 0;
    std::uint8_t incomingR4 = 0;
    std::uint8_t existingHigh = 0;
    std::uint8_t incomingR3 = 0;
    std::uint8_t incomingR2 = 0;
    bool hasCapturedGuardAndRegisters = false;
};

enum class MASSFirmwarePitchSlotCorrectionStatus : std::uint8_t {
    ready,
    upstreamPitchExecutionNotReady,
    requiresGuardAndRegisterSnapshot
};

struct MASSFirmwarePitchSlotCorrectionResult {
    MASSFirmwarePitchSlotCorrectionStatus status =
        MASSFirmwarePitchSlotCorrectionStatus::requiresGuardAndRegisterSnapshot;
    MASSPitchSlotGuardResult slot{};
    bool matchesPreCorrectionAccumulator = false;
    bool slotWriteSuppressedByZeroGuard = false;

    bool ready() const noexcept {
        return status == MASSFirmwarePitchSlotCorrectionStatus::ready;
    }
};

// Executes the separately reconstructed 0x1E4B..0x1E66 slot guard/writeback.
// It accepts a full register snapshot from that boundary instead of assuming
// that the 1C61 accumulator registers pass through unchanged. A comparison
// with the earlier accumulator is returned as diagnostic evidence only.
class MASSFirmwarePitchSlotCorrectionProjection {
public:
    static MASSFirmwarePitchSlotCorrectionResult execute(
        const MASS1C61PitchExecutionResult& pitchExecution,
        const MASSFirmwarePitchSlotCorrectionSnapshot& snapshot) noexcept {
        MASSFirmwarePitchSlotCorrectionResult result{};

        if (!pitchExecution.ready()) {
            result.status =
                MASSFirmwarePitchSlotCorrectionStatus::upstreamPitchExecutionNotReady;
            return result;
        }

        if (!snapshot.hasCapturedGuardAndRegisters) {
            result.status =
                MASSFirmwarePitchSlotCorrectionStatus::requiresGuardAndRegisterSnapshot;
            return result;
        }

        result.slot = MASSPitchSlotGuardProjection::apply(
            snapshot.xdata2018,
            snapshot.xdata2019,
            snapshot.incomingR4,
            snapshot.existingHigh,
            snapshot.incomingR3,
            snapshot.incomingR2);

        result.matchesPreCorrectionAccumulator =
            snapshot.incomingR2 == pitchExecution.accumulator.r2 &&
            snapshot.incomingR3 == pitchExecution.accumulator.r3 &&
            snapshot.incomingR4 == pitchExecution.accumulator.r4;
        result.slotWriteSuppressedByZeroGuard = !result.slot.writeSlot;
        result.status = MASSFirmwarePitchSlotCorrectionStatus::ready;
        return result;
    }
};

} // namespace technox
