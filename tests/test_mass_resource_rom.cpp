#include "../Source/MASSResourceROM.h"
#include "../Source/MASS2301ExternalTransferProjection.h"
#include "../Source/MASSAudioEngine.h"
#include "../Source/MASSOriginalVoiceProgramRuntime.h"
#include "../Source/MASSFirmwarePitchParameterExecution.h"
#include "../Source/MASSFirmwarePitchInterpolationPacketProjection.h"
#include "../Source/MASSFirmwarePitchSlotCorrectionProjection.h"
#include "../Source/MASSFirmwareResourceCommandPlanner.h"
#include "../Source/MASSFirmwareEndpointSlotProjection.h"
#include "../Source/MASSFirmwareEndpointSlotServiceProjection.h"
#include "../Source/MASS1EDDDescriptorOutputProjection.h"
#include "../Source/BasicMASSVoiceBackend.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>
#include <vector>

using namespace technox;

namespace {
class ResourceCatalogProbeBackend final : public IMASSVoiceBackend {
public:
    void setProgramCatalog(const MASSResourceProgramCatalog* catalog) noexcept override {
        catalog_ = catalog;
    }
    void setExternalSoundMemoryImage(
        const MASSIC51ExternalSoundMemoryImage* image) noexcept override {
        receivedExternalMemoryImage = image;
    }
    void prepare(double, int) override {}
    void noteOn(int, const VoiceSlot& voice) noexcept override {
        const auto* resource = catalog_ != nullptr
            ? catalog_->find(voice.bankNumber, voice.soundNumber) : nullptr;
        resolvedOnNote = resource != nullptr && !resource->stream.commands.empty();
        if (resource != nullptr) {
            descriptorAddress = resource->descriptorAddress;
            commandCount = resource->stream.commands.size();
        }
    }
    void noteOff(int, const VoiceSlot&) noexcept override {}
    void resetVoice(int, const VoiceSlot&) noexcept override {}
    bool isVoiceFinished(int) const noexcept override { return false; }
    void render(float* const*, int, int, const VoiceManager&, const ModulationMatrix&,
                const MASSPartParameterStore&, const MASSModulationSourceStore&,
                const MASSPartRuntimeControlStore&, const MASSCommonControlStore&,
                const MASSPerformanceImageStore&, const MASSDrumParameterStore&) noexcept override {}
    bool resolvedOnNote = false;
    std::uint16_t descriptorAddress = 0;
    std::size_t commandCount = 0;
    const MASSIC51ExternalSoundMemoryImage* receivedExternalMemoryImage = nullptr;
private:
    const MASSResourceProgramCatalog* catalog_ = nullptr;
};
void writePointerBE(std::vector<std::uint8_t>& image,
                    MASSResourceBank bank,
                    std::uint8_t index,
                    std::uint16_t address) {
    const auto base = bank == MASSResourceBank::bank0 ? 0u : MASSResourceROM::kBankSize;
    const auto offset = base + static_cast<std::size_t>(index) * 2;
    image[offset] = static_cast<std::uint8_t>(address >> 8);
    image[offset + 1] = static_cast<std::uint8_t>(address & 0xff);
}

void testMASS1C61AccumulatorTransform() {
    // Positive input, no incoming carry.
    auto result = MASS1C61AccumulatorTransform::apply(
        0x12, 0x34, 0x02, 0x05, 0x06, 0x07, 0x11, 0x22, 0x03);
    assert(!result.zeroInputBypass && !result.negativeInput);
    assert(result.r2 == 0x2d && result.r3 == 0x06 && result.r4 == 0x07);

    // The initial address carry changes the MOVC page, not the final math:
    // RLC A consumes it, but A is overwritten before the second MUL.
    result = MASS1C61AccumulatorTransform::apply(
        0x12, 0x34, 0x02, 0x05, 0x06, 0x07, 0x11, 0x22, 0x03);
    assert(result.r2 == 0x2d && result.r3 == 0x06 && result.r4 == 0x07);

    // Negative R2 takes the absolute-value path, computes the 16-bit
    // multiply-sum, negates it, sign extends, then adds R5:R6:R7.
    result = MASS1C61AccumulatorTransform::apply(
        0x80, 0x20, 0x03, 0x01, 0x02, 0x03, 0x11, 0x22, 0x03);
    assert(result.negativeInput);
    assert(result.r2 == 0x71 && result.r3 == 0x00 && result.r4 == 0x03);

    // R2==0 bypasses the multiplies and copies direct RAM[0x05..0x07].
    result = MASS1C61AccumulatorTransform::apply(
        0x00, 0x20, 0x03, 0x01, 0x02, 0x03, 0x45, 0x56, 0x67);
    assert(result.zeroInputBypass && result.r2 == 0x45 &&
           result.r3 == 0x56 && result.r4 == 0x67);
}

void testMASSPitchSlotGuardProjection() {
    // Both state bytes zero: the firmware takes the JZ bypass and does not
    // write the three-byte interpolation slot.
    auto result = MASSPitchSlotGuardProjection::apply(
        0x00u, 0x00u, 0x06u, 0xa5u, 0x1fu, 0xd5u);
    assert(!result.writeSlot);
    assert(result.mergedHigh == 0u && result.middle == 0u && result.low == 0u);

    // Either state byte being nonzero enables writeback. The previous R4
    // value contributes only its low three bits to the existing high byte.
    result = MASSPitchSlotGuardProjection::apply(
        0x00u, 0x06u, 0x06u, 0xa0u, 0x1fu, 0xd5u);
    assert(result.writeSlot);
    assert(result.mergedHigh == 0xa6u);
    assert(result.middle == 0x1fu && result.low == 0xd5u);

    result = MASSPitchSlotGuardProjection::apply(
        0x01u, 0x00u, 0x01u, 0xf8u, 0x80u, 0x20u);
    assert(result.writeSlot && result.mergedHigh == 0xf9u);
}

void testMASS1EDDRecordRouteDecoder() {
    assert(MASS1EDDRecordRouteDecoder::resolve(0x00u) ==
           MASS1EDDRecordRoute::shortPage80Packet);
    assert(MASS1EDDRecordRouteDecoder::resolve(0x03u) ==
           MASS1EDDRecordRoute::shortPage80Packet);
    assert(MASS1EDDRecordRouteDecoder::resolve(0x04u) ==
           MASS1EDDRecordRoute::ordinaryRecordPackets);
    assert(MASS1EDDRecordRouteDecoder::resolve(0xffu) ==
           MASS1EDDRecordRoute::ordinaryRecordPackets);

    auto packet = MASS1EDDRecordRouteDecoder::buildShortPacket(
        0x0au, 0x78u, 0x06u, false);
    assert(packet.r5 == 0x0au && packet.r2 == 0x00u);
    assert(packet.r3 == 0x78u && packet.r4 == 0x06u);
    assert(!packet.setsInternalBit0C);

    packet = MASS1EDDRecordRouteDecoder::buildShortPacket(
        0x2bu, 0x98u, 0xfdu, true);
    assert(packet.r5 == 0x2bu && packet.r2 == 0x00u);
    assert(packet.r3 == 0x98u && packet.r4 == 0x85u);
    assert(packet.setsInternalBit0C);
}

void testMASS0E3AInitializationProjection() {
    MASS0E3AInitializationInput input{};
    input.entryR7 = 0x01u;
    input.page20Offset64 = 0x2bu;
    input.ram2D = 0x29u;
    input.internalBitE3 = false;
    input.internalBitE4 = true;
    for (std::size_t i = 0; i < input.probeReadback.size(); ++i) {
        input.probePrePacketOffset2[i] = static_cast<std::uint8_t>(0x60u + i);
        input.probeReadback[i] = {{
            static_cast<std::uint8_t>(0x20u + i),
            static_cast<std::uint8_t>(0x30u + i),
            static_cast<std::uint8_t>(0x80u | (i & 0x07u))
        }};
    }

    auto result = MASS0E3AInitializationProjection::execute(input);
    assert(result.computedR7 == 0x48u);
    assert(result.initialIndex == 0x4au && result.finalIndex == 0x4bu);
    assert(result.restoredP2Page == 0x29u);
    assert(result.finalInternalBitE3);
    assert(result.initialControl.operationCount == 2u);
    assert(result.initialControl.operations[0].offset == 0x03u);
    assert(result.initialControl.operations[0].value == 0x40u);
    assert(result.initialControl.operations[1].offset == 0x00u);
    assert(result.initialControl.operations[1].value == 0x4au);
    assert(result.clearPackets.size() == 512u);
    assert((result.clearPackets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x00u, 0x00u, 0x00u, 0x00u}}));
    assert((result.clearPackets[1].bytes ==
            std::array<std::uint8_t, 4>{{0xffu, 0x00u, 0x00u, 0x00u}}));
    assert((result.clearPackets[255].bytes ==
            std::array<std::uint8_t, 4>{{0x01u, 0x00u, 0x00u, 0x00u}}));
    assert((result.clearPackets[256].bytes ==
            std::array<std::uint8_t, 4>{{0x00u, 0x00u, 0x00u, 0x80u}}));
    assert((result.clearPackets[511].bytes ==
            std::array<std::uint8_t, 4>{{0x01u, 0x00u, 0x00u, 0x80u}}));
    assert(!result.clearPackets[255].setsInternalBit0C);
    assert(result.clearPackets[256].setsInternalBit0C);

    assert(result.endpointProbes.size() == 32u);
    assert(result.endpointProbes[0].r5 == 0x0fu);
    assert(result.endpointProbes[31].r5 == 0xffu);
    assert(!result.endpointProbes[0].exchange.controlWriteRequired);
    assert(result.endpointProbes[0].r3 == 0x70u);
    assert(result.endpointProbes[0].r4 == 0x80u);
    assert(result.finalInternalBit0C);
    assert(result.finalControl.operationCount == 2u);
    assert(result.finalControl.operations[0].offset == 0x03u);
    assert(result.finalControl.operations[0].value == 0xc0u);
    assert(result.finalControl.operations[1].offset == 0x00u);
    assert(result.finalControl.operations[1].value == 0x4bu);
    assert(result.readsAndDiscardsOffset0BeforeFinalIndex);

    input.internalBitE4 = false;
    result = MASS0E3AInitializationProjection::execute(input);
    assert(result.endpointProbes[0].exchange.controlWriteRequired);
    assert(result.endpointProbes[0].exchange.controlByte == 0x40u);
    assert(!result.finalInternalBit0C);
    assert(result.finalControl.operations[0].value == 0x40u);
}

void testMASS0DF7ProbeProjection() {
    const std::array<std::uint8_t, 3> readback0{{0x11u, 0x22u, 0x83u}};
    auto result = MASS0DF7ProbeProjection::execute(
        0x12u, false, false, 0x55u, readback0);
    assert(result.r5 == 0x2fu);
    assert(!result.exchange.controlWriteRequired);
    assert(!result.exchange.prePacketReadRequired);
    assert(result.exchange.operationCount == 4u);
    assert(result.r2 == 0x11u && result.r3 == 0x62u && result.r4 == 0x03u);
    assert((result.outputPacket.bytes ==
            std::array<std::uint8_t, 4>{{0x2fu, 0x11u, 0x62u, 0x03u}}));
    assert(!result.outputPacket.setsInternalBit0C);

    const std::array<std::uint8_t, 3> readback1{{0x12u, 0x23u, 0x85u}};
    result = MASS0DF7ProbeProjection::execute(
        0x05u, false, true, 0x44u, readback1);
    assert(result.r5 == 0x5fu);
    assert(result.exchange.controlWriteRequired);
    assert(result.exchange.controlByte == 0xc0u);
    assert(result.exchange.prePacketReadRequired);
    assert(result.exchange.prePacketReadValue == 0x44u);
    assert(result.exchange.operationCount == 6u);
    assert(result.r2 == 0x12u && result.r3 == 0x63u && result.r4 == 0x85u);
    assert((result.outputPacket.bytes ==
            std::array<std::uint8_t, 4>{{0x5fu, 0x12u, 0x63u, 0x85u}}));
    assert(result.outputPacket.setsInternalBit0C);

    // A requested phase of zero reverses the control strobe when the
    // remembered software phase is one.
    result = MASS0DF7ProbeProjection::execute(
        0x00u, true, false, 0x99u, readback0);
    assert(result.exchange.controlWriteRequired);
    assert(result.exchange.controlByte == 0x40u);
    assert(result.exchange.prePacketReadRequired);
    assert(!result.outputPacket.setsInternalBit0C);
}

void testMASS0E21ControlIndexWriter() {
    auto result = MASS0E21ControlIndexWriter::build(false, 0x2au);
    assert(result.controlByte == 0x40u);
    assert(result.indexByte == 0x2au);
    assert(result.operationCount == 2u);
    assert(result.operations[0].kind == MASS0DCEBusOperationKind::write);
    assert(result.operations[0].offset == 0x03u);
    assert(result.operations[0].value == 0x40u);
    assert(result.operations[1].kind == MASS0DCEBusOperationKind::write);
    assert(result.operations[1].offset == 0x00u);
    assert(result.operations[1].value == 0x2au);

    result = MASS0E21ControlIndexWriter::build(true, 0xffu);
    assert(result.controlByte == 0xc0u);
    assert(result.indexByte == 0xffu);
    assert(result.operationCount == 2u);
    assert(result.operations[0].offset == 0x03u);
    assert(result.operations[0].value == 0xc0u);
    assert(result.operations[1].offset == 0x00u);
    assert(result.operations[1].value == 0xffu);
}

void testMASS0DCEExchangeDecoder() {
    const std::array<std::uint8_t, 3> packetReadback{{0x22u, 0x33u, 0x84u}};
    auto result = MASS0DCEExchangeDecoder::decode(
        false, 0x80u, 0x11u, 0x55u, packetReadback);
    assert(result.controlWriteRequired && result.controlByte == 0xc0u);
    assert(result.prePacketReadRequired && result.prePacketReadValue == 0x55u);
    assert(result.r5 == 0x11u);
    assert(result.r2 == 0x22u && result.r3 == 0x33u && result.r4 == 0x84u);
    assert(result.finalInternalBit0C);
    assert(result.operationCount == 6u);
    assert(result.operations[0].kind == MASS0DCEBusOperationKind::write &&
           result.operations[0].offset == 0x03u &&
           result.operations[0].value == 0xc0u);
    assert(result.operations[1].kind == MASS0DCEBusOperationKind::read &&
           result.operations[1].offset == 0x02u &&
           result.operations[1].value == 0x55u);
    assert(result.operations[2].kind == MASS0DCEBusOperationKind::write &&
           result.operations[2].offset == 0x00u &&
           result.operations[2].value == 0x11u);
    assert(result.operations[3].offset == 0x01u && result.operations[3].value == 0x22u);
    assert(result.operations[4].offset == 0x02u && result.operations[4].value == 0x33u);
    assert(result.operations[5].offset == 0x03u && result.operations[5].value == 0x84u);

    result = MASS0DCEExchangeDecoder::decode(
        true, 0x00u, 0x12u, 0x44u, packetReadback);
    assert(result.controlWriteRequired && result.controlByte == 0x40u);
    assert(result.prePacketReadRequired && result.prePacketReadValue == 0x44u);
    assert(!result.finalInternalBit0C);

    result = MASS0DCEExchangeDecoder::decode(
        true, 0x80u, 0x21u, 0xffu, packetReadback);
    assert(!result.controlWriteRequired && result.controlByte == 0x00u);
    assert(!result.prePacketReadRequired);
    assert(result.operationCount == 4u);
    assert(result.operations[0].kind == MASS0DCEBusOperationKind::write &&
           result.operations[0].offset == 0x00u &&
           result.operations[0].value == 0x21u);
    assert(result.operations[1].offset == 0x01u && result.operations[1].value == 0x22u);
    assert(result.operations[2].offset == 0x02u && result.operations[2].value == 0x33u);
    assert(result.operations[3].offset == 0x03u && result.operations[3].value == 0x84u);
}

void testMASS0DB7PacketBuilder() {
    auto packet = MASS0DB7PacketBuilder::build(
        0x0au, 0x00u, 0x78u, 0xc6u);
    assert((packet.bytes ==
            std::array<std::uint8_t, 4>{{0x0au, 0x00u, 0x78u, 0x86u}}));
    assert(packet.setsInternalBit0C);

    packet = MASS0DB7PacketBuilder::build(
        0x20u, 0x80u, 0x01u, 0x46u);
    assert((packet.bytes ==
            std::array<std::uint8_t, 4>{{0x20u, 0x80u, 0x01u, 0x06u}}));
    assert(!packet.setsInternalBit0C);
}

void testMASS1EDDRecordPacketSequenceBuilder() {
    auto sequence = MASS1EDDRecordPacketSequenceBuilder::build(
        false, 0x20u, {{0x11u, 0x22u, 0x87u}}, false,
        0x31u, 0x42u, 0x53u, 0x64u, 0x75u, 0x06u);
    assert(sequence.count == 2u);
    assert((sequence.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x20u, 0x31u, 0x42u, 0x53u}}));
    assert((sequence.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x1fu, 0x64u, 0x75u, 0x06u}}));

    sequence = MASS1EDDRecordPacketSequenceBuilder::build(
        true, 0x20u, {{0x11u, 0x22u, 0x87u}}, true,
        0x31u, 0x42u, 0x53u, 0x64u, 0x75u, 0x06u);
    assert(sequence.count == 3u);
    assert((sequence.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x1eu, 0x11u, 0x22u, 0x87u}}));
    assert((sequence.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x20u, 0x31u, 0x42u, 0x53u}}));
    assert((sequence.packets[2].bytes ==
            std::array<std::uint8_t, 4>{{0x1fu, 0x64u, 0x75u, 0x06u}}));
}

void testMASS09B9SlotInterpolationArithmetic() {
    // Live Note 65 pass 1:
    // slot bytes 57 01 A2 are treated as 24-bit 0x020157 (top byte & 07).
    // The normalized step at 0x09DA is 0x000D:
    // floor(0x020157 * 13 / 65536) = 0x1A, then add to the slot value.
    auto result = MASS09B9SlotInterpolationArithmetic::apply(
        0x57u, 0x01u, 0xa2u, 0x000du, false);
    assert(result.inputValue24 == 0x020157u);
    assert(result.incrementMagnitude24 == 0x00001au);
    assert(result.outputValue24 == 0x020171u);
    assert(!result.negativeStep && !result.overflow24 && !result.underflow24);

    // Live Note 65 pass 2:
    // 48 is masked to zero by the firmware's ANL #07 before the multiply.
    // The remaining value is 0x000001, so the fixed-point increment rounds
    // down to zero and the output remains unchanged.
    result = MASS09B9SlotInterpolationArithmetic::apply(
        0x01u, 0x00u, 0x48u, 0x000du, false);
    assert(result.inputValue24 == 0x000001u);
    assert(result.incrementMagnitude24 == 0x000000u);
    assert(result.outputValue24 == 0x000001u);

    // The negative branch uses the same magnitude product and subtracts it
    // from the original 24-bit value after the firmware's two's-complement step.
    result = MASS09B9SlotInterpolationArithmetic::apply(
        0x57u, 0x01u, 0xa2u, 0x000du, true);
    assert(result.inputValue24 == 0x020157u);
    assert(result.incrementMagnitude24 == 0x00001au);
    assert(result.outputValue24 == 0x02013du);
    assert(result.negativeStep && !result.overflow24 && !result.underflow24);

    result = MASS09B9SlotInterpolationArithmetic::apply(
        0x57u, 0x01u, 0xa2u, 0x0000u, false);
    assert(result.incrementMagnitude24 == 0u);
    assert(result.outputValue24 == 0x020157u);
}

void testMASSFirmwarePitchSlotCorrectionProjection() {
    MASS1C61PitchExecutionResult upstream{};
    MASSFirmwarePitchSlotCorrectionSnapshot snapshot{};

    auto result = MASSFirmwarePitchSlotCorrectionProjection::execute(upstream, snapshot);
    assert(result.status ==
           MASSFirmwarePitchSlotCorrectionStatus::upstreamPitchExecutionNotReady);

    upstream.status = MASS1C61PitchExecutionStatus::ready;
    upstream.accumulator.r2 = 0xd5u;
    upstream.accumulator.r3 = 0x1eu;
    upstream.accumulator.r4 = 0x02u;

    result = MASSFirmwarePitchSlotCorrectionProjection::execute(upstream, snapshot);
    assert(result.status ==
           MASSFirmwarePitchSlotCorrectionStatus::requiresGuardAndRegisterSnapshot);

    snapshot.hasCapturedGuardAndRegisters = true;
    snapshot.xdata2018 = 0x00u;
    snapshot.xdata2019 = 0x06u;
    snapshot.incomingR4 = 0x02u;
    snapshot.existingHigh = 0xa0u;
    snapshot.incomingR3 = 0x1eu;
    snapshot.incomingR2 = 0xd5u;
    result = MASSFirmwarePitchSlotCorrectionProjection::execute(upstream, snapshot);
    assert(result.ready());
    assert(result.matchesPreCorrectionAccumulator);
    assert(!result.slotWriteSuppressedByZeroGuard);
    assert(result.slot.writeSlot);
    assert(result.slot.mergedHigh == 0xa2u);
    assert(result.slot.middle == 0x1eu);
    assert(result.slot.low == 0xd5u);

    // The Note-66 trace reports the corrected slot vector D5:1F:A2
    // (low/middle/high), not the pre-correction accumulator D5:1E:02.
    // Supply the actual 1E4B boundary byte as a capture; the unexplained
    // correction delta stays visible instead of being invented here.
    snapshot.incomingR3 = 0x1fu;
    result = MASSFirmwarePitchSlotCorrectionProjection::execute(upstream, snapshot);
    assert(result.ready());
    assert(!result.matchesPreCorrectionAccumulator);
    assert(result.slot.writeSlot);
    assert(result.slot.low == 0xd5u);
    assert(result.slot.middle == 0x1fu);
    assert(result.slot.mergedHigh == 0xa2u);

    snapshot.xdata2018 = 0u;
    snapshot.xdata2019 = 0u;
    result = MASSFirmwarePitchSlotCorrectionProjection::execute(upstream, snapshot);
    assert(result.ready());
    assert(result.slotWriteSuppressedByZeroGuard);
    assert(!result.slot.writeSlot);
}

void testMASSFirmwarePitchInterpolationPacketProjection() {
    MASSFirmwarePitchInterpolationSnapshot snapshot{};
    auto result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.status ==
           MASSFirmwarePitchInterpolationPacketStatus::requiresSlotTriplet);

    snapshot.hasCapturedSlotTriplet = true;
    result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.status ==
           MASSFirmwarePitchInterpolationPacketStatus::requiresStepAndSign);

    // Note 65 / velocity 100 real-IC4 fixture:
    // 0x0081..0x0083 = 57 01 A2, step=+0x000D -> 0x020171.
    snapshot.slotLow = 0x57u;
    snapshot.slotMiddle = 0x01u;
    snapshot.slotHigh = 0xa2u;
    snapshot.stepMagnitude = 0x000du;
    snapshot.negativeStep = false;
    snapshot.hasCapturedStepAndSign = true;
    result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.status ==
           MASSFirmwarePitchInterpolationPacketStatus::requiresPacketR5);

    snapshot.packetR5 = 0x00u;
    snapshot.hasCapturedPacketR5 = true;
    result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.ready());
    assert(result.interpolation.inputValue24 == 0x020157u);
    assert(result.interpolation.incrementMagnitude24 == 0x00001au);
    assert(result.interpolation.outputValue24 == 0x020171u);
    assert((result.packet.bytes ==
            std::array<std::uint8_t, 4>{{0x00u, 0x71u, 0x01u, 0x02u}}));
    assert(!result.packet.setsInternalBit0C);

    // Note 72 fixture: the independently populated lane contains BE 80 A1.
    // The same +0x000D firmware step produces 00 D1 80 01 at 0x0A4F/0x0DB7.
    snapshot.slotLow = 0xbeu;
    snapshot.slotMiddle = 0x80u;
    snapshot.slotHigh = 0xa1u;
    result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.ready());
    assert(result.interpolation.inputValue24 == 0x0180beu);
    assert(result.interpolation.incrementMagnitude24 == 0x000013u);
    assert(result.interpolation.outputValue24 == 0x0180d1u);
    assert((result.packet.bytes ==
            std::array<std::uint8_t, 4>{{0x00u, 0xd1u, 0x80u, 0x01u}}));

    // Negative step preserves the same low/middle/high order but subtracts
    // the increment before the 0x0DB7 phase/mask stage.
    snapshot.slotLow = 0x57u;
    snapshot.slotMiddle = 0x01u;
    snapshot.slotHigh = 0xa2u;
    snapshot.negativeStep = true;
    result = MASSFirmwarePitchInterpolationPacketProjection::execute(snapshot);
    assert(result.ready());
    assert(result.interpolation.outputValue24 == 0x02013du);
    assert((result.packet.bytes ==
            std::array<std::uint8_t, 4>{{0x00u, 0x3du, 0x01u, 0x02u}}));
}


void testMASS1C61PitchParameterExecutionProjection() {
    std::vector<std::uint8_t> codeROM(0x20000u, 0xffu);
    codeROM[0x397eu] = 0x05u;
    codeROM[0x39feu] = 0x43u;
    codeROM[0x3a7eu] = 0x02u;

    MASSFirmwareROMView firmwareROM;
    assert(firmwareROM.attach(codeROM.data(), codeROM.size()));

    MASSResourceCommand command{};
    command.kind = MASSResourceCommandKind::pitchParameter;
    command.opcode = 0x08u;
    command.length = 7u;
    command.bytes = {{0x08u, 0x80u, 0x18u, 0xa0u, 0x00u, 0x00u, 0x00u}};

    MASS1C61PitchExecutionSnapshot snapshot{};
    snapshot.interpolationControl2067 = 0x00u;
    snapshot.secondaryTableBasePointer = 0x3966u;
    snapshot.secondaryTableIndexR3 = 0x18u;
    snapshot.secondaryTableBankSelectR4 = 0xa0u;
    snapshot.ram2F = 0x00u;

    auto missingControl = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(missingControl.status ==
           MASS1C61PitchExecutionStatus::requiresInterpolationControlSnapshot);
    snapshot.hasCapturedInterpolationControl = true;
    auto missingAddress = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(missingAddress.status ==
           MASS1C61PitchExecutionStatus::requiresSecondaryAddressSnapshot);
    snapshot.hasCapturedSecondaryAddressInputs = true;
    snapshot.accumulatorInputR2 = 0x80u;
    snapshot.hasCapturedAccumulatorInputR2 = true;

    const auto result = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(result.ready());
    assert(result.commandFields.r2 == 0x80u);
    assert(result.interpolatedInput.value24 == 0x001880u);
    assert(result.secondaryAddress.address == 0x3966u);
    assert(result.secondaryAddress.normalizedIndex == 0x18u);
    assert(result.secondaryFetchAddress.address == 0x397eu);
    assert((result.secondaryTableBytes.bytes ==
            std::array<std::uint8_t, 3>{{0x05u, 0x43u, 0x02u}}));
    assert(result.packedFields.r3 == 0x60u);
    assert(result.packedFields.r4 == 0x48u);
    assert(result.packedFields.r5 == 0x05u);
    assert(result.packedFields.r6 == 0x43u);
    assert(result.packedFields.r7 == 0x02u);
    // This reproduces the documented pre-slot-correction 1C61 accumulator
    // vector D5:1E:02. It does not claim a musical unit or DSP register.
    assert(result.accumulator.r2 == 0xd5u);
    assert(result.accumulator.r3 == 0x1eu);
    assert(result.accumulator.r4 == 0x02u);

    command.opcode = 0x10u;
    command.bytes[0] = 0x10u;
    const auto invalid = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(invalid.status == MASS1C61PitchExecutionStatus::invalidCommand);

    command.opcode = 0x08u;
    command.bytes[0] = 0x08u;
    command.bytes[1] = 0x00u; // exercise the direct-RAM accumulator bypass
    snapshot.accumulatorInputR2 = 0x00u;
    auto missingBypass = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(missingBypass.status ==
           MASS1C61PitchExecutionStatus::requiresDirectRamBypassSnapshot);
    snapshot.hasCapturedDirectRamAccumulatorInputs = true;
    snapshot.hasCapturedAccumulatorInputR2 = true;
    snapshot.accumulatorInputR2 = 0x00u;
    snapshot.directRam05 = 0x45u;
    snapshot.directRam06 = 0x56u;
    snapshot.directRam07 = 0x67u;
    const auto bypass = MASS1C61PitchParameterExecutionProjection::execute(
        firmwareROM, command, snapshot);
    assert(bypass.ready() && bypass.accumulator.zeroInputBypass);
    assert(bypass.accumulator.r2 == 0x45u);
    assert(bypass.accumulator.r3 == 0x56u);
    assert(bypass.accumulator.r4 == 0x67u);

    command.bytes[1] = 0x80u;
    std::vector<std::uint8_t> shortCodeROM(
        MASSFirmwareROMView::kMinimumImageSize, 0xffu);
    MASSFirmwareROMView shortFirmwareROM;
    assert(shortFirmwareROM.attach(shortCodeROM.data(), shortCodeROM.size()));
    snapshot.secondaryTableBasePointer = 0x1300u;
    const auto missingTable = MASS1C61PitchParameterExecutionProjection::execute(
        shortFirmwareROM, command, snapshot);
    assert(missingTable.status ==
           MASS1C61PitchExecutionStatus::secondaryTableReadFailed);
}

void testMASS1C61SecondaryTableAddress() {
    const auto note72R2 = MASS1C61AccumulatorInputRouteProjection::apply(
        0x20u, 0xa0u, 0x80u, 0x75u);
    assert(note72R2.clearedAFromR4Bit5 && note72R2.initialA == 0x00u);
    assert(note72R2.sum == 0x80u && !note72R2.overflow);
    assert(note72R2.accumulatorR2 == 0x80u && note72R2.normalizedR7 == 0x75u);

    const auto positiveOverflow = MASS1C61AccumulatorInputRouteProjection::apply(
        0x60u, 0x00u, 0x30u, 0x55u);
    assert(positiveOverflow.overflow && positiveOverflow.accumulatorR2 == 0x10u);
    assert(positiveOverflow.normalizedR7 == 0x56u);

    const auto positiveOverflowBoundary = MASS1C61AccumulatorInputRouteProjection::apply(
        0x60u, 0x00u, 0x30u, 0x7fu);
    assert(positiveOverflowBoundary.overflow &&
           positiveOverflowBoundary.accumulatorR2 == 0x10u);
    assert(positiveOverflowBoundary.normalizedR7 == 0x74u);

    const auto negativeOverflowWrap = MASS1C61AccumulatorInputRouteProjection::apply(
        0x90u, 0x00u, 0x90u, 0x00u);
    assert(negativeOverflowWrap.overflow &&
           negativeOverflowWrap.accumulatorR2 == 0xa0u);
    assert(negativeOverflowWrap.normalizedR7 == 0x0bu);

    const auto normal = MASS1C61SecondaryTableAddressBuilder::resolve(
        0x4000, 0x30, 0x20, 0x00);
    assert(normal.normalizedIndex == 0x50 && normal.bankOffset == 0);
    assert(normal.address == 0x4000);
    const auto normalFetch = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        normal.address, normal.normalizedIndex);
    assert(normalFetch.address == 0x4050 && !normalFetch.pageCarry);

    const auto upper = MASS1C61SecondaryTableAddressBuilder::resolve(
        0x4000, 0x30, 0x20, 0x10);
    assert(upper.normalizedIndex == 0x50 && upper.bankOffset == 0x180);
    assert(upper.address == 0x4180);
    const auto upperFetch = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        upper.address, upper.normalizedIndex);
    assert(upperFetch.address == 0x41d0 && !upperFetch.pageCarry);

    const auto negativeWrapped = MASS1C61SecondaryTableAddressBuilder::resolve(
        0x4000, 0x80, 0x05, 0x00);
    assert(negativeWrapped.normalizedIndex == 0x79 && negativeWrapped.address == 0x4000);
    const auto negativeFetch = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        negativeWrapped.address, negativeWrapped.normalizedIndex);
    assert(negativeFetch.address == 0x4079);

    const auto positiveWrapped = MASS1C61SecondaryTableAddressBuilder::resolve(
        0x4000, 0xc0, 0x00, 0x00);
    assert(positiveWrapped.normalizedIndex == 0x08 && positiveWrapped.address == 0x4000);
    const auto positiveFetch = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        positiveWrapped.address, positiveWrapped.normalizedIndex);
    assert(positiveFetch.address == 0x4008);

    const auto noCarry = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        0x4050, 0x10);
    assert(noCarry.address == 0x4060 && !noCarry.pageCarry);
    const auto withCarry = MASS1C61SecondaryTableFetchAddressBuilder::addNormalizedIndex(
        0x40f0, 0x20);
    assert(withCarry.address == 0x4110 && withCarry.pageCarry);

    // One synthetic code ROM backs both the base-DPTR and adjusted-DPTR reads.
    std::vector<std::uint8_t> image(0x20000, 0xff);
    image[0x4050] = 0x12;
    image[0x40d0] = 0x34;
    image[0x4150] = 0x56;
    image[0x41d0] = 0x33;
    image[0x4250] = 0x44;
    image[0x42d0] = 0x55;
    MASSFirmwareROMView view;
    assert(view.attach(image.data(), image.size()));

    MASS1C61SecondaryTableBytes bytes{};
    assert(MASS1C61SecondaryTableReader::read(view, normal, bytes));
    assert((bytes.bytes == std::array<std::uint8_t, 3>{{0x12, 0x34, 0x56}}));
    const auto fields = MASS1C61PackedLookupDecoder::decode(bytes);
    assert(fields.r5 == 0x12 && fields.r6 == 0x34 && fields.r7 == 0x56);
    assert(fields.r3 == 0x82 && fields.r4 == 0xce);

    MASS1C61SecondaryTableBytes triplet{};
    MASS1C61SecondaryTableFetchAddress resolved{};
    assert(MASS1C61SecondaryTableReader::read(
        view, upper, triplet, &resolved));
    assert(resolved.address == 0x41d0 && !resolved.pageCarry);
    assert((triplet.bytes == std::array<std::uint8_t, 3>{{0x33, 0x44, 0x55}}));
}

void testMASS1C61InterpolationLookup() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    const std::array<std::uint8_t, 12> positive{{
        0x80, 0x88, 0x90, 0x98, 0xa1, 0xab,
        0xb5, 0xc0, 0xcb, 0xd7, 0xe4, 0xf2
    }};
    const std::array<std::uint8_t, 12> negative{{
        0xff, 0xf2, 0xe4, 0xd7, 0xcb, 0xc0,
        0xb5, 0xab, 0xa1, 0x98, 0x90, 0x88
    }};
    std::copy(positive.begin(), positive.end(), romBytes.begin() + 0x11f0);
    std::copy(negative.begin(), negative.end(), romBytes.begin() + 0x11fc);
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1C61InterpolationLookupResult result{};
    assert(MASS1C61InterpolationLookup::resolve(view, 0x07, result));
    assert(result.lookupPerformed && result.signedIndex == 0x07);
    assert(result.shiftCount == 0 && result.tableRemainder == 7);
    assert(result.coefficient == 0xc0 && !result.negativeBranch);

    // XDATA 0x2067 = -1 selects the negative table with magnitude 1.
    assert(MASS1C61InterpolationLookup::resolve(view, 0xff, result));
    assert(result.lookupPerformed && result.signedIndex == 0x01);
    assert(result.shiftCount == 0 && result.tableRemainder == 1);
    assert(result.coefficient == 0xf2 && result.negativeBranch);

    // XDATA 0x2067 = -7 becomes +7 before division; table 0x11FC[7].
    assert(MASS1C61InterpolationLookup::resolve(view, 0xf9, result));
    assert(result.signedIndex == 0x07 && result.shiftCount == 0);
    assert(result.tableRemainder == 7 && result.coefficient == 0xab);

    // Positive +13 and negative -13 both produce quotient 1/remainder 1,
    // but select different tables.
    assert(MASS1C61InterpolationLookup::resolve(view, 0x0d, result));
    assert(result.signedIndex == 0x0d && result.shiftCount == 1);
    assert(result.tableRemainder == 1 && result.coefficient == 0x88);
    assert(MASS1C61InterpolationLookup::resolve(view, 0xf3, result));
    assert(result.signedIndex == 0x0d && result.shiftCount == 1);
    assert(result.tableRemainder == 1 && result.coefficient == 0xf2);
    assert(result.negativeBranch);

    assert(MASS1C61InterpolationLookup::resolve(view, 0x00, result));
    assert(!result.lookupPerformed);
}

void testMASS1C61InterpolationArithmetic() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    const std::array<std::uint8_t, 12> positive{{
        0x80, 0x88, 0x90, 0x98, 0xa1, 0xab,
        0xb5, 0xc0, 0xcb, 0xd7, 0xe4, 0xf2
    }};
    const std::array<std::uint8_t, 12> negative{{
        0xff, 0xf2, 0xe4, 0xd7, 0xcb, 0xc0,
        0xb5, 0xab, 0xa1, 0x98, 0x90, 0x88
    }};
    std::copy(positive.begin(), positive.end(), romBytes.begin() + 0x11f0);
    std::copy(negative.begin(), negative.end(), romBytes.begin() + 0x11fc);
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1C61InterpolationLookupResult lookup{};
    assert(MASS1C61InterpolationLookup::resolve(view, 0x07, lookup));
    const auto positiveResult =
        MASS1C61InterpolationArithmetic::apply(lookup, 0x12, 0x34, 0x01);
    assert(positiveResult.value24 == 0x01ce1a);
    assert(positiveResult.r2 == 0x1a && positiveResult.r3 == 0xce &&
           positiveResult.r4 == 0x01);

    assert(MASS1C61InterpolationLookup::resolve(view, 0xf9, lookup));
    const auto negativeResult =
        MASS1C61InterpolationArithmetic::apply(lookup, 0x12, 0x34, 0x01);
    assert(negativeResult.value24 == 0x00cdc8);
    assert(negativeResult.r2 == 0xc8 && negativeResult.r3 == 0xcd &&
           negativeResult.r4 == 0x00);

    assert(MASS1C61InterpolationLookup::resolve(view, 0x00, lookup));
    const auto unchanged =
        MASS1C61InterpolationArithmetic::apply(lookup, 0x12, 0x34, 0x01);
    assert(unchanged.value24 == 0x013412);
}

void testMASS1EDDLookupIndexBuilder() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    for (std::size_t i = 0; i < 128; ++i)
        romBytes[0x1288 + i] = static_cast<std::uint8_t>(i);
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1EDDLookupResult result{};
    // B=RL(0x21)=0x42, ordinary path: (~high(MUL))>>1 = 0x6C.
    assert(MASS1EDDLookupIndexBuilder::build(view, 0x12, 0x35, 0x21, result));
    assert(result.lookupPerformed && !result.bSignBranch);
    assert(result.productHighByte == 0x26 && result.tableIndex == 0x6c);
    assert(result.curveValue == 0x6c);

    // Opcode.6 selects complemented RAM[0x30] when opcode.0 is clear.
    assert(MASS1EDDLookupIndexBuilder::build(view, 0x52, 0x81, 0x41, result));
    assert(result.lookupPerformed && result.bSignBranch);
    assert(result.productHighByte == 0x7f && result.tableIndex == 0x7f);

    // Sign branch with a non-saturating high byte returns B directly.
    assert(MASS1EDDLookupIndexBuilder::build(view, 0x02, 0x12, 0x40, result));
    assert(result.bSignBranch && result.productHighByte == 0x12);
    assert(result.tableIndex == 0x12);

    // R4=0 is an early alternate path and must not access 0x1288.
    assert(MASS1EDDLookupIndexBuilder::build(view, 0x12, 0x35, 0x00, result));
    assert(!result.lookupPerformed);
}

void testMASS1EDDParameterPipeline() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    for (std::size_t i = 0; i < 128; ++i)
        romBytes[0x1288 + i] = 0x55; // fixed curve value for deterministic pipeline tests
    romBytes[0x1308 + 0x55] = 0xa6;

    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));
    MASS1EDDParameterPipelineResult result{};

    // R4==0 skips both ROM tables. With R7==0, B remains the original R3.
    assert(MASS1EDDParameterPipeline::process(
        view, 0x04, 0x22, 0x33, 0x00, 0x00, 0x10,
        0x1200, 0x02, 0x90, 0x00, 0x88, result));
    assert(result.r4 == 0xff && result.coefficientB == 0x33);
    assert(!result.nonlinearLookupPerformed && !result.externalReadRequired);

    // Full nonlinear path: 0x1288 produces 0x55, then all three gates allow
    // 0x1308 to map it to 0xA6. R7=0 skips the external 0x2381/0x1848 tail.
    assert(MASS1EDDParameterPipeline::process(
        view, 0x04, 0x22, 0x33, 0x21, 0x00, 0x10,
        0x1200, 0x02, 0x90, 0x00, 0x88, result));
    assert(result.r4 == 0xa6 && result.coefficientB == 0x33);
    assert(result.nonlinearLookupPerformed && result.quantizeLookupUsed);
    assert(!result.externalReadRequired && !result.externalTransformApplied);

    // R7 nonzero invokes 0x2381 then 0x1848. The caller supplies the byte
    // read from the computed P3-selected address.
    assert(MASS1EDDParameterPipeline::process(
        view, 0x04, 0x22, 0x5d, 0x00, 0x00, 0x10,
        0x1200, 0x02, 0x90, 0x40, 0x80, result));
    const auto expected = MASS1848Arithmetic::execute(0x80, 0x40, 0x5d);
    assert(result.r4 == 0xff && result.externalReadRequired);
    assert(result.externalAddress == 0x1260);
    assert(result.externalTransformApplied);
    assert(result.coefficientB == expected.value);
    assert(result.externalTransform.overflow == expected.overflow);
}

void testMASS1EDDPostLookup() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    romBytes[0x1308 + 0x55] = 0xa6;
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1EDDPostLookupResult result{};
    // All three gates pass: RAM[3F].7=0, RAM[40].4=1, opcode.2=1.
    assert(MASS1EDDPostLookup::apply(
        view, 0x04, 0x00, 0x10, 0x33, 0x55, result));
    assert(result.quantizeLookupUsed && result.r4 == 0xa6);
    assert(result.coefficientB == 0x33 && !result.fallbackSignCorrection);

    // Gate fails on RAM[3F].7: plain R3*curve high byte, R4 sentinel.
    assert(MASS1EDDPostLookup::apply(
        view, 0x02, 0x80, 0x10, 0x80, 0x80, result));
    assert(!result.quantizeLookupUsed && result.r4 == 0xff);
    assert(result.coefficientB == 0x40 && !result.fallbackSignCorrection);

    // Opcode.6 set and opcode.0 clear activates complemented-R3 multiply,
    // then adds the original R3 to the high product byte.
    assert(MASS1EDDPostLookup::apply(
        view, 0x40, 0x80, 0x00, 0x20, 0x40, result));
    assert(result.r4 == 0xff && result.fallbackSignCorrection);
    assert(result.coefficientB == 0x57);

    // Common nonzero guard: a zero high product with nonzero R3 becomes 1.
    assert(MASS1EDDPostLookup::apply(
        view, 0x01, 0x80, 0x00, 0x01, 0x01, result));
    assert(result.coefficientB == 1 && result.r4 == 0xff);
}

void testMASS2381AddressBuilder() {
    const auto low = MASS2381AddressBuilder::resolve(0x1200, 0x03, 0x20);
    assert(low.selector == 3 && low.offset == 0x0a && low.address == 0x129a);

    const auto clamped = MASS2381AddressBuilder::resolve(0x1200, 0x03, 0x70);
    assert(clamped.selector == 3 && clamped.offset == 0x2f && clamped.address == 0x12bf);

    const auto zeroOffset = MASS2381AddressBuilder::resolve(0x1200, 0x02, 0x90);
    assert(zeroOffset.selector == 2 && zeroOffset.offset == 0x00 && zeroOffset.address == 0x1260);

    const auto wrap = MASS2381AddressBuilder::resolve(0xfff0, 0x00, 0x20);
    assert(wrap.selector == 0 && wrap.offset == 0x0a && wrap.address == 0xfffa);

    // Caller-side preprocessing paths: R5 high nibble or an external byte.
    const std::uint8_t rawR5 = 0x3f;
    const auto fromR5 = MASS2381AddressBuilder::resolve(
        0x1200, static_cast<std::uint8_t>(((rawR5 << 4) | (rawR5 >> 4)) & 0x03),
        0x20);
    assert(fromR5.selector == 3 && fromR5.address == low.address);
    const auto fromExternalByte = MASS2381AddressBuilder::resolve(
        0x1200, static_cast<std::uint8_t>(0xA7 & 0x03), 0x20);
    assert(fromExternalByte.selector == 3 && fromExternalByte.address == low.address);
}

void testMASSModulationScaleMode41() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    const std::array<std::uint8_t, 8> table0{{0x80, 0x90, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xf0}};
    const std::array<std::uint8_t, 8> table1{{0x10, 0x20, 0x38, 0x50, 0x70, 0x90, 0xc0, 0xe0}};
    std::copy(table0.begin(), table0.end(), romBytes.begin() + 0x11e0);
    std::copy(table1.begin(), table1.end(), romBytes.begin() + 0x11e8);
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASSModulationScaleResult result{};
    assert(MASSModulationScaleMode41::apply(view, 0x41, 0x80, 0x00, 0x7f, result));
    assert(result.combinedCoefficient == 0x80 && result.value == 0x3f);

    assert(MASSModulationScaleMode41::apply(view, 0x41, 0x00, 0x80, 0x7f, result));
    assert(result.combinedCoefficient == 0x0f && result.value == 0x07);

    assert(MASSModulationScaleMode41::apply(view, 0x41, 0x80, 0x80, 0x7f, result));
    assert(result.combinedCoefficient == 0x08 && result.value == 0x03);

    assert(!MASSModulationScaleMode41::apply(view, 0x01, 0x80, 0x80, 0x7f, result));
}

void testMASS1EDDFullParameterPipeline() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    for (std::size_t i = 0; i < 128u; ++i)
        romBytes[0x1288u + i] = static_cast<std::uint8_t>(i);
    for (std::size_t i = 0; i < 256u; ++i)
        romBytes[0x1308u + i] = static_cast<std::uint8_t>(i);
    const std::array<std::uint8_t, 8> modulationA{{
        0x80, 0x90, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xf0
    }};
    const std::array<std::uint8_t, 8> modulationB{{
        0x10, 0x20, 0x38, 0x50, 0x70, 0x90, 0xc0, 0xe0
    }};
    std::copy(modulationA.begin(), modulationA.end(), romBytes.begin() + 0x11e0);
    std::copy(modulationB.begin(), modulationB.end(), romBytes.begin() + 0x11e8);

    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1EDDFullParameterPipelineResult result{};

    // R4=0 bypasses the nonlinear table/external-read stage. The complete
    // 0x41 path then applies the 0x11E0 coefficient table to R3.
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x41, 0x35, 0x40, 0x00, 0x00, 0x00,
        0x1200, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x80, 0x00, result));
    assert(!result.nonlinearAndExternal.nonlinearLookupPerformed);
    assert(!result.nonlinearAndExternal.externalReadRequired);
    assert(result.nonlinearAndExternal.coefficientB == 0x40);
    assert(result.slotCoefficient.modulationApplied);
    assert(result.slotCoefficient.coefficientB == 0x20);

    // The 0x01 selector uses the alternate 0x1890 arithmetic on RAM[0x43].
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x01, 0x10, 0x40, 0x00, 0x00, 0x00,
        0x1200, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x80, result));
    assert(result.slotCoefficient.modulationApplied);
    assert(result.slotCoefficient.coefficientB ==
           MASS1890Arithmetic::apply(0x80, 0x40));

    // The 0x40 selector takes the complementary RAM[0x41] branch.
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x40, 0x10, 0x40, 0x00, 0x00, 0x00,
        0x1200, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x80, 0x00, result));
    assert(result.slotCoefficient.modulationApplied);
    assert(result.slotCoefficient.coefficientB ==
           MASS1890Arithmetic::apply(0x80, 0x40));

    // Mask 0x00 bypasses both the slot scale and modulation arithmetic.
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x00, 0x10, 0x40, 0x00, 0x00, 0x00,
        0x1200, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x80, 0x80, result));
    assert(!result.slotCoefficient.slotOpcodeScaleApplied);
    assert(!result.slotCoefficient.modulationApplied);
    assert(result.slotCoefficient.coefficientB == 0x40);

    // Opcode bit1 selects the two-stage RL/MUL scale before the modulation
    // dispatch; RAM[0x41] then applies the independent 0x40 alternate path.
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x42, 0x10, 0xff, 0x00, 0x00, 0x00,
        0x1200, 0x00, 0x80, 0x00, 0x00,
        0x40, 0x01, 0x80, 0x00, result));
    assert(result.slotCoefficient.slotOpcodeScaleApplied);
    assert(result.slotCoefficient.modulationApplied);

    // Full pipeline with R7!=0: the caller-provided byte is passed through
    // the 0x2381 address stage and 0x1848 arithmetic before the modulation
    // coefficient branch consumes the updated coefficient.
    MASS1EDDFullParameterPipelineResult externalResult{};
    assert(MASS1EDDFullParameterPipeline::process(
        view, 0x41, 0x35, 0x40, 0x21, 0x00, 0x00,
        0x1200, 0x02, 0x20, 0x40, 0x80,
        0x00, 0x00, 0x80, 0x00, externalResult));
    MASS1EDDParameterPipelineResult externalBase{};
    assert(MASS1EDDParameterPipeline::process(
        view, 0x41, 0x35, 0x40, 0x21, 0x00, 0x00,
        0x1200, 0x02, 0x20, 0x40, 0x80, externalBase));
    assert(externalBase.externalReadRequired);
    assert(externalBase.externalAddress ==
           MASS2381AddressBuilder::resolve(0x1200, 0x02, 0x20).address);
    assert(externalBase.externalTransformApplied);
    MASS1EDDSlotCoefficientResult externalSlot{};
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x41, externalBase.coefficientB,
        0x00, 0x00, 0x80, 0x00, externalSlot));
    assert(externalResult.nonlinearAndExternal.coefficientB ==
           externalBase.coefficientB);
    assert(externalResult.slotCoefficient.coefficientB ==
           externalSlot.coefficientB);
}

void testMASS1EDDSlotCoefficientStage() {
    std::vector<std::uint8_t> romBytes(0x20000, 0xff);
    const std::array<std::uint8_t, 8> table0{{0x80, 0x90, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xf0}};
    const std::array<std::uint8_t, 8> table1{{0x10, 0x20, 0x38, 0x50, 0x70, 0x90, 0xc0, 0xe0}};
    std::copy(table0.begin(), table0.end(), romBytes.begin() + 0x11e0);
    std::copy(table1.begin(), table1.end(), romBytes.begin() + 0x11e8);
    MASSFirmwareROMView view;
    assert(view.attach(romBytes.data(), romBytes.size()));

    MASS1EDDSlotCoefficientResult result{};

    // Opcode bit1 enables the two-MUL scale: RL(40)=80; high(80*FF)=7F;
    // RL(7F)=FE; high(FE*FF)=FD.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x02, 0xff, 0x40, 0xff, 0x00, 0x00, result));
    assert(result.slotOpcodeScaleApplied && !result.modulationApplied);
    assert(result.coefficientB == 0xfd);

    // The second MUL can produce zero; nonzero RAM[32] forces coefficient 1.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x02, 0xff, 0x40, 0x01, 0x00, 0x00, result));
    assert(result.coefficientB == 1);

    // Opcode bit1 clear bypasses the slot scale; mode 0x41 modulation still
    // runs when either RAM[0x41] or RAM[0x43] is nonzero.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x41, 0x40, 0x00, 0x00, 0x80, 0x00, result));
    assert(!result.slotOpcodeScaleApplied && result.modulationApplied);
    assert(result.coefficientB == 0x20);

    // 0x01 dispatches RAM[0x43] through the alternate 0x1890 entry.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x01, 0x7f, 0x00, 0x00, 0x80, 0x40, result));
    assert(result.modulationApplied && result.coefficientB == 0x7f);

    // 0x40 dispatches RAM[0x41] through the same entry's ACC.7 sign branch.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x40, 0x7f, 0x00, 0x00, 0x80, 0x40, result));
    assert(result.modulationApplied && result.coefficientB == 0x00);

    // If the selected side is zero, 0x23C7 returns without changing R2,
    // even if the other modulation byte is nonzero.
    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x01, 0x55, 0x00, 0x00, 0x80, 0x00, result));
    assert(!result.modulationApplied && result.coefficientB == 0x55);

    assert(MASS1EDDSlotCoefficientStage::apply(
        view, 0x40, 0x55, 0x00, 0x00, 0x00, 0x80, result));
    assert(!result.modulationApplied && result.coefficientB == 0x55);
}

void testMASS1890Arithmetic() {
    // Entry 0x1890 joins the second half of 0x1848. These vectors cover
    // both ACC.7 entry paths and the resulting multiply/accumulate byte.
    assert(MASS1890Arithmetic::apply(0x40, 0x7f) == 0x7f);
    assert(MASS1890Arithmetic::apply(0x80, 0x7f) == 0x00);
    assert(MASS1890Arithmetic::apply(0xc0, 0x7f) == 0x40);
    assert(MASS1890Arithmetic::apply(0x20, 0x40) == 0x4f);
}

void testMASSIndexedPairMathProjection() {
    // The fixed IC4 coefficient tables are copied byte-for-byte from the
    // descrambled v1.05 ROM at code addresses 0x0098 and 0x00C8.
    constexpr std::array<std::uint8_t, 48> negativeTable{{
        0x00u,0x00u,0x0eu,0x5eu, 0x0eu,0x5eu,0x0du,0x90u,
        0x1bu,0xeeu,0x0cu,0xcdu, 0x28u,0xbbu,0x0cu,0x15u,
        0x34u,0xd0u,0x0bu,0x67u, 0x40u,0x37u,0x0au,0xc4u,
        0x4au,0xfbu,0x0au,0x29u, 0x55u,0x24u,0x09u,0x97u,
        0x5eu,0xbbu,0x09u,0x0du, 0x67u,0xc8u,0x08u,0x8bu,
        0x70u,0x53u,0x08u,0x10u, 0x78u,0x63u,0x07u,0x9du
    }};
    constexpr std::array<std::uint8_t, 48> positiveTable{{
        0x00u,0x00u,0x07u,0x9cu, 0x07u,0x9cu,0x08u,0x11u,
        0x0fu,0xadu,0x08u,0x8bu, 0x18u,0x38u,0x09u,0x0du,
        0x21u,0x45u,0x09u,0x97u, 0x2au,0xdcu,0x0au,0x29u,
        0x35u,0x05u,0x0au,0xc4u, 0x3fu,0xc9u,0x0bu,0x67u,
        0x4bu,0x30u,0x0cu,0x15u, 0x57u,0x45u,0x0cu,0xcdu,
        0x64u,0x12u,0x0du,0x90u, 0x71u,0xa2u,0x0eu,0x5eu
    }};
    std::array<std::uint8_t, 0x1408> romBytes{};
    std::copy(negativeTable.begin(), negativeTable.end(),
              romBytes.begin() + MASSIndexedPairMathProjection::kNegativeTableAddress);
    std::copy(positiveTable.begin(), positiveTable.end(),
              romBytes.begin() + MASSIndexedPairMathProjection::kPositiveTableAddress);
    MASSFirmwareROMView firmware;
    assert(firmware.attach(romBytes.data(), romBytes.size()));

    // Note 72 slot 12: both independent firmware callers (RAM[0x29]=0
    // and RAM[0x29]=1) select the positive table's first record and produce
    // the captured pair 00 06 with guard=0x0F and RAM[0x2A]=0x40.
    auto result = MASSIndexedPairMathProjection::apply(
        firmware, 0x0fu, 0x00u, 0x40u);
    assert(result.valid && !result.zeroGuardBypass && !result.negativeInput);
    assert(result.scale == 0xf0u);
    assert(result.tableAddress == 0x00c8u && result.recordAddress == 0x00c8u);
    assert(result.base == 0x0000u && result.slope == 0x079cu);
    assert(result.fraction == 0x00efu);
    assert(result.interpolated == 0x0006u && result.value == 0x0006u);

    result = MASSIndexedPairMathProjection::apply(
        firmware, 0x0fu, 0x01u, 0x40u);
    assert(result.valid && result.value == 0x0006u);

    // A higher segment selects record 3 at 0x00D4; the projected output
    // includes its ROM base plus the firmware's three-product interpolation.
    result = MASSIndexedPairMathProjection::apply(
        firmware, 0x0fu, 0x00u, 0x50u);
    assert(result.valid && !result.negativeInput);
    assert(result.tableIndex == 0x0cu && result.recordAddress == 0x00d4u);
    assert(result.base == 0x1838u && result.slope == 0x090du);
    assert(result.fraction == 0xc0efu);
    assert(result.interpolated == 0x06d2u);
    assert(result.value == 0x1f0au);

    // Sign-selected table and final two's-complement path.
    result = MASSIndexedPairMathProjection::apply(
        firmware, 0x02u, 0x00u, 0x00u);
    assert(result.valid && result.negativeInput);
    assert(result.tableAddress == 0x0098u && result.recordAddress == 0x009cu);
    assert(result.base == 0x0e5eu && result.slope == 0x0d90u);
    assert(result.value == 0xe4dfu);

    // The real routine branches around all coefficient and multiply work
    // when the selected per-slot guard byte is zero.
    result = MASSIndexedPairMathProjection::apply(
        firmware, 0x00u, 0x55u, 0xaau);
    assert(result.valid && result.zeroGuardBypass);
    assert(result.value == 0u && result.tableAddress == 0u);
}

void testMASS1848Arithmetic() {
    const auto ordinary = MASS1848Arithmetic::execute(0x01, 0x4d, 0x5d);
    assert(ordinary.value == 0x5d && !ordinary.carryOut &&
           !ordinary.overflow && !ordinary.saturated);
    assert(ordinary.bRegister == 0x00u);

    // A set ACC.7 causes sign normalization; each XCH is followed by a
    // fresh test of the current accumulator sign bit.
    const auto signedInputs = MASS1848Arithmetic::execute(0x20, 0x70, 0xf0);
    assert(signedInputs.value == 0xed && signedInputs.carryOut &&
           !signedInputs.overflow && !signedInputs.saturated);
    assert(signedInputs.bRegister == 0x9cu);

    // Signed overflow with no carry saturates upward to 0x7F.
    const auto clampPositive = MASS1848Arithmetic::execute(0x7f, 0x7f, 0x7f);
    assert(clampPositive.value == 0x7f && !clampPositive.carryOut &&
           clampPositive.overflow && clampPositive.saturated);
    assert(clampPositive.bRegister == 0x82u);

    // Signed overflow with carry saturates downward to 0x81.
    const auto clampNegative = MASS1848Arithmetic::execute(0x80, 0x81, 0x81);
    assert(clampNegative.value == 0x81 && clampNegative.carryOut &&
           clampNegative.overflow && clampNegative.saturated);
    assert(clampNegative.bRegister == 0x81u);

    // The live IC4 path at 0x2089..0x208E turns the second 0x1848
    // accumulator result into the R3/R4 fields used by the command builder.
    const auto velocity100Fields = MASS1848CommandFieldProjection::apply(0x0f);
    assert(velocity100Fields.r3 == 0x78 && velocity100Fields.r4 == 0x78);
    const auto velocity50Fields = MASS1848CommandFieldProjection::apply(0x53);
    assert(velocity50Fields.r3 == 0x98 && velocity50Fields.r4 == 0x9a);

    // R3 is the high-five-bit projection of R4 for every possible input byte.
    for (unsigned value = 0; value < 0x100u; ++value) {
        const auto fields = MASS1848CommandFieldProjection::apply(
            static_cast<std::uint8_t>(value));
        assert(fields.r3 == static_cast<std::uint8_t>(fields.r4 & 0xf8u));
    }
}

void testFirmwareROMTableView() {
    std::vector<std::uint8_t> synthetic(0x20000, 0xff);
    synthetic[0x1288] = 0x12;
    synthetic[0x1308 + 0x12] = 0x58;
    synthetic[0x11e0] = 0x80;
    MASSFirmwareROMView view;
    assert(!view.isAttached());
    assert(!view.attach(nullptr, synthetic.size()));
    assert(!view.attach(synthetic.data(), 0x1407));
    assert(view.attach(synthetic.data(), synthetic.size()));
    std::uint8_t value = 0;
    assert(view.read(MASSFirmwareLookupTable::modulationScale11E0, 0, value) && value == 0x80);
    assert(view.lookupNonlinearScale(0, value) && value == 0x58);
    assert(!view.read(MASSFirmwareLookupTable::nonlinearScale1288, 128, value));
    assert(!view.read(MASSFirmwareLookupTable::quantizeMap1308, 256, value));
    view.detach();
    assert(!view.isAttached());
    assert(!view.read(MASSFirmwareLookupTable::nonlinearScale1288, 0, value));
}

void testActualFirmwareROMTables(const char* path) {
    std::ifstream file(path, std::ios::binary);
    assert(file.good());
    std::vector<std::uint8_t> image(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(image.size() == 0x20000);
    MASSFirmwareROMView view;
    assert(view.attach(image.data(), image.size()));
    std::uint8_t value = 0;
    assert(view.read(MASSFirmwareLookupTable::modulationScale11E0, 0, value) && value == 0x80);
    assert(view.read(MASSFirmwareLookupTable::modulationScale11E0, 7, value) && value == 0xf0);
    assert(view.read(MASSFirmwareLookupTable::modulationScale11E8, 0, value) && value == 0x10);
    assert(view.read(MASSFirmwareLookupTable::modulationScale11E8, 7, value) && value == 0xe0);
    assert(view.read(MASSFirmwareLookupTable::interpolationCurve11F0, 0, value) && value == 0x80);
    assert(view.read(MASSFirmwareLookupTable::interpolationCurve11F0, 11, value) && value == 0xf2);
    assert(view.read(MASSFirmwareLookupTable::interpolationCurve11FC, 0, value) && value == 0xff);
    assert(view.read(MASSFirmwareLookupTable::interpolationCurve11FC, 11, value) && value == 0x88);
    assert(view.read(MASSFirmwareLookupTable::parameterMap1208, 0, value) && value == 0x00);
    assert(view.read(MASSFirmwareLookupTable::parameterMap1208, 127, value) && value == 0x7f);
    assert(view.read(MASSFirmwareLookupTable::nonlinearScale1288, 0, value) && value == 0x00);
    assert(view.read(MASSFirmwareLookupTable::nonlinearScale1288, 127, value) && value == 0xff);
    assert(view.read(MASSFirmwareLookupTable::quantizeMap1308, 0, value) && value == 0x00);
    assert(view.read(MASSFirmwareLookupTable::quantizeMap1308, 255, value) && value == 0xf8);
    for (const auto table : {MASSFirmwareLookupTable::parameterMap1208,
                             MASSFirmwareLookupTable::nonlinearScale1288,
                             MASSFirmwareLookupTable::quantizeMap1308}) {
        std::uint8_t previous = 0;
        for (std::size_t i = 0; i < MASSFirmwareROMView::tableLength(table); ++i) {
            assert(view.read(table, i, value));
            if (i != 0) assert(value >= previous);
            previous = value;
        }
    }
    for (std::size_t index = 0; index < 128; ++index)
        assert(view.lookupNonlinearScale(static_cast<std::uint8_t>(index), value));

    // Full Note-72 1C61 execution snapshot recovered from the live IC4 trace:
    // group-08 command R7=F6 is replaced by normalized R7=75 at 0x1D45;
    // loaded base DPTR=3903 is then advanced to 3978 at 0x1D95.
    MASSResourceCommand note72PitchCommand{};
    note72PitchCommand.kind = MASSResourceCommandKind::pitchParameter;
    note72PitchCommand.opcode = 0x08u;
    note72PitchCommand.length = 7u;
    note72PitchCommand.bytes = {{
        0x08u, 0x20u, 0x18u, 0xa0u, 0xf6u, 0x00u, 0x00u
    }};
    MASS1C61PitchExecutionSnapshot note72PitchSnapshot{};
    note72PitchSnapshot.interpolationControl2067 = 0x00u;
    note72PitchSnapshot.hasCapturedInterpolationControl = true;
    note72PitchSnapshot.secondaryTableBasePointer = 0x3903u;
    note72PitchSnapshot.secondaryTableIndexR3 = 0x18u;
    note72PitchSnapshot.secondaryTableBankSelectR4 = 0xa0u;
    note72PitchSnapshot.ram2F = 0x75u;
    note72PitchSnapshot.hasCapturedSecondaryAddressInputs = true;
    note72PitchSnapshot.directRam34 = 0x80u;
    note72PitchSnapshot.hasCapturedAccumulatorInputSource = true;
    const auto note72Pitch = MASS1C61PitchParameterExecutionProjection::execute(
        view, note72PitchCommand, note72PitchSnapshot);
    assert(note72Pitch.ready());
    assert(note72Pitch.commandFields.r7 == 0xf6u); // resource byte, not live fetch R7
    assert(note72Pitch.secondaryAddress.address == 0x3903u);
    assert(note72Pitch.secondaryAddress.normalizedIndex == 0x75u);
    assert(note72Pitch.accumulatorInputRoute.clearedAFromR4Bit5);
    assert(note72Pitch.accumulatorInputRoute.initialA == 0x00u);
    assert(note72Pitch.accumulatorInputRoute.sum == 0x80u);
    assert(!note72Pitch.accumulatorInputRoute.overflow);
    assert(note72Pitch.accumulatorInputRoute.accumulatorR2 == 0x80u);
    assert(note72Pitch.accumulatorInputRoute.normalizedR7 == 0x75u);
    assert(note72Pitch.secondaryFetchAddress.address == 0x3978u);
    assert(!note72Pitch.secondaryFetchAddress.pageCarry);
    assert((note72Pitch.secondaryTableBytes.bytes ==
            std::array<std::uint8_t, 3>{{0x53u, 0x99u, 0x01u}}));
    assert(note72Pitch.packedFields.r3 == 0x2au);
    assert(note72Pitch.packedFields.r4 == 0x33u);
    assert(note72Pitch.packedFields.r5 == 0x53u);
    assert(note72Pitch.packedFields.r6 == 0x99u);
    assert(note72Pitch.packedFields.r7 == 0x01u);
    assert(note72Pitch.accumulator.r2 == 0xbeu);
    assert(note72Pitch.accumulator.r3 == 0x7fu);
    assert(note72Pitch.accumulator.r4 == 0x01u);

    // Known Note-66 secondary lookup: the real descrambled IC4 code image
    // contains three MOVC bytes at 0x397E / +0x80 / +0x100.
    MASS1C61SecondaryTableBytes note66Table{};
    assert(MASS1C61SecondaryTableReader::read(view, 0x397eu, note66Table));
    assert((note66Table.bytes ==
            std::array<std::uint8_t, 3>{{0x05u, 0x43u, 0x02u}}));
    const auto note66Fields = MASS1C61PackedLookupDecoder::decode(note66Table);
    assert(note66Fields.r3 == 0x60u && note66Fields.r4 == 0x48u);
    assert(note66Fields.r5 == 0x05u && note66Fields.r6 == 0x43u &&
           note66Fields.r7 == 0x02u);

    // Stage-projection fixture: the raw register snapshot and address inputs
    // are explicit test values. This validates the real ROM lookup bytes,
    // packed decoder and accumulator composition without claiming that these
    // synthetic seven bytes are the complete live Note-66 command chain.
    MASSResourceCommand pitchProjectionFixture{};
    pitchProjectionFixture.kind = MASSResourceCommandKind::pitchParameter;
    pitchProjectionFixture.opcode = 0x08u;
    pitchProjectionFixture.length = 7u;
    pitchProjectionFixture.bytes = {{
        0x08u, 0x80u, 0x18u, 0xa0u, 0x00u, 0x00u, 0x00u
    }};
    MASS1C61PitchExecutionSnapshot pitchProjectionSnapshot{};
    pitchProjectionSnapshot.interpolationControl2067 = 0x00u;
    pitchProjectionSnapshot.hasCapturedInterpolationControl = true;
    pitchProjectionSnapshot.secondaryTableBasePointer = 0x3966u;
    pitchProjectionSnapshot.secondaryTableIndexR3 = 0x18u;
    pitchProjectionSnapshot.secondaryTableBankSelectR4 = 0xa0u;
    pitchProjectionSnapshot.hasCapturedSecondaryAddressInputs = true;
    // Synthetic stage fixture: exercise the now-explicit 0x1D51 R2 producer
    // with RAM[0x34]=0x80. This is not asserted to be the live Note-66 RAM34
    // value; the adjacent live Note-72 trace has its own independent capture.
    pitchProjectionSnapshot.directRam34 = 0x80u;
    pitchProjectionSnapshot.hasCapturedAccumulatorInputSource = true;
    const auto pitchProjection =
        MASS1C61PitchParameterExecutionProjection::execute(
            view, pitchProjectionFixture, pitchProjectionSnapshot);
    assert(pitchProjection.ready());
    assert(pitchProjection.accumulatorInputRoute.initialA == 0x00u);
    assert(pitchProjection.accumulatorInputRoute.sum == 0x80u);
    assert(pitchProjection.accumulatorInputRoute.accumulatorR2 == 0x80u);
    assert(pitchProjection.accumulatorInputR2 == 0x80u);
    assert(pitchProjection.secondaryFetchAddress.address == 0x397eu);
    assert(pitchProjection.accumulator.r2 == 0xd5u);
    assert(pitchProjection.accumulator.r3 == 0x1eu);
    assert(pitchProjection.accumulator.r4 == 0x02u);
}

void testOriginalVoiceProgramRuntime(
    const char* romPath, const char* firmwarePath = nullptr) {
    std::ifstream input(romPath, std::ios::binary);
    assert(input.good());
    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    MASSResourceROM rom;
    assert(rom.load(bytes.data(), bytes.size()));

    MASSResourceProgramCatalog catalog;
    assert(catalog.loadBothFirmwareFlagVariants(rom));

    std::vector<std::uint8_t> firmwareCode;
    if (firmwarePath != nullptr) {
        // The second CI invocation supplies the real descrambled IC4 image;
        // use its firmware address permutation for the C000-FFFF resource.
        std::ifstream firmwareInput(firmwarePath, std::ios::binary);
        assert(firmwareInput.good());
        firmwareCode.assign(
            std::istreambuf_iterator<char>(firmwareInput),
            std::istreambuf_iterator<char>());
    } else {
        // First invocation has only IC51 available. Use an identity map strictly
        // to exercise the resource-binding API; no board map is inferred here.
        firmwareCode.resize(
            static_cast<std::size_t>(MASSIC51ExternalSoundMemoryImage::kFirmwareMapAddress) +
            MASSIC51ExternalSoundMemoryImage::kFirmwareMapSize, 0);
        for (std::size_t i = 0; i < MASSIC51ExternalSoundMemoryImage::kFirmwareMapSize; ++i)
            firmwareCode[MASSIC51ExternalSoundMemoryImage::kFirmwareMapAddress + i] =
                static_cast<std::uint8_t>(i);
    }
    MASSIC51ExternalSoundMemoryImage externalImage;
    assert(externalImage.load(
        rom, firmwareCode.data(), firmwareCode.size()));
    assert(externalImage.isLoaded());
    assert(externalImage.loadedByteCount() == 13647u);


    MASSOriginalVoiceProgramRuntime runtime;
    runtime.setProgramCatalog(&catalog);
    runtime.setExternalSoundMemoryImage(&externalImage);

    VoiceSlot voice{};
    voice.active = true;
    voice.part = 2;
    voice.channel = 3;
    voice.note = 65;
    voice.velocity = 104;
    voice.bankNumber = 0;
    voice.soundNumber = 0;
    voice.drumSetNumber = 0xffu;

    assert(runtime.noteOn(4, voice));
    const auto* binding = runtime.bindingForVoice(4);
    assert(binding != nullptr && binding->active);
    assert(binding->part == voice.part && binding->note == voice.note);
    assert(binding->bankNumber == 0 && binding->soundNumber == 0);
    assert(binding->variants[0] != nullptr && binding->variants[1] != nullptr);
    assert(!binding->variants[0]->firmwareFlag0ASet);
    assert(binding->variants[1]->firmwareFlag0ASet);
    assert(binding->descriptorAddress == binding->variants[0]->descriptorAddress);
    assert(binding->streamPointer ==
           binding->variants[0]->descriptor.commandStreamPointer);
    assert(binding->commandCount == binding->variants[0]->stream.commands.size());

    // Both transient firmware-flag paths remain separately addressable.
    const auto* normal = runtime.programForVoice(4, false);
    const auto* flagA = runtime.programForVoice(4, true);
    assert(normal != nullptr && flagA != nullptr);
    assert(runtime.commandForVoice(4, false, 0) ==
           (normal->stream.commands.empty() ? nullptr : &normal->stream.commands[0]));
    assert(runtime.commandForVoice(4, true, 0) ==
           (flagA->stream.commands.empty() ? nullptr : &flagA->stream.commands[0]));
    assert(runtime.commandForVoice(4, false, normal->stream.commands.size()) == nullptr);

    // The runtime cursor is fixed-size and allocation-free. It walks the
    // decoded firmware command list independently for both transient flag
    // variants and can be rewound when the host voice is restarted.
    runtime.rewindCommandStream(4, false);
    runtime.rewindCommandStream(4, true);
    if (!normal->stream.commands.empty()) {
        assert(runtime.nextCommand(4, false) == &normal->stream.commands[0]);
        assert(runtime.commandCursor(4, false) == 1u);
        assert(runtime.commandCursor(4, true) == 0u);
        runtime.rewindCommandStream(4, false);
        assert(runtime.commandCursor(4, false) == 0u);
        assert(runtime.nextCommand(4, false) == &normal->stream.commands[0]);
    }
    // Preview/commit is a separate transaction boundary: asking the
    // planner to inspect a command must not consume it until the caller has
    // captured the required IC4 handler state and explicitly commits.
    if (!normal->stream.commands.empty()) {
        runtime.rewindCommandStream(4, false);
        const auto* pending = runtime.peekNextCommand(4, false);
        assert(pending == &normal->stream.commands[0]);
        MASSFirmwareCommandBoundaryState previewState{};
        const auto preview = runtime.previewNextCommand(4, false, previewState);
        (void) preview;
        assert(runtime.commandCursor(4, false) == 0u);
        assert(runtime.peekNextCommand(4, false) == pending);
        assert(runtime.advanceCommand(4, false));
        assert(runtime.commandCursor(4, false) == 1u);
        assert(runtime.peekNextCommand(4, false) ==
               (normal->stream.commands.size() > 1u
                    ? &normal->stream.commands[1] : nullptr));
        runtime.rewindCommandStream(4, false);
    }
    // The packet planner must also retain commands whose handler
    // requires a richer IC4 boundary snapshot. A retry with the same
    // incomplete state must not silently skip that resource record.
    runtime.rewindCommandStream(4, false);
    const auto packetPreview = runtime.previewNextCommand(
        4, false, MASSFirmwareCommandBoundaryState{});
    if (packetPreview.status ==
            MASSFirmwarePacketPlanStatus::requiresPitchHandlerState ||
        packetPreview.status ==
            MASSFirmwarePacketPlanStatus::requiresConditionalHandlerState) {
        const auto deferredPacket = runtime.planNextCommand(
            4, false, MASSFirmwareCommandBoundaryState{});
        assert(deferredPacket.status == packetPreview.status);
        assert(runtime.commandCursor(4, false) == 0u);
    }
    runtime.rewindCommandStream(4, false);

    assert(runtime.peekNextCommand(-1, false) == nullptr);
    assert(!runtime.advanceCommand(-1, false));

    // Exercise the live voice-bound stream -> packet-planner handoff on
    // actual factory IC51 data. Search the catalog for the first stream with
    // a packet branch already reconstructed from IC4; no DSP register meaning
    // is asserted by this test.
    const auto originalVoice = voice;
    MASSFirmwareCommandBoundaryState packetState{};
    packetState.ram2B = 0x20u;
    packetState.flag0C = false;
    bool foundRuntimePacket = false;
    for (int bank = 0; bank < 4 && !foundRuntimePacket; ++bank) {
        for (int sound = 0; sound < 128 && !foundRuntimePacket; ++sound) {
            voice.bankNumber = static_cast<std::uint8_t>(bank);
            voice.soundNumber = static_cast<std::uint8_t>(sound);
            assert(runtime.noteOn(4, voice));
            const auto* resource = runtime.programForVoice(4, false);
            if (resource == nullptr) continue;
            std::size_t packetCommandIndex = resource->stream.commands.size();
            for (std::size_t commandIndex = 0;
                 commandIndex < resource->stream.commands.size(); ++commandIndex) {
                const auto candidate = MASSFirmwareResourceCommandPlanner::plan(
                    resource->stream.commands[commandIndex], packetState);
                if (candidate.ready()) {
                    packetCommandIndex = commandIndex;
                    break;
                }
            }
            if (packetCommandIndex == resource->stream.commands.size()) continue;

            runtime.rewindCommandStream(4, false);
            MASSFirmwarePacketPlan livePlan{};
            for (std::size_t commandIndex = 0;
                 commandIndex <= packetCommandIndex; ++commandIndex)
                livePlan = runtime.planNextCommand(4, false, packetState);
            assert(livePlan.ready());
            assert(livePlan.packetCount >= 1u && livePlan.packetCount <= 3u);
            assert(runtime.commandCursor(4, false) == packetCommandIndex + 1u);
            foundRuntimePacket = true;
        }
    }
    assert(foundRuntimePacket);

    // Stage one real flag-0x0A group-00 command through the live program
    // binding. The [0x38,R2,R3,R4] record must land in P2:R0 XDATA, with
    // R0 wrapping inside the same page and no 0x0DB7 packet being queued.
    bool foundRuntimeRecordWrite = false;
    MASSFirmwareCommandBoundaryState recordState{};
    recordState.flag0A = true;
    recordState.ram2D = 0x29u;
    recordState.ram2E = 0xfeu;
    for (int bank = 0; bank < 4 && !foundRuntimeRecordWrite; ++bank) {
        for (int sound = 0; sound < 128 && !foundRuntimeRecordWrite; ++sound) {
            voice.bankNumber = static_cast<std::uint8_t>(bank);
            voice.soundNumber = static_cast<std::uint8_t>(sound);
            assert(runtime.noteOn(4, voice));
            const auto* resource = runtime.programForVoice(4, true);
            if (resource == nullptr) continue;
            std::size_t recordIndex = resource->stream.commands.size();
            for (std::size_t i = 0; i < resource->stream.commands.size(); ++i) {
                const auto& candidate = resource->stream.commands[i];
                if (candidate.kind == MASSResourceCommandKind::conditionalRecord &&
                    !candidate.branchesToExtendedCommand && candidate.length == 4u) {
                    recordIndex = i;
                    break;
                }
            }
            if (recordIndex == resource->stream.commands.size()) continue;

            const auto sourceCommand = resource->stream.commands[recordIndex];
            runtime.rewindCommandStream(4, true);
            for (std::size_t i = 0; i < recordIndex; ++i)
                assert(runtime.advanceCommand(4, true));

            MASSFirmwarePacketPlan recordPlan{};
            assert(runtime.stageNextCommand(4, true, recordState, recordPlan));
            assert(recordPlan.status == MASSFirmwarePacketPlanStatus::recordWriteReady);
            assert(recordPlan.writesRecord && recordPlan.packetCount == 0u);
            assert(recordPlan.advancesRecordWalker);
            assert(recordPlan.nextRam2B == 0x01u);
            assert(recordPlan.nextRam2E == 0x06u);
            assert((recordPlan.recordBytes == std::array<std::uint8_t, 4>{{
                0x38u, sourceCommand.bytes[1], sourceCommand.bytes[2], sourceCommand.bytes[3]
            }}));
            assert(runtime.readXData(0x29u, 0xfeu) == 0x38u);
            assert(runtime.readXData(0x29u, 0xffu) == sourceCommand.bytes[1]);
            assert(runtime.readXData(0x29u, 0x00u) == sourceCommand.bytes[2]);
            assert(runtime.readXData(0x29u, 0x01u) == sourceCommand.bytes[3]);
            assert(runtime.readXData(0x2au, 0x00u) == 0u);
            assert(runtime.commandCursor(4, true) == recordIndex + 1u);
            assert(runtime.queuedPacketCount(4) == 0u);
            foundRuntimeRecordWrite = true;
        }
    }
    assert(foundRuntimeRecordWrite);

    // The transport queue stages complete packet batches before committing
    // the IC51 cursor. Its payload is deliberately still opaque to the DSP.
    const auto* stagedResource = runtime.programForVoice(4, false);
    assert(stagedResource != nullptr);
    runtime.rewindCommandStream(4, false);
    MASSFirmwarePacketPlan staged{};
    bool stagedFactoryPacket = false;
    while (runtime.commandCursor(4, false) < stagedResource->stream.commands.size()) {
        if (!runtime.stageNextCommand(4, false, packetState, staged)) {
            assert(runtime.queuedPacketCount(4) == 0u);
            break;
        }
        if (staged.packetCount != 0u) {
            stagedFactoryPacket = true;
            break;
        }
    }
    assert(stagedFactoryPacket);
    assert(runtime.queuedPacketCount(4) == staged.packetCount);
    MASSFirmwareQueuedPacketBatch queuedBatch{};
    assert(runtime.peekQueuedBatch(4, queuedBatch));
    assert(runtime.queuedBatchCount(4) == 1u);
    assert(queuedBatch.packetCount == staged.packetCount);
    for (std::size_t i = 0; i < staged.packetCount; ++i)
        assert(queuedBatch.packets[i].bytes == staged.packets[i].bytes);
    assert(runtime.consumeQueuedBatch(4));
    assert(runtime.queuedPacketCount(4) == 0u);
    assert(runtime.queuedBatchCount(4) == 0u);
    assert(!runtime.peekQueuedBatch(4, queuedBatch));

    // Capacity failure must leave both the command cursor and the whole
    // queue unchanged. A two-packet batch is rejected with only one slot free.
    std::size_t overflowCommandIndex = stagedResource->stream.commands.size();
    for (std::size_t i = 0; i < stagedResource->stream.commands.size(); ++i) {
        const auto candidate = MASSFirmwareResourceCommandPlanner::plan(
            stagedResource->stream.commands[i], packetState);
        if (candidate.ready() && candidate.packetCount != 0u) {
            overflowCommandIndex = i;
            break;
        }
    }
    assert(overflowCommandIndex < stagedResource->stream.commands.size());
    runtime.rewindCommandStream(4, false);
    for (std::size_t i = 0; i < overflowCommandIndex; ++i)
        assert(runtime.advanceCommand(4, false));

    MASSFirmwarePacketPlan seedBatch{};
    seedBatch.status = MASSFirmwarePacketPlanStatus::ready;
    seedBatch.packetCount = 1u;
    seedBatch.packets[0].bytes = {{0xa1u, 0xb2u, 0xc3u, 0xd4u}};
    for (std::size_t i = 0; i < MASSOriginalVoiceProgramRuntime::kMaximumQueuedPackets - 1u; ++i)
        assert(runtime.enqueuePacketBatch(4, seedBatch));
    assert(runtime.queuedPacketCount(4) ==
           MASSOriginalVoiceProgramRuntime::kMaximumQueuedPackets - 1u);

    auto twoPacketBatch = seedBatch;
    twoPacketBatch.packetCount = 2u;
    assert(!runtime.enqueuePacketBatch(4, twoPacketBatch));
    assert(runtime.queuedPacketCount(4) ==
           MASSOriginalVoiceProgramRuntime::kMaximumQueuedPackets - 1u);

    assert(runtime.enqueuePacketBatch(4, seedBatch));
    assert(runtime.queuedPacketCount(4) ==
           MASSOriginalVoiceProgramRuntime::kMaximumQueuedPackets);
    const auto cursorAtFullQueue = runtime.commandCursor(4, false);
    MASSFirmwarePacketPlan blockedByCapacity{};
    assert(!runtime.stageNextCommand(
        4, false, packetState, blockedByCapacity));
    assert(runtime.commandCursor(4, false) == cursorAtFullQueue);
    assert(runtime.queuedPacketCount(4) ==
           MASSOriginalVoiceProgramRuntime::kMaximumQueuedPackets);
    while (runtime.consumeQueuedBatch(4)) {}
    assert(runtime.queuedPacketCount(4) == 0u);
    assert(runtime.queuedBatchCount(4) == 0u);

    MASSFirmwarePacketPlan retriedAfterDrain{};
    assert(runtime.stageNextCommand(
        4, false, packetState, retriedAfterDrain));
    assert(runtime.commandCursor(4, false) == cursorAtFullQueue + 1u);
    assert(runtime.queuedPacketCount(4) == retriedAfterDrain.packetCount);
    while (runtime.consumeQueuedBatch(4)) {}

    // Consume a real factory group-08 command from the selected voice cursor,
    // while injecting only the still-unresolved 1D2F address-boundary state
    // and a deterministic code-ROM image for the three MOVC table bytes.
    bool foundRuntimePitch = false;
    for (int bank = 0; bank < 4 && !foundRuntimePitch; ++bank) {
        for (int sound = 0; sound < 128 && !foundRuntimePitch; ++sound) {
            voice.bankNumber = static_cast<std::uint8_t>(bank);
            voice.soundNumber = static_cast<std::uint8_t>(sound);
            assert(runtime.noteOn(4, voice));
            const auto* resource = runtime.programForVoice(4, false);
            if (resource == nullptr) continue;

            std::size_t pitchCommandIndex = resource->stream.commands.size();
            MASSPitchParameterRegisterFields pitchFields{};
            for (std::size_t commandIndex = 0;
                 commandIndex < resource->stream.commands.size(); ++commandIndex) {
                if (MASSResourceCommandFieldDecoder::decodePitchParameter(
                        resource->stream.commands[commandIndex], pitchFields)) {
                    pitchCommandIndex = commandIndex;
                    break;
                }
            }
            if (pitchCommandIndex == resource->stream.commands.size()) continue;

            // Use the actual factory pitch record found above. Do not assume
            // the earlier packet-producing preset also contains group 0x08.
            const auto deferredPitchProjection =
                MASSFirmwareResourceCommandPlanner::plan(
                    resource->stream.commands[pitchCommandIndex],
                    MASSFirmwareCommandBoundaryState{});
            assert(deferredPitchProjection.status ==
                   MASSFirmwarePacketPlanStatus::requiresPitchHandlerState);
            runtime.rewindCommandStream(4, false);
            for (std::size_t commandIndex = 0;
                 commandIndex < pitchCommandIndex; ++commandIndex)
                assert(runtime.advanceCommand(4, false));
            const auto deferredPitchCursor = runtime.commandCursor(4, false);
            MASSFirmwarePacketPlan deferredPitchBatch{};
            assert(!runtime.stageNextCommand(
                4, false, MASSFirmwareCommandBoundaryState{},
                deferredPitchBatch));
            assert(runtime.commandCursor(4, false) == deferredPitchCursor);
            assert(runtime.queuedPacketCount(4) == 0u);

            std::vector<std::uint8_t> pitchCodeROM(0x20000u, 0xffu);
            constexpr std::uint16_t targetTableAddress = 0x5000u;
            pitchCodeROM[targetTableAddress] = 0x05u;
            pitchCodeROM[targetTableAddress + 0x80u] = 0x43u;
            pitchCodeROM[targetTableAddress + 0x100u] = 0x02u;
            MASSFirmwareROMView pitchFirmwareROM;
            assert(pitchFirmwareROM.attach(
                pitchCodeROM.data(), pitchCodeROM.size()));

            const auto addressOffset =
                MASS1C61SecondaryTableAddressBuilder::resolve(
                    0u, pitchFields.r3, 0u, pitchFields.r4);
            const auto basePointer = static_cast<std::uint16_t>(
                targetTableAddress - addressOffset.address - addressOffset.normalizedIndex);
            MASS1C61PitchExecutionSnapshot pitchSnapshot{};
            pitchSnapshot.interpolationControl2067 = 0u;
            pitchSnapshot.hasCapturedInterpolationControl = true;
            pitchSnapshot.secondaryTableBasePointer = basePointer;
            pitchSnapshot.hasCapturedSecondaryAddressInputs = true;
            pitchSnapshot.secondaryTableIndexR3 = pitchFields.r3;
            pitchSnapshot.secondaryTableBankSelectR4 = pitchFields.r4;
            pitchSnapshot.ram2F = 0u;
            pitchSnapshot.hasCapturedDirectRamAccumulatorInputs = true;
            // Synthetic handler-boundary R2 input for this cursor plumbing
            // test; the live Note72 test separately derives R2 from RAM[0x34].
            pitchSnapshot.accumulatorInputR2 = pitchFields.r2;
            pitchSnapshot.hasCapturedAccumulatorInputR2 = true;

            runtime.rewindCommandStream(4, false);
            for (std::size_t commandIndex = 0;
                 commandIndex < pitchCommandIndex; ++commandIndex)
                assert(runtime.nextCommand(4, false) != nullptr);
            MASS1C61PitchExecutionSnapshot incompletePitchSnapshot{};
            const auto pitchPreview = runtime.previewNextPitchCommand(
                4, false, pitchFirmwareROM, incompletePitchSnapshot);
            assert(pitchPreview.status ==
                   MASS1C61PitchExecutionStatus::requiresInterpolationControlSnapshot);
            assert(runtime.commandCursor(4, false) == pitchCommandIndex);
            const auto deferredPitch = runtime.planNextPitchCommand(
                4, false, pitchFirmwareROM, incompletePitchSnapshot);
            assert(deferredPitch.status ==
                   MASS1C61PitchExecutionStatus::requiresInterpolationControlSnapshot);
            assert(runtime.commandCursor(4, false) == pitchCommandIndex);
            const auto livePitch = runtime.planNextPitchCommand(
                4, false, pitchFirmwareROM, pitchSnapshot);
            assert(livePitch.ready());
            assert(runtime.commandCursor(4, false) == pitchCommandIndex + 1u);
            assert(livePitch.secondaryFetchAddress.address == targetTableAddress);
            foundRuntimePitch = true;
        }
    }
    assert(foundRuntimePitch);
    voice = originalVoice;
    assert(runtime.noteOn(4, voice));
    normal = runtime.programForVoice(4, false);
    flagA = runtime.programForVoice(4, true);
    assert(normal != nullptr && flagA != nullptr);
    runtime.rewindCommandStream(4, false);
    runtime.rewindCommandStream(4, true);

    while (runtime.nextCommand(4, false) != nullptr) {}
    assert(runtime.commandCursor(4, false) == normal->stream.commands.size());
    assert(runtime.nextCommand(4, false) == nullptr);
    const auto exhaustedPlan = runtime.planNextCommand(4, false, packetState);
    assert(exhaustedPlan.status ==
           MASSFirmwarePacketPlanStatus::commandStreamExhausted);
    assert(exhaustedPlan.packetCount == 0u);
    MASSFirmwareROMView unusedPitchROM;
    MASS1C61PitchExecutionSnapshot unusedPitchSnapshot{};
    const auto exhaustedPitchPlan = runtime.planNextPitchCommand(
        4, false, unusedPitchROM, unusedPitchSnapshot);
    assert(exhaustedPitchPlan.status ==
           MASS1C61PitchExecutionStatus::commandStreamExhausted);
    while (runtime.nextCommand(4, true) != nullptr) {}
    assert(runtime.commandCursor(4, true) == flagA->stream.commands.size());

    std::uint8_t memoryByte = 0;
    assert(runtime.readExternalSoundMemory(0xc000u, memoryByte));
    assert(!runtime.readExternalSoundMemory(0xbfffu, memoryByte));
    assert(!runtime.readExternalSoundMemory(0x0000u, memoryByte));

    runtime.noteOff(4);
    assert(runtime.bindingForVoice(4)->releasing);

    // Legato retargeting and program changes flow through the VoiceSlot even
    // when the host does not call backend noteOn again.
    voice.note = 67;
    voice.velocity = 96;
    voice.bankNumber = 1;
    voice.soundNumber = 5;
    assert(runtime.synchronizeVoice(4, voice));
    binding = runtime.bindingForVoice(4);
    assert(binding->note == 67 && binding->velocity == 96);
    assert(binding->bankNumber == 1 && binding->soundNumber == 5);
    assert(binding->variants[0] != nullptr && binding->variants[1] != nullptr);
    assert(!binding->releasing);

    voice.active = false;
    assert(!runtime.synchronizeVoice(4, voice));
    assert(runtime.bindingForVoice(4) != nullptr &&
           !runtime.bindingForVoice(4)->active);

    // The live backend receives the same catalogs through IMASSVoiceBackend
    // and binds the selected program on each allocated voice. Its audio output
    // is still the explicitly generic diagnostic oscillator at this stage.
    BasicMASSVoiceBackend backend;
    backend.setProgramCatalog(&catalog);
    backend.setExternalSoundMemoryImage(&externalImage);
    backend.prepare(48000.0, 256);
    voice.active = true;
    voice.part = 2;
    voice.channel = 3;
    voice.note = 65;
    voice.velocity = 104;
    voice.bankNumber = 0;
    voice.soundNumber = 0;
    backend.noteOn(1, voice);
    const auto* liveBinding = backend.originalProgramBindingForTesting(1);
    assert(liveBinding != nullptr && liveBinding->active);
    assert(liveBinding->variants[0] != nullptr && liveBinding->variants[1] != nullptr);
    const auto* normalCommand = backend.originalProgramCommandForTesting(1, false, 0);
    const auto* flagACommand = backend.originalProgramCommandForTesting(1, true, 0);
    assert(normalCommand == (liveBinding->variants[0]->stream.commands.empty()
        ? nullptr : &liveBinding->variants[0]->stream.commands[0]));
    assert(flagACommand == (liveBinding->variants[1]->stream.commands.empty()
        ? nullptr : &liveBinding->variants[1]->stream.commands[0]));
    assert(backend.readOriginalSoundMemoryForTesting(0xc000u, memoryByte));
    backend.noteOff(1, voice);
    assert(backend.originalProgramBindingForTesting(1)->releasing);
    backend.resetVoice(1, voice);
    assert(!backend.originalProgramBindingForTesting(1)->active);
}

void testPointerTableAndPartMapping() {
    std::vector<std::uint8_t> image(MASSResourceROM::kImageSize, 0xff);
    writePointerBE(image, MASSResourceBank::bank0, 5, 0x1234);
    writePointerBE(image, MASSResourceBank::bank1, 7, 0xabcd);

    MASSResourceROM rom;
    assert(!rom.isLoaded());
    assert(!rom.load(image.data(), image.size() - 1));
    assert(rom.load(image.data(), image.size()));
    assert(rom.isLoaded());

    std::uint16_t address = 0;
    assert(rom.readResourceDescriptorAddress(MASSResourceBank::bank0, 5, address));
    assert(address == 0x1234);
    assert(rom.readResourceDescriptorAddress(MASSResourceBank::bank1, 7, address));
    assert(address == 0xabcd);

    MASSResourceSelection selection{};
    assert(MASSResourceROM::resolvePartResource(0, 0x35, selection));
    assert(selection.bank == MASSResourceBank::bank0);
    assert(selection.pointerIndex == 0x35 && selection.p3BankMask == 0x07);
    assert(MASSResourceROM::resolvePartResource(1, 0x35, selection));
    assert(selection.bank == MASSResourceBank::bank0);
    assert(selection.pointerIndex == 0xb5 && selection.p3BankMask == 0x07);
    assert(MASSResourceROM::resolvePartResource(2, 0x35, selection));
    assert(selection.bank == MASSResourceBank::bank1);
    assert(selection.pointerIndex == 0x35 && selection.p3BankMask == 0x06);
    assert(MASSResourceROM::resolvePartResource(3, 0x35, selection));
    assert(selection.bank == MASSResourceBank::bank1);
    assert(selection.pointerIndex == 0xb5 && selection.p3BankMask == 0x06);
    assert(MASSResourceROM::resolvePartResource(9, 0x35, selection));
    assert(selection.normalizedPartParameter == 3 && selection.pointerIndex == 0xb5);
    assert(!MASSResourceROM::resolvePartResource(-1, 0x35, selection));

    rom.clear();
    assert(!rom.isLoaded());
    assert(!rom.readResourceDescriptorAddress(MASSResourceBank::bank0, 0, address));
}

void testResourceSelectionRecordParser() {
    const auto part12Address = MASSResourceSelectionRecordParser::addressForRuntimePart(12);
    assert(part12Address.page == 0x29 && part12Address.offset == 0x90);
    assert(part12Address.linearAddress() == 0x2990);
    const auto part15Address = MASSResourceSelectionRecordParser::addressForRuntimePart(15);
    assert(part15Address.page == 0x29 && part15Address.offset == 0xb4);

    std::array<std::uint8_t, 20> page{};
    const std::array<std::uint8_t, 12> record = {
        0x92, 0x31, 0x15, 0x44, 0x55, 0x24, 0xd4, 0x77, 0x88, 0x05, 0x2a, 0x66
    };
    std::copy(record.begin(), record.end(), page.begin() + 4);

    MASSResourceSelectionRecord parsed{};
    assert(MASSResourceSelectionRecordParser::parse(
        page.data(), page.size(), 4, parsed));
    assert(parsed.selectionCode() == 0x12);
    assert(parsed.descriptorAddress() == 0x24d4);
    assert(parsed.p3ControlFlags() == 0x05);
    assert(parsed.lookupIndex0() == 0x15);
    assert(parsed.lookupIndex1() == 0x2a);

    // MOVX @R0 increments only the low byte. A record beginning at 0xFA
    // wraps from 0xFF to 0x00 while remaining on the P2-selected page.
    std::array<std::uint8_t, 256> selectedPage{};
    const std::array<std::uint8_t, 12> wrappedRecord = {
        0x82, 0x31, 0x12, 0x44, 0x55, 0x24, 0xd4, 0x77, 0x88, 0x06, 0x2a, 0x66
    };
    for (std::size_t i = 0; i < wrappedRecord.size(); ++i)
        selectedPage[static_cast<std::uint8_t>(0xfa + i)] = wrappedRecord[i];
    MASSResourceSelectionRecord wrapped{};
    const MASSXDataAddress wrappedAddress{0x29, 0xfa};
    assert(MASSResourceSelectionRecordParser::parseSelectedPage(
        selectedPage.data(), selectedPage.size(), wrappedAddress, wrapped));
    assert(wrapped.xdataAddress.page == 0x29 && wrapped.xdataAddress.offset == 0xfa);
    assert(wrapped.bytes[0] == 0x82 && wrapped.bytes[6] == 0xd4 &&
           wrapped.bytes[9] == 0x06 && wrapped.bytes[11] == 0x66);
    assert(!MASSResourceSelectionRecordParser::parseSelectedPage(
        selectedPage.data(), selectedPage.size() - 1, wrappedAddress, wrapped));

    assert(!MASSResourceSelectionRecordParser::parse(
        page.data(), page.size(), 9, parsed));
    assert(!MASSResourceSelectionRecordParser::parse(
        nullptr, page.size(), 0, parsed));
}




void testMASSFirmwareEndpointSlotServiceProjection() {
    MASSFirmwareXDataPageMemory memory;
    MASSFirmwareEndpointSlotServiceInput input{};
    input.page = 0x29u;
    input.ram2D = 0x29u;
    input.slotBase = 0x90u;
    input.ram2B = 0x42u;
    input.ram30 = 0x05u;
    input.bRegister = 0x33u;
    input.internalBit09 = false;

    // Empty +4/+3 and no E6/bit-09: the routine reads the slot but emits nothing.
    memory.clear(0u);
    memory.write(0x29u, 0x91u, 0x24u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x92u, 0x00u);
    MASSFirmwareEndpointSlotServiceResult result{};
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.status == MASSFirmwareEndpointServiceStatus::returnedWithoutUpdate);
    assert(result.f0 == 0x24u && result.bRegister == 0x33u);
    assert(!result.called1848 && !result.packetReady);

    // +4 nonzero and page-20 compare mismatch calls 0x1848 with
    // A=page20 byte, B=slot+4, R2=slot+1. This sets bit 09; +3=0 then
    // selects the 0x0A9D -> 0x0B3F short packet path.
    memory.clear(0u);
    memory.write(0x29u, 0x91u, 0x20u);
    memory.write(0x29u, 0x94u, 0x40u);
    memory.write(0x29u, 0x97u, 0x55u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x92u, 0x00u);
    memory.write(0x20u, 0x45u, 0x40u);
    input.internalBit0D = true;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    const auto expected1848 = MASS1848Arithmetic::execute(0x40u, 0x40u, 0x20u);
    assert(result.comparedSlotPlusSeven && result.comparisonMismatch);
    assert(result.called1848 && result.internalBit09 == false);
    assert(result.f0 == expected1848.value);
    assert(result.bRegister == expected1848.bRegister);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80PacketReady);
    assert(result.packetReady);
    assert(result.packet.bytes[0] == 0x42u);
    assert(result.packet.bytes[3] == 0x81u);

    // The 0x0AAF route uses slot[+2]&0x0C to select R0, the incoming B
    // through MUL AB, then compares the selected page byte against slot +6.
    memory.clear(0u);
    memory.write(0x29u, 0x91u, 0x24u);
    memory.write(0x29u, 0x92u, 0x0cu);
    memory.write(0x29u, 0x93u, 0x12u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x96u, 0x15u);
    memory.write(0x29u, 0x1cu, 0x16u);
    input.bRegister = 0x35u;
    input.internalBit09 = true;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.r0 == 0x1cu);
    assert(result.wroteSlotPlusSix && memory.read(0x29u, 0x96u) == 0x16u);
    assert(result.called1848);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80PacketReady);

    // +2 bit 6 routes through 0x0AF3. The selected page bytes are transformed
    // through XCHD and two MUL AB stages before the shared 0x0B3F handoff.
    memory.clear(0u);
    memory.write(0x29u, 0x91u, 0x40u);
    memory.write(0x29u, 0x92u, 0x40u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x35u, 0x20u);
    memory.write(0x29u, 0x34u, 0x12u);
    memory.write(0x29u, 0x33u, 0x34u);
    memory.write(0x29u, 0x32u, 0xa0u);
    memory.write(0x29u, 0xfbu, 0x80u);
    input.bRegister = 0x22u;
    input.internalBit09 = false;
    input.directByte03 = 0x05u;
    input.internalBit0D = false;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.usedExtendedSlotPath);
    assert(result.directByte4A == 0x20u);
    assert(result.directByte03 == 0x00u);
    assert(result.r2 == 0x80u && result.r3 == 0xd6u && result.r4 == 0x00u);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80ExtendedSlotPacketReady);
    assert(result.packetReady);
    assert((result.packet.bytes == std::array<std::uint8_t, 4>{{0x42u, 0x80u, 0xd6u, 0x00u}}));

    // Slot status bit 2 selects the 0x0B5C direct page-80 path, never 0x0DB7.
    memory.write(0x29u, 0x90u, 0x04u);
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80DirectReadModifyWrite);
    assert(result.page80DirectPath && !result.packetReady);
    // Here the extended path set bit 09 before reaching 0x0BD1.
    assert(result.postServiceVisited);
    assert(result.postServiceMarkerWritten);
    assert(memory.read(0x29u, 0x44u) == 0x0fu);

    // Slot status byte +0 bit 2 selects 0x0B5C. Exercise the actual
    // page-0x80 read/modify/write sequence and the phase-bit transition.
    memory.clear(0u);
    memory.write(0x29u, 0x90u, 0x04u);
    memory.write(0x29u, 0x91u, 0x11u);
    memory.write(0x29u, 0x92u, 0x00u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x80u, 0x02u, 0x00u);
    memory.write(0x80u, 0x03u, 0x00u);
    input.ram2B = 0x42u;
    input.internalBit09 = true;
    input.internalBit0D = true;
    input.internalBit0C = false;
    input.internalBitE4 = true;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80DirectReadModifyWrite);
    assert(result.page80DirectPath && !result.packetReady);
    assert(result.internalBit0C);
    assert(result.page80WriteCount == 6u);
    assert(result.page80Writes[0].offset == 0x03u &&
           result.page80Writes[0].value == 0xc0u);
    assert(result.page80Writes[1].offset == 0x00u &&
           result.page80Writes[1].value == 0x41u);
    assert(result.page80Writes[2].offset == 0x00u &&
           result.page80Writes[2].value == 0x42u);
    assert(result.page80Writes[3].offset == 0x01u &&
           result.page80Writes[3].value == 0xe0u);
    assert(result.page80Writes[4].offset == 0x02u &&
           result.page80Writes[4].value == 0x11u);
    assert(result.page80Writes[5].offset == 0x03u &&
           result.page80Writes[5].value == 0x91u);
    assert(memory.read(0x80u, 0x00u) == 0x42u);
    assert(memory.read(0x80u, 0x01u) == 0xe0u);
    assert(memory.read(0x80u, 0x02u) == 0x11u);
    assert(memory.read(0x80u, 0x03u) == 0x91u);

    // The 0x0B11 -> 0x0BD4 forced-entry path bypasses only the 0x09 gate.
    // With E7 clear and bit 0A set, it writes the marker, computes RAM[42],
    // executes the 0x03B1 scan and updates the linked list at the 0x07 sentinel.
    memory.clear(0u);
    memory.write(0x29u, 0x90u, 0x00u);
    memory.write(0x29u, 0x91u, 0x40u);
    memory.write(0x29u, 0x92u, 0x40u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x35u, 0x20u); // RAM[0x4A], E7 clear
    memory.write(0x29u, 0x34u, 0x12u); // E7 clear at 0x0B05
    memory.write(0x29u, 0xfbu, 0x00u); // E7 clear at 0x0B0A
    input.internalBit09 = false;
    input.internalBit0A = true;
    input.internalBitE4 = true;
    input.ram2B = 0x4au; // low nibble 10 / 5 -> category 2 (mask 0x80)
    input.ram4A = 0x00u;
    input.ram2D = 0x09u; // P2 page tag stored in low five bits of the IC4 table
    input.ram46 = 6u;    // two records in the 0x29D8 scan table
    input.ram4B = 5u;
    input.ram4C = 2u;
    input.ram4D = 7u;
    memory.write(0x29u, 0xd8u, 0x89u); // page tag 0x09 + category bit 0x80
    memory.write(0x29u, 0xe2u, 0x07u); // link[2] terminates the list
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.usedExtendedSlotPath);
    assert(result.postServiceVisited && result.postServiceMarkerWritten);
    assert(result.releaseCleanupTriggered && result.helper03B1Called);
    assert(result.ram42Quotient == 2u);
    assert(result.helper03B1Found && result.helper03B1ScanIterations == 1u);
    assert(result.helper03B1ScanIndex == 0u);
    assert(memory.read(0x29u, 0xd8u) == 0x09u);
    assert(memory.read(0x09u, 0x45u) == 0x00u);
    assert(memory.read(0x09u, 0x72u) == 0x0fu);
    assert(memory.read(0x29u, 0xc2u) == 0x00u);
    assert(result.helper03B1ListWalkTerminated);
    assert(result.helper03B1ListWalkIterations == 1u);
    assert(result.ram4B == 4u && result.ram4C == 2u && result.ram4D == 2u);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80PostServiceRelease);
    assert(memory.read(0x09u, 0x44u) == 0x0fu);
    assert(result.internalBit0C);
    assert(result.page80WriteCount == 4u);
    assert(result.page80Writes[0].offset == 0x00u &&
           result.page80Writes[0].value == 0x49u);
    assert(result.page80Writes[1].offset == 0x01u &&
           result.page80Writes[1].value == 0x00u);
    assert(result.page80Writes[2].offset == 0x02u &&
           result.page80Writes[2].value == 0x00u);
    assert(result.page80Writes[3].offset == 0x03u &&
           result.page80Writes[3].value == 0x80u);
    assert(memory.read(0x80u, 0x00u) == 0x49u);
    assert(memory.read(0x80u, 0x01u) == 0x00u);
    assert(memory.read(0x80u, 0x02u) == 0x00u);
    assert(memory.read(0x80u, 0x03u) == 0x80u);

    // Empty-list sentinel path: RAM[4C]==7 and RAM[4D]==7 resets both
    // cursors to 0xFF after the slot scan succeeds.
    memory.clear(0u);
    memory.write(0x29u, 0x90u, 0x00u);
    memory.write(0x29u, 0x91u, 0x40u);
    memory.write(0x29u, 0x92u, 0x40u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x35u, 0x20u);
    memory.write(0x29u, 0x34u, 0x12u);
    memory.write(0x29u, 0xfbu, 0x00u);
    memory.write(0x29u, 0xd8u, 0x89u);
    input.ram4C = 7u;
    input.ram4D = 7u;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.helper03B1Found);
    assert(result.ram4C == 0xffu && result.ram4D == 0xffu);
    assert(result.helper03B1ListWalkIterations == 0u);

    // Append/update path: walk 2 -> 3 -> sentinel 7, then splice the
    // new slot's next link into the previous tail.
    memory.clear(0u);
    memory.write(0x29u, 0x90u, 0x00u);
    memory.write(0x29u, 0x91u, 0x40u);
    memory.write(0x29u, 0x92u, 0x40u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x35u, 0x20u);
    memory.write(0x29u, 0x34u, 0x12u);
    memory.write(0x29u, 0xfbu, 0x00u);
    memory.write(0x29u, 0xd8u, 0xffu); // no match at scan index 0
    memory.write(0x29u, 0xd9u, 0x89u); // match at index 1 -> slot index 5
    memory.write(0x29u, 0xe2u, 0x03u);
    memory.write(0x29u, 0xe3u, 0x07u);
    memory.write(0x29u, 0xe5u, 0x09u);
    input.ram4C = 2u;
    input.ram4D = 4u;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.helper03B1Found && result.helper03B1ScanIndex == 1u);
    assert(result.helper03B1ListWalkTerminated);
    assert(result.helper03B1ListWalkIterations == 2u);
    assert(memory.read(0x29u, 0xe3u) == 0x09u);
    assert(result.ram4B == 4u && result.ram4C == 2u && result.ram4D == 4u);

    // When RAM[0x4A].7 is set, 0x0C11 tests bit 1 of P2:0x2E
    // and sets internal bit 07 without writing the 0x44 marker or release tuple.
    memory.clear(0u);
    memory.write(0x29u, 0x91u, 0x40u);
    memory.write(0x29u, 0x92u, 0x40u);
    memory.write(0x29u, 0x93u, 0x00u);
    memory.write(0x29u, 0x94u, 0x00u);
    memory.write(0x29u, 0x35u, 0xa0u);
    memory.write(0x29u, 0x34u, 0x12u);
    memory.write(0x29u, 0xfbu, 0x00u);
    memory.write(0x09u, 0x90u, 0x02u);
    input.internalBit09 = false;
    input.internalBit0A = true;
    input.internalBitE4 = false;
    input.ram4A = 0x00u;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.postServiceVisited);
    assert(result.directByte4A == 0xa0u);
    assert(result.internalBit07);
    assert(!result.postServiceMarkerWritten);
    assert(!result.releaseCleanupTriggered);
    assert(result.status == MASSFirmwareEndpointServiceStatus::page80PostServiceMarker);

    // 0x0C11 only sets bit 0x07 when the addressed record bit is one;
    // a zero read must preserve an already-set software flag.
    memory.write(0x09u, 0x90u, 0x00u);
    input.internalBit07 = true;
    result = MASSFirmwareEndpointSlotServiceProjection::execute(memory, input);
    assert(result.postServiceVisited);
    assert(result.internalBit07);

}

void testMASSFirmwareEndpointSlotProjection() {
    std::array<std::uint8_t, MASSFirmwareROMView::kMinimumImageSize> firmwareBytes{};
    firmwareBytes[0x1208u + 0x24u] = 0x7fu;
    firmwareBytes[0x1208u + 0x5au] = 0x7fu;
    MASSFirmwareROMView firmware;
    assert(firmware.attach(firmwareBytes.data(), firmwareBytes.size()));

    MASSFirmwareXDataPageMemory memory;
    memory.clear(0u);

    // Page 0x20 has a nonmatching mode nibble; its 0x7E-relative link
    // points to page 0x21.
    memory.write(0x20u, 0xfcu, 0x90u);
    memory.write(0x20u, 0x9eu, 0x21u);

    // Page 0x21 matches RAM[0x28]=0x0A and has slot IDs followed by FF.
    memory.write(0x21u, 0xfcu, 0xa5u);
    const std::array<std::uint8_t, 8> slotIds{{
        0x02u, 0x0fu, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u, 0xffu
    }};
    memory.writePageBytes(0x21u, 0x70u, slotIds.data(), slotIds.size());

    // IDs 2, 3 and 7 map to record bases 0x90, 0x98 and 0xB8.
    memory.write(0x21u, 0x90u, 0x12u);
    memory.write(0x21u, 0x95u, 0x81u);
    memory.write(0x21u, 0x98u, 0x92u);
    memory.write(0x21u, 0x9du, 0x44u);
    memory.write(0x21u, 0xa0u, 0x38u);
    memory.write(0x21u, 0xa8u, 0x10u);
    memory.write(0x21u, 0xb0u, 0x18u);
    memory.write(0x21u, 0xb8u, 0x12u);
    memory.write(0x21u, 0xbdu, 0x00u);

    MASSFirmwareEndpointServiceInput input{};
    input.ram28 = 0x0au;
    input.ram50 = 0x20u;
    input.ram51 = 0x21u;
    input.ram29 = 0x24u;
    input.ram2A = 0x5au;
    input.internalBit0D = false;
    input.internalBitE4 = true;

    MASSFirmwareEndpointServiceResult result{};
    assert(MASSFirmwareEndpointSlotProjection::execute(
        memory, firmware, input, result));
    assert(result.valid && result.selectorLookupComplete);
    assert(result.mappedRam29 == 0x7fu && result.mappedRam2A == 0x7fu);
    assert(result.pagesVisited == 2u && result.pageLinksFollowed == 1u);
    assert(result.anyPageModeMatched && result.reachedTerminalPage);
    assert(result.finalPage == 0x21u && result.finalInternalBit0D);
    assert(result.slotIdListTerminated && !result.slotIdListWrappedWithoutTerminator);
    assert(result.slotIdsVisited == 8u && result.reservedSlotIdsSkipped == 1u);
    assert(result.slotRecordsRejected == 3u);
    assert(result.slotRecordsUpdated == 3u && result.storedUpdateCount == 3u);
    assert(!result.updateLogTruncated);

    assert(result.updates[0].slotIdentifier == 0x02u);
    assert(result.updates[0].slotBaseOffset == 0x90u);
    assert(result.updates[0].slotMultiplierByte == 0x81u);
    assert(result.updates[0].computedOffsetPlusOne == 0x01u);
    assert(result.updates[1].slotIdentifier == 0x03u);
    assert(result.updates[1].slotBaseOffset == 0x98u);
    assert(result.updates[1].computedOffsetPlusOne == 0x42u);
    assert(result.updates[2].slotIdentifier == 0x07u);
    assert(result.updates[2].slotBaseOffset == 0xb8u);
    assert(result.updates[2].computedOffsetPlusOne == 0x00u);

    assert(memory.read(0x21u, 0x91u) == 0x01u);
    assert(memory.read(0x21u, 0x99u) == 0x42u);
    assert(memory.read(0x21u, 0xb9u) == 0x00u);
    assert(memory.read(0x21u, 0xa1u) == 0x00u);

    for (unsigned value = 0; value < 256u; ++value) {
        const auto byte = static_cast<std::uint8_t>(value);
        const bool expected =
            (byte & 0x38u) != 0x38u &&
            (byte & 0x38u) == 0x10u &&
            (byte & 0x7au) == 0x12u;
        assert(MASSFirmwareEndpointSlotProjection::slotStatusMatches(byte) == expected);
    }
    assert(MASSFirmwareEndpointSlotProjection::slotBaseFromIdentifier(0x02u) == 0x90u);
    assert(MASSFirmwareEndpointSlotProjection::slotBaseFromIdentifier(0x0au) == 0xd0u);
    assert(MASSFirmwareEndpointSlotProjection::pageLinkOffset(0x20u) == 0x9eu);

    assert(MASSFirmwareEndpointSlotProjection::computeOffsetPlusOne(
        0x00u, 0x7fu, 0x7fu) == 0x00u);
    assert(MASSFirmwareEndpointSlotProjection::computeOffsetPlusOne(
        0x80u, 0x7fu, 0x7fu) == 0x01u);
    assert(MASSFirmwareEndpointSlotProjection::computeOffsetPlusOne(
        0x44u, 0x7fu, 0x7fu) == 0x42u);
    assert(MASSFirmwareEndpointSlotProjection::computeOffsetPlusOne(
        0xffu, 0x00u, 0x7fu) == 0x00u);

    // The table lookups precede the RAM[0x50]==FF early return.
    input.ram50 = 0xffu;
    result = {};
    assert(MASSFirmwareEndpointSlotProjection::execute(
        memory, firmware, input, result));
    assert(result.stoppedByNullPage);
    assert(result.selectorLookupComplete && result.mappedRam29 == 0x7fu);
    assert(result.pagesVisited == 0u && result.slotRecordsUpdated == 0u);

    // A malformed page with no FF marker is bounded to one complete byte pass.
    memory.clear(0u);
    memory.write(0x22u, 0xfcu, 0xa0u);
    input.ram50 = 0x22u;
    input.ram51 = 0x22u;
    result = {};
    assert(MASSFirmwareEndpointSlotProjection::execute(
        memory, firmware, input, result));
    assert(result.slotIdListWrappedWithoutTerminator);
    assert(result.slotIdsVisited == 256u && result.slotRecordsUpdated == 0u);

    // A malformed page-link cycle is also detected rather than looping forever.
    memory.clear(0u);
    memory.write(0x30u, 0xfcu, 0x90u);
    memory.write(0x31u, 0xfcu, 0x90u);
    memory.write(0x30u, 0xaeu, 0x31u);
    memory.write(0x31u, 0xafu, 0x30u);
    input.ram50 = 0x30u;
    input.ram51 = 0x32u;
    result = {};
    assert(MASSFirmwareEndpointSlotProjection::execute(
        memory, firmware, input, result));
    assert(result.pageChainCycleDetected);
    assert(result.pagesVisited == 2u && result.pageLinksFollowed == 2u);
}

void testFirmwareXDataPageMemory() {
    MASSFirmwareXDataPageMemory memory;
    assert(memory.read(0x29u, 0xfeu) == 0u);
    assert(memory.bytesWritten() == 0u);

    const std::array<std::uint8_t, 4> record{{0x38u, 0xa1u, 0xb2u, 0xc3u}};
    memory.writeRecord(0x29u, 0xfeu, record);
    assert(memory.read(0x29u, 0xfeu) == 0x38u);
    assert(memory.read(0x29u, 0xffu) == 0xa1u);
    assert(memory.read(0x29u, 0x00u) == 0xb2u);
    assert(memory.read(0x29u, 0x01u) == 0xc3u);
    assert(memory.read(0x2au, 0x00u) == 0u);
    assert(memory.read(0x2au, 0x01u) == 0u);
    assert(memory.bytesWritten() == 4u);

    memory.write(0x2au, 0x00u, 0x5au);
    assert(memory.read(0x29u, 0x00u) == 0xb2u);
    assert(memory.read(0x2au, 0x00u) == 0x5au);
    assert(memory.bytesWritten() == 5u);

    memory.clear(0xffu);
    assert(memory.read(0x29u, 0xfeu) == 0xffu);
    assert(memory.read(0x2au, 0x00u) == 0xffu);
    assert(memory.bytesWritten() == 0u);
}

void testFirmwareResourceCommandPlanner() {
    MASSFirmwareCommandBoundaryState state{};
    state.ram2B = 0x40u;
    state.ram2D = 0x35u;
    state.ram2E = 0x90u;
    state.flag0A = false;
    state.flag0C = true;
    state.recordTail = {{0xd7u, 0xe8u, 0xf9u}};
    state.r2 = 0x81u; state.r3 = 0x92u; state.r4 = 0x03u;
    state.r5 = 0xa4u; state.r6 = 0xb5u; state.r7 = 0xc6u;
    state.direct02 = 0x72u; state.direct07 = 0x91u;

    MASSResourceCommand command{};
    command.kind = MASSResourceCommandKind::multiParameter;
    command.opcode = 0x15u;
    command.length = 7u;
    command.bytes = {{0x15u, 0x01u, 0x12u, 0x23u, 0x34u, 0x45u, 0x56u}};

    auto plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::ready && plan.packetCount == 2u);
    assert((plan.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x40u, 0xa4u, 0xb5u, 0x86u}}));
    assert((plan.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x3fu, 0x81u, 0x92u, 0x03u}}));
    assert(plan.packets[0].setsInternalBit0C);
    assert(!plan.packets[1].setsInternalBit0C);
    assert(!plan.finalInternalBit0C);

    state.flag0A = true;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.ready() && plan.packetCount == 3u);
    assert((plan.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x3eu, 0xd7u, 0xe8u, 0x81u}}));
    assert((plan.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x40u, 0xa4u, 0xb5u, 0x86u}}));
    assert(plan.packets[0].setsInternalBit0C);
    assert(plan.packets[1].setsInternalBit0C);
    assert((plan.packets[2].bytes ==
            std::array<std::uint8_t, 4>{{0x3fu, 0x81u, 0x92u, 0x03u}}));
    assert(!plan.packets[2].setsInternalBit0C);
    assert(!plan.finalInternalBit0C);

    command.bytes[1] = 0u;
    command.kind = MASSResourceCommandKind::emptyMultiParameter;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::fillerSlotOnly);
    assert(plan.packetCount == 0u);
    assert(plan.finalInternalBit0C);

    command = {};
    command.kind = MASSResourceCommandKind::conditionalRecord;
    command.opcode = 0x00u;
    command.length = 7u;
    command.branchesToExtendedCommand = true;
    command.bytes = {{0x00u, 0x11u, 0x22u, 0x08u, 0xa1u, 0xb2u, 0xfdu}};
    state.flag0A = false;
    state.flag08 = false;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.ready() && plan.packetCount == 1u);
    assert(plan.advancesRecordWalker);
    assert(plan.nextRam2B == 0x41u && plan.nextRam2E == 0x98u);
    assert((plan.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x40u, 0xa1u, 0xb2u, 0x05u}}));
    state.flag08 = true;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::extendedBranchSuppressed);
    assert(plan.advancesRecordWalker);
    assert(plan.nextRam2B == 0x41u && plan.nextRam2E == 0x98u);

    command = {};
    command.kind = MASSResourceCommandKind::fourByteCommand;
    command.opcode = 0x1bu;
    command.length = 4u;
    command.bytes = {{0x1bu, 0xabu, 0xcdu, 0xfdu}};
    state.flag08 = false;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.ready() && plan.packetCount == 1u);
    assert((plan.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x40u, 0xabu, 0xcdu, 0x05u}}));
    assert(!plan.packets[0].setsInternalBit0C && !plan.finalInternalBit0C);

    command = {};
    command.kind = MASSResourceCommandKind::threePayloadCommand;
    command.opcode = 0x22u;
    command.length = 4u;
    command.bytes = {{0x22u, 0x11u, 0x22u, 0xfdu}};
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.ready() && plan.packetCount == 1u);
    assert((plan.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x4fu, 0x91u, 0x72u, 0x05u}}));
    assert(!plan.packets[0].setsInternalBit0C && !plan.finalInternalBit0C);

    command = {};
    command.kind = MASSResourceCommandKind::pitchParameter;
    command.opcode = 0x08u;
    command.length = 7u;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::requiresPitchHandlerState);

    // Ordinary 0x1C2B short route: consume four bytes, advance the descriptor
    // cursor and complete this output-record stride without a hardware packet.
    command = {};
    command.kind = MASSResourceCommandKind::conditionalRecord;
    command.opcode = 0x00u;
    command.length = 4u;
    command.bytes = {{0x00u, 0x11u, 0x22u, 0x00u}};
    state.flag0A = false;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::streamAdvanceOnly);
    assert(plan.packetCount == 0u && !plan.writesRecord);
    assert(plan.advancesRecordWalker);
    assert(plan.nextRam2B == 0x41u && plan.nextRam2E == 0x98u);

    // Flag 0x0A routes 0x1C2B to 0x1BEF: [0x38,R2,R3,R4] is written
    // into the selected page at RAM[0x2E]. Byte +3 bit 3 is ignored here.
    command.bytes[3] = 0xf8u;
    state.flag0A = true;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::recordWriteReady);
    assert(plan.packetCount == 0u && plan.writesRecord);
    assert(plan.recordPage == 0x35u && plan.recordOffset == 0x90u);
    assert(plan.advancesRecordWalker);
    assert(plan.nextRam2B == 0x41u && plan.nextRam2E == 0x98u);
    assert((plan.recordBytes ==
            std::array<std::uint8_t, 4>{{0x38u, 0x11u, 0x22u, 0xf8u}}));
    state.flag0A = false;

    command = {};
    command.kind = MASSResourceCommandKind::marker;
    command.opcode = 0x38u;
    command.length = 1u;
    command.bytes[0] = 0x38u;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::fillerSlotOnly);

    command.kind = MASSResourceCommandKind::singleByteAdvance;
    command.opcode = 0x28u;
    command.bytes[0] = 0x28u;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::streamAdvanceOnly);

    command.length = 2u;
    plan = MASSFirmwareResourceCommandPlanner::plan(command, state);
    assert(plan.status == MASSFirmwarePacketPlanStatus::invalidCommand);
}

void testCommandRegisterFieldDecoders() {
    MASSResourceCommand command{};
    command.opcode = 0x0d;
    command.kind = MASSResourceCommandKind::pitchParameter;
    command.length = 7;
    command.bytes = {{0x0d, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76}};

    MASSPitchParameterRegisterFields pitch{};
    assert(MASSResourceCommandFieldDecoder::decodePitchParameter(command, pitch));
    assert(pitch.opcode == 0x0d && pitch.r2 == 0x21 && pitch.r3 == 0x32);
    assert(pitch.r4 == 0x43 && pitch.r7 == 0x54 &&
           pitch.r6 == 0x65 && pitch.r5 == 0x76);

    // Live IC51 group-08 pitch record captured by the 1C61 trace:
    // opcode, R2, R3, R4, R7, R6, R5. These remain raw firmware fields;
    // no musical unit is assigned here.
    command.opcode = 0x08u;
    command.kind = MASSResourceCommandKind::pitchParameter;
    command.length = 7u;
    command.bytes = {{0x08u, 0x20u, 0x18u, 0xa0u, 0xf6u, 0x00u, 0x00u}};
    assert(MASSResourceCommandFieldDecoder::decodePitchParameter(command, pitch));
    assert(pitch.opcode == 0x08u && pitch.r2 == 0x20u &&
           pitch.r3 == 0x18u && pitch.r4 == 0xa0u);
    assert(pitch.r7 == 0xf6u && pitch.r6 == 0x00u && pitch.r5 == 0x00u);

    command.opcode = 0x12;
    command.kind = MASSResourceCommandKind::multiParameter;
    command.bytes = {{0x12, 0x23, 0x34, 0x45, 0x56, 0x67, 0x78}};
    MASSMultiParameterRegisterFields multi{};
    assert(MASSResourceCommandFieldDecoder::decodeMultiParameter(command, multi));
    assert(multi.opcode == 0x12 && multi.r3 == 0x23 && multi.r5 == 0x34);
    assert(multi.r6 == 0x45 && multi.f0 == 0x56 &&
           multi.r4 == 0x67 && multi.r7 == 0x78);
    assert(!multi.takesFillerPath());

    command.bytes[1] = 0;
    command.kind = MASSResourceCommandKind::emptyMultiParameter;
    assert(MASSResourceCommandFieldDecoder::decodeMultiParameter(command, multi));
    assert(multi.takesFillerPath());

    command.opcode = 0x22;
    assert(!MASSResourceCommandFieldDecoder::decodeMultiParameter(command, multi));
}

void testMultiParameterPacketSequenceBuilder() {
    MASSResourceCommand command{};
    command.opcode = 0x15;
    command.kind = MASSResourceCommandKind::multiParameter;
    command.length = 7;
    command.bytes = {{0x15, 0x01, 0x12, 0x23, 0x34, 0x45, 0x56}};

    MASSResolvedMultiParameterRegisters registers{};
    registers.ram2B = 0x40;
    registers.r2 = 0x81;
    registers.r3 = 0x92;
    registers.r4 = 0x03;
    registers.r5 = 0xa4;
    registers.r6 = 0xb5;
    registers.r7 = 0xc6;

    MASSHardwareCommandPacketSequence sequence{};
    const std::array<std::uint8_t, 3> buffered{{0xd7, 0xe8, 0xf9}};
    assert(MASSResourceHardwareCommandBuilder::buildMultiParameterPackets(
        command, registers, false, buffered, sequence));
    assert(sequence.count == 2);
    assert((sequence.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x40, 0xa4, 0xb5, 0xc6}}));
    assert((sequence.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x3f, 0x81, 0x92, 0x03}}));

    assert(MASSResourceHardwareCommandBuilder::buildMultiParameterPackets(
        command, registers, true, buffered, sequence));
    assert(sequence.count == 3);
    assert((sequence.packets[0].bytes ==
            std::array<std::uint8_t, 4>{{0x3e, 0xd7, 0xe8, 0xf9}}));
    assert((sequence.packets[1].bytes ==
            std::array<std::uint8_t, 4>{{0x40, 0xa4, 0xb5, 0xc6}}));
    assert((sequence.packets[2].bytes ==
            std::array<std::uint8_t, 4>{{0x3f, 0x81, 0x92, 0x03}}));

    command.bytes[1] = 0;
    assert(!MASSResourceHardwareCommandBuilder::buildMultiParameterPackets(
        command, registers, false, buffered, sequence));
}

void testConditionalExtendedPacketBuilder() {
    MASSResourceCommand command{};
    command.opcode = 0x00;
    command.kind = MASSResourceCommandKind::conditionalRecord;
    command.length = 7;
    command.branchesToExtendedCommand = true;
    command.bytes = {{0x00, 0x11, 0x22, 0x08, 0xa1, 0xb2, 0xfd}};

    MASSHardwareCommandPacket packet{};
    assert(MASSResourceHardwareCommandBuilder::buildConditionalExtendedPacket(
        command, 0x30, false, packet));
    assert((packet.bytes == std::array<std::uint8_t, 4>{{0x30, 0xa1, 0xb2, 0x05}}));
    assert(!MASSResourceHardwareCommandBuilder::buildConditionalExtendedPacket(
        command, 0x30, true, packet));
    command.branchesToExtendedCommand = false;
    assert(!MASSResourceHardwareCommandBuilder::buildConditionalExtendedPacket(
        command, 0x30, false, packet));
}

void testFourByteParameterPacketBuilder() {
    MASSResourceCommand command{};
    command.opcode = 0x1b;
    command.kind = MASSResourceCommandKind::fourByteCommand;
    command.length = 4;
    command.bytes = {{0x1b, 0xa1, 0xb2, 0xfd}};

    MASSHardwareCommandPacket packet{};
    assert(MASSResourceHardwareCommandBuilder::buildFourByteParameterPacket(
        command, 0x30, false, packet));
    assert((packet.bytes == std::array<std::uint8_t, 4>{{0x30, 0xa1, 0xb2, 0x05}}));
    assert(!MASSResourceHardwareCommandBuilder::buildFourByteParameterPacket(
        command, 0x30, true, packet));

    command.opcode = 0x22;
    assert(!MASSResourceHardwareCommandBuilder::buildFourByteParameterPacket(
        command, 0x30, false, packet));
}

void testTerminalHardwarePacketBuilder() {
    MASSResourceCommand command{};
    command.opcode = 0x22; // (opcode & 0x38) == 0x20 terminal group
    command.kind = MASSResourceCommandKind::threePayloadCommand;
    command.length = 4;
    command.bytes = {{0x22, 0x11, 0x22, 0xfd}};

    MASSHardwareCommandPacket packet{};
    assert(MASSResourceHardwareCommandBuilder::buildTerminalPacket(
        command, 0x20, 0x91, 0x72, packet));
    assert((packet.bytes == std::array<std::uint8_t, 4>{{0x2f, 0x91, 0x72, 0x05}}));

    command.opcode = 0x18;
    assert(!MASSResourceHardwareCommandBuilder::buildTerminalPacket(
        command, 0x20, 0x91, 0x72, packet));
    command.opcode = 0x22;
    command.length = 3;
    assert(!MASSResourceHardwareCommandBuilder::buildTerminalPacket(
        command, 0x20, 0x91, 0x72, packet));
}

void testDescriptorParser() {
    std::vector<std::uint8_t> bank(0x10000, 0xff);
    constexpr std::uint16_t base = 0x0200;
    for (std::size_t i = 0; i < 8; ++i)
        bank[base + i] = static_cast<std::uint8_t>(0xa0 + i);

    std::size_t p = base + 8;
    bank[p++] = 0x00; // Table A group 0
    bank[p++] = 0x01; bank[p++] = 0xaa; bank[p++] = 0xbb;
    bank[p++] = 0x7f; bank[p++] = 0xcc; bank[p++] = 0xdd; // group terminator
    bank[p++] = 0x05; // Table A terminator
    bank[p++] = 0x00; bank[p++] = 0x11; bank[p++] = 0x22;
    bank[p++] = 0x05; bank[p++] = 0x33; bank[p++] = 0x44;
    bank[p++] = 0x06; // Table B terminator
    bank[p++] = 0x00; bank[p++] = 0x12; // little-endian stream pointer 0x1200

    MASSResourceDescriptor descriptor{};
    assert(MASSResourceDescriptorParser::parse(
        bank.data(), bank.size(), base, descriptor));
    assert(descriptor.descriptorAddress == base);
    assert(descriptor.fixedHeader[0] == 0xa0 && descriptor.fixedHeader[7] == 0xa7);
    assert(descriptor.tableA.size() == 1);
    assert(descriptor.tableA[0].groupId == 0);
    assert(descriptor.tableA[0].entries.size() == 2);
    assert(descriptor.tableA[0].entries[0].selector == 0x01);
    assert(descriptor.tableA[0].entries[0].data0 == 0xaa);
    assert(descriptor.tableA[0].entries[1].selector == 0x7f);
    assert(descriptor.tableATerminator == 0x05);
    assert(descriptor.tableB.size() == 2);
    assert(descriptor.tableB[0].key == 0x00);
    assert(descriptor.tableB[1].key == 0x05);
    assert(descriptor.tableBTerminator == 0x06);
    assert(descriptor.commandStreamPointer == 0x1200);
}

void testCommandStreamDecoder() {
    std::vector<std::uint8_t> bank(0x10000, 0xff);
    bank[0x1200] = 0x18;
    bank[0x1201] = 0xaa;
    bank[0x1202] = 0xbb;
    bank[0x1203] = 0xcc;
    bank[0x1204] = 0x08;
    bank[0x1205] = 0x01;
    bank[0x1206] = 0x02;
    bank[0x1207] = 0x03;
    bank[0x1208] = 0x04;
    bank[0x1209] = 0x05;
    bank[0x120a] = 0x06;
    bank[0x120b] = 0xff;

    MASSDecodedResourceStream decoded{};
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1200, decoded));
    assert(decoded.terminated && !decoded.truncated);
    assert(decoded.slotsConsumed == 2 && decoded.commands.size() == 2);
    assert(decoded.commands[0].kind == MASSResourceCommandKind::fourByteCommand);
    assert(decoded.commands[0].length == 4 && decoded.commands[0].bytes[3] == 0xcc);
    assert(decoded.commands[1].kind == MASSResourceCommandKind::pitchParameter);
    assert(decoded.commands[1].length == 7 && decoded.commands[1].bytes[6] == 0x06);
    assert(decoded.bytesConsumed == 11);

    bank[0x1300] = 0x10;
    bank[0x1301] = 0x00;
    bank[0x1302] = 0x11;
    bank[0x1303] = 0x22;
    bank[0x1304] = 0x33;
    bank[0x1305] = 0x44;
    bank[0x1306] = 0x55;
    bank[0x1307] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1300, decoded));
    assert(decoded.terminated && decoded.slotsConsumed == 1);
    assert(decoded.commands[0].kind == MASSResourceCommandKind::emptyMultiParameter);
    assert(decoded.commands[0].length == 7 && decoded.commands[0].bytes[6] == 0x55);

    // Group 0x00 has two paths: byte +3 bit 3 chooses a seven-byte
    // hardware-routed path unless firmware flag 0x0A is set.
    bank[0x1400] = 0x00;
    bank[0x1401] = 0x11;
    bank[0x1402] = 0x22;
    bank[0x1403] = 0x08;
    bank[0x1404] = 0x31;
    bank[0x1405] = 0x42;
    bank[0x1406] = 0x53;
    bank[0x1407] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1400, decoded));
    assert(decoded.terminated && decoded.slotsConsumed == 1);
    assert(decoded.commands[0].kind == MASSResourceCommandKind::conditionalRecord);
    assert(decoded.commands[0].length == 7 && decoded.commands[0].branchesToExtendedCommand);

    bank[0x1450] = 0x00;
    bank[0x1451] = 0x11;
    bank[0x1452] = 0x22;
    bank[0x1453] = 0x08;
    bank[0x1454] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1450, decoded, true));
    assert(decoded.terminated && decoded.slotsConsumed == 1);
    assert(decoded.commands[0].length == 4 && !decoded.commands[0].branchesToExtendedCommand);

    // Without flag 0x0A, a clear bit 3 in byte +3 takes the short four-byte
    // branch and does not enter handler 0x224C.
    bank[0x1480] = 0x00;
    bank[0x1481] = 0x11;
    bank[0x1482] = 0x22;
    bank[0x1483] = 0x00;
    bank[0x1484] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1480, decoded));
    assert(decoded.terminated && decoded.commands[0].length == 4);
    assert(!decoded.commands[0].branchesToExtendedCommand);

    bank[0x1500] = 0x3b; // 0x38 filler/slot marker, not the end-of-stream byte
    bank[0x1501] = 0x28; // group 0x28 advances by one byte
    bank[0x1502] = 0x30; // group 0x30 advances by one byte
    bank[0x1503] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1500, decoded));
    assert(decoded.terminated && decoded.slotsConsumed == 3);
    assert(decoded.commands[0].kind == MASSResourceCommandKind::marker);
    assert(decoded.commands[1].kind == MASSResourceCommandKind::singleByteAdvance);
    assert(decoded.commands[2].kind == MASSResourceCommandKind::singleByteAdvance);

    for (std::size_t i = 0; i < MASSCommandStreamDecoder::kMaximumSlots; ++i)
        bank[0x1600 + i] = 0x28;
    bank[0x1610] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1600, decoded));
    assert(!decoded.terminated && decoded.slotLimitReached);
    assert(decoded.slotsConsumed == MASSCommandStreamDecoder::kMaximumSlots);

    // Group 0x20 is an interpreter-exit command: data after its four bytes
    // must not be consumed even if it resembles another valid command.
    bank[0x1700] = 0x20;
    bank[0x1701] = 0x11;
    bank[0x1702] = 0x22;
    bank[0x1703] = 0x03;
    bank[0x1704] = 0x28;
    bank[0x1705] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1700, decoded));
    assert(!decoded.terminated && decoded.endedByControlCommand);
    assert(decoded.fillsRemainingSlots);
    assert(decoded.slotsConsumed == 1 && decoded.commands.size() == 1);
    assert(decoded.outputSlotsWritten == 16 && decoded.fillerSlotsWritten == 15);
    assert(decoded.bytesConsumed == 4 && decoded.endOffset == 0x1704);

    bank[0x1710] = 0x20;
    bank[0x1711] = 0x11;
    bank[0x1712] = 0x22;
    bank[0x1713] = 0x03;
    bank[0x1714] = 0xff;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0x1710, decoded, true));
    assert(!decoded.terminated && decoded.endedByControlCommand);
    assert(!decoded.fillsRemainingSlots && decoded.bytesConsumed == 4);
    assert(decoded.outputSlotsWritten == 1 && decoded.fillerSlotsWritten == 0);

    bank[0xfffc] = 0x08;
    bank[0xfffd] = 0x01;
    assert(MASSCommandStreamDecoder::decode(
        bank.data(), bank.size(), 0xfffc, decoded));
    assert(decoded.truncated && !decoded.terminated);
    assert(decoded.commands.empty());
}

void testActualBulkBlockLoader(const char* path) {
    std::ifstream file(path, std::ios::binary);
    assert(file.good());
    std::vector<std::uint8_t> image(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(image.size() == MASSResourceROM::kImageSize);

    // IC4 0xAF1A indexes the four-byte transfer record at DPTR = 2*R7.
    // Startup calls it with R7=0x48. The two IC51 banks contain distinct
    // source/length records for that same firmware index.
    MASSIC51BulkBlockHeader bank0{};
    MASSIC51BulkBlockHeader bank1{};
    assert(MASSIC51BulkBlockHeader::parse(
        image.data(), MASSResourceROM::kBankSize,
        MASSIC51BulkBlockHeader::kObservedStartupTransferIndex, bank0));
    assert(MASSIC51BulkBlockHeader::parse(
        image.data() + MASSResourceROM::kBankSize,
        MASSResourceROM::kBankSize,
        MASSIC51BulkBlockHeader::kObservedStartupTransferIndex, bank1));

    assert(bank0.sourceAddress == 0x3c64);
    assert(bank0.countHigh == 0x35 && bank0.countLow == 0x4f);
    assert(bank0.firmwareByteCount() == 0x354f);
    assert(bank1.sourceAddress == 0x295c);
    assert(bank1.countHigh == 0x25 && bank1.countLow == 0x74);
    assert(bank1.firmwareByteCount() == 0x2574);

    std::vector<std::uint8_t> payload0(bank0.firmwareByteCount());
    std::vector<std::uint8_t> payload1(bank1.firmwareByteCount());
    assert(MASSIC51BulkBlockHeader::copyPayload(
        image.data(), MASSResourceROM::kBankSize, bank0,
        payload0.data(), payload0.size()));
    assert(MASSIC51BulkBlockHeader::copyPayload(
        image.data() + MASSResourceROM::kBankSize, MASSResourceROM::kBankSize,
        bank1, payload1.data(), payload1.size()));
    assert(payload0.size() == 13647u && payload1.size() == 9588u);
    assert(payload0.front() == 0x00 && payload1.front() == 0x18);

    // Exercise the page-boundary behavior with a synthetic map. The real
    // IC4 table is checked byte-for-byte in test_technox_8032_machine.cpp,
    // which also executes the firmware's actual 13,647-byte transfer.
    std::array<std::uint8_t, 256> addressMap{};
    for (std::size_t i = 0; i < addressMap.size(); ++i)
        addressMap[i] = static_cast<std::uint8_t>(i);
    std::swap(addressMap[0], addressMap[0x7f]);
    std::swap(addressMap[1], addressMap[0x42]);
    MASSIC51BulkBlockHeader syntheticHeader{};
    syntheticHeader.sourceAddress = 0x0200;
    syntheticHeader.countHigh = 0x01;
    syntheticHeader.countLow = 0x01; // 257 bytes: crosses one R0 page boundary.
    std::vector<std::uint8_t> syntheticBank(MASSResourceROM::kBankSize);
    for (std::size_t i = 0; i < syntheticBank.size(); ++i)
        syntheticBank[i] = static_cast<std::uint8_t>((i * 13u) & 0xffu);
    std::array<std::uint8_t, 512> xdata{};
    xdata.fill(0xee);
    std::uint16_t lastPhysicalAddress = 0;
    assert(MASSIC51BulkBlockHeader::copyPayloadToPagedXdata(
        syntheticBank.data(), syntheticBank.size(), syntheticHeader,
        addressMap.data(), xdata.data(), xdata.size(), 0xc000,
        &lastPhysicalAddress));
    assert(xdata[0x7f] == syntheticBank[0x0200]);
    assert(xdata[0x42] == syntheticBank[0x0201]);
    assert(xdata[0x100 + 0x7f] == syntheticBank[0x0300]);
    assert(lastPhysicalAddress == 0xc17f);
    assert(!MASSIC51BulkBlockHeader::copyPayloadToPagedXdata(
        syntheticBank.data(), syntheticBank.size(), syntheticHeader,
        addressMap.data(), xdata.data(), 256));
}

void testBankProgramResolver(const char* path) {
    std::ifstream file(path, std::ios::binary);
    assert(file.good());
    std::vector<std::uint8_t> image(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(image.size() == MASSResourceROM::kImageSize);

    // The live IC4 0x1C61 fixture reads this exact seven-byte group-08
    // record from IC51 bank 1, offset 0x160C. Assert that the raw image
    // contains exactly one such byte sequence before testing stream decoding.
    constexpr std::array<std::uint8_t, 7> note72Group08Bytes{{
        0x08u, 0x20u, 0x18u, 0xa0u, 0xf6u, 0x00u, 0x00u
    }};
    std::size_t rawNote72Matches = 0;
    std::size_t rawNote72Address = image.size();
    for (std::size_t offset = 0;
         offset + note72Group08Bytes.size() <= image.size(); ++offset) {
        if (std::equal(note72Group08Bytes.begin(), note72Group08Bytes.end(),
                       image.begin() + static_cast<std::ptrdiff_t>(offset))) {
            ++rawNote72Matches;
            rawNote72Address = offset;
        }
    }
    assert(rawNote72Matches == 1u);
    assert(rawNote72Address ==
           MASSResourceROM::kBankSize + static_cast<std::size_t>(0x160cu));
    std::printf(
        "IC51 UNIQUE NOTE72 GROUP08 RECORD: matches=%zu absolute=%05zX bank=1 offset=160C\\n",
        rawNote72Matches, rawNote72Address);

    MASSResourceROM rom;
    assert(rom.load(image.data(), image.size()));

    // Build the startup sound-memory image using an identity byte map. The
    // TechnoX-specific 0xADDD permutation is verified against real firmware
    // separately in test_technox_8032_machine.cpp.
    constexpr std::size_t imageFirmwareCodeSize =
        MASSIC51ExternalSoundMemoryImage::kFirmwareMapAddress +
        MASSIC51ExternalSoundMemoryImage::kFirmwareMapSize;
    std::array<std::uint8_t, imageFirmwareCodeSize> imageFirmwareCode{};
    for (std::size_t i = 0; i < MASSIC51ExternalSoundMemoryImage::kFirmwareMapSize; ++i)
        imageFirmwareCode[MASSIC51ExternalSoundMemoryImage::kFirmwareMapAddress + i] =
            static_cast<std::uint8_t>(i);

    MASSIC51ExternalSoundMemoryImage externalImage;
    assert(!externalImage.isLoaded());
    assert(!externalImage.load(rom, nullptr, imageFirmwareCode.size()));
    assert(externalImage.load(
        rom, imageFirmwareCode.data(), imageFirmwareCode.size()));
    assert(externalImage.isLoaded());
    assert(externalImage.baseAddress() == 0xc000u);
    assert(externalImage.endAddress() == 0xffffu);
    assert(externalImage.size() == 0x4000u);
    assert(externalImage.sourceBank() == MASSResourceBank::bank0);
    assert(externalImage.sourceHeader().sourceAddress == 0x3c64u);
    assert(externalImage.sourceHeader().firmwareByteCount() == 13647u);
    assert(externalImage.loadedByteCount() == 13647u);
    assert(externalImage.lastPhysicalAddress() == 0xf54eu);
    assert(externalImage.byteAt(0xbfffu) == 0xffu);
    for (std::size_t i = 0; i < externalImage.loadedByteCount(); ++i) {
        const auto expected = rom.dataForBank(MASSResourceBank::bank0)[
            static_cast<std::uint16_t>(0x3c64u + i)];
        const auto physicalOffset = (i & ~std::size_t{0xffu}) + (i & 0xffu);
        assert(externalImage.data()[physicalOffset] == expected);
    }
    assert(externalImage.data()[0x3600u - 1u] == 0u);

    std::set<std::pair<int, int>> resolvedPairs;
    std::set<std::pair<int, std::uint16_t>> resolvedDescriptors;
    for (int bankNumber = 0; bankNumber < 4; ++bankNumber) {
        for (int soundNumber = 0; soundNumber < 128; ++soundNumber) {
            MASSResolvedProgramResource resolved{};
            assert(MASSResourceProgramResolver::resolve(
                rom, bankNumber, soundNumber, resolved));
            assert(resolved.bankNumber == bankNumber);
            assert(resolved.soundNumber == soundNumber);
            const int expectedBank = bankNumber < 2 ? 0 : 1;
            const int expectedIndex = soundNumber + ((bankNumber & 1) ? 0x80 : 0);
            assert(static_cast<int>(resolved.selection.bank) == expectedBank);
            assert(resolved.selection.pointerIndex == expectedIndex);
            assert(resolvedDescriptors.insert({expectedBank, resolved.descriptorAddress}).second);
            assert(!resolved.stream.truncated);
            assert(resolved.stream.terminated || resolved.stream.endedByControlCommand ||
                   resolved.stream.slotLimitReached);
            assert(resolvedPairs.insert({bankNumber, soundNumber}).second);
        }
    }
    assert(resolvedPairs.size() == 512);
    assert(resolvedDescriptors.size() == 512);

    MASSResourceProgramCatalog catalog;
    assert(!catalog.isLoaded());
    assert(catalog.find(2, 10) == nullptr);
    assert(catalog.loadBothFirmwareFlagVariants(rom));
    assert(catalog.isLoaded());
    assert(catalog.isVariantLoaded(false));
    assert(catalog.isVariantLoaded(true));
    assert(catalog.find(-1, 0) == nullptr);
    assert(catalog.find(4, 0) == nullptr);
    assert(catalog.find(0, 128) == nullptr);
    assert(catalog.find(0, 0, true) != nullptr);
    assert(catalog.find(0, 0, true)->firmwareFlag0ASet);
    for (int bank = 0; bank < 4; ++bank) {
        for (int sound = 0; sound < 128; ++sound) {
            const auto* cached = catalog.find(bank, sound);
            const auto* alternate = catalog.find(bank, sound, true);
            assert(cached != nullptr && alternate != nullptr);
            assert(cached->bankNumber == bank);
            assert(cached->soundNumber == sound);
            assert(!cached->firmwareFlag0ASet);
            assert(alternate->firmwareFlag0ASet);
            assert(cached->descriptorAddress == alternate->descriptorAddress);
            assert(cached->descriptor.commandStreamPointer ==
                   alternate->descriptor.commandStreamPointer);
            assert(!cached->stream.truncated);
            assert(!alternate->stream.truncated);
            assert(cached->stream.outputSlotsWritten <= MASSCommandStreamDecoder::kMaximumSlots);
            assert(alternate->stream.outputSlotsWritten <= MASSCommandStreamDecoder::kMaximumSlots);
        }
    }
    const auto* performanceOnePart13 = catalog.find(2, 10);
    assert(performanceOnePart13 != nullptr);
    assert(performanceOnePart13->bankNumber == 2);
    assert(performanceOnePart13->soundNumber == 10);
    assert(performanceOnePart13->descriptorAddress != 0);
    assert(performanceOnePart13->stream.commands.size() > 0);
    const auto* performanceOnePart13FlagSet = catalog.find(2, 10, true);
    assert(performanceOnePart13FlagSet != nullptr);
    assert(performanceOnePart13FlagSet->firmwareFlag0ASet);
    assert(performanceOnePart13FlagSet->descriptorAddress ==
           performanceOnePart13->descriptorAddress);
    assert(performanceOnePart13FlagSet->stream.commands.size() > 0);

    // The same immutable, predecoded catalog is handed to the voice backend.
    // A note captures its Part's bank/program pair, and the backend can resolve
    // the exact firmware command stream without parsing ROM data on the audio thread.
    ResourceCatalogProbeBackend probeBackend;
    MASSAudioEngine resourceAwareEngine(&probeBackend);
    resourceAwareEngine.setProgramCatalog(&catalog);
    resourceAwareEngine.setExternalSoundMemoryImage(&externalImage);
    assert(resourceAwareEngine.programCatalog() == &catalog);
    assert(resourceAwareEngine.externalSoundMemoryImage() == &externalImage);
    assert(probeBackend.receivedExternalMemoryImage == &externalImage);
    assert(resourceAwareEngine.setPartParameter(12, PartParameter::bankNumber, 2));
    assert(resourceAwareEngine.setPartParameter(12, PartParameter::soundNumber, 10));
    resourceAwareEngine.noteOn(12, 1, 60, 100);
    assert(probeBackend.resolvedOnNote);
    assert(probeBackend.descriptorAddress == performanceOnePart13->descriptorAddress);
    assert(probeBackend.commandCount == performanceOnePart13->stream.commands.size());

    // Replacing the backend while stopped must preserve the same catalog handoff.
    ResourceCatalogProbeBackend replacementBackend;
    resourceAwareEngine.setBackend(&replacementBackend);
    assert(replacementBackend.receivedExternalMemoryImage == &externalImage);
    resourceAwareEngine.noteOn(12, 1, 61, 100);
    assert(replacementBackend.resolvedOnNote);
    assert(replacementBackend.descriptorAddress == performanceOnePart13->descriptorAddress);

    // A later Part program change must resolve a different catalog entry.
    const auto* performanceOnePart14 = catalog.find(1, 93);
    assert(performanceOnePart14 != nullptr);
    assert(resourceAwareEngine.setPartParameter(12, PartParameter::bankNumber, 1));
    assert(resourceAwareEngine.setPartParameter(12, PartParameter::soundNumber, 93));
    resourceAwareEngine.noteOn(12, 1, 62, 100);
    assert(replacementBackend.resolvedOnNote);
    assert(replacementBackend.descriptorAddress == performanceOnePart14->descriptorAddress);
    assert(replacementBackend.commandCount == performanceOnePart14->stream.commands.size());

    // Performance 1 in TECHNOX.MID uses Part 13 = bank 2 / sound 10 and
    // Part 14 = bank 1 / sound 93. Keep their real IC51 descriptors and
    // command streams visible as the first concrete firmware playback cases.
    for (const auto request : {std::pair<int, int>{2, 10}, {1, 93}}) {
        MASSResolvedProgramResource resolved{};
        assert(MASSResourceProgramResolver::resolve(
            rom, request.first, request.second, resolved));
        std::array<std::size_t, 8> kindCounts{};
        for (const auto& command : resolved.stream.commands)
            ++kindCounts[static_cast<std::size_t>(command.kind)];
        std::printf("Performance 1 resource bank=%d sound=%d pointerBank=%u "
                    "pointerIndex=%02X P3=%02X descriptor=%04X stream=%04X "
                    "bytes=%zu commands=%zu slots=%u output=%u filler=%u "
                    "kindCounts=%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu\n",
                    request.first, request.second,
                    static_cast<unsigned>(resolved.selection.bank),
                    static_cast<unsigned>(resolved.selection.pointerIndex),
                    static_cast<unsigned>(resolved.selection.p3BankMask),
                    static_cast<unsigned>(resolved.descriptorAddress),
                    static_cast<unsigned>(resolved.descriptor.commandStreamPointer),
                    resolved.stream.bytesConsumed, resolved.stream.commands.size(),
                    static_cast<unsigned>(resolved.stream.slotsConsumed),
                    static_cast<unsigned>(resolved.stream.outputSlotsWritten),
                    static_cast<unsigned>(resolved.stream.fillerSlotsWritten),
                    kindCounts[0], kindCounts[1], kindCounts[2], kindCounts[3],
                    kindCounts[4], kindCounts[5], kindCounts[6], kindCounts[7]);
        const auto previewCount = std::min<std::size_t>(8, resolved.stream.commands.size());
        for (std::size_t i = 0; i < previewCount; ++i) {
            const auto& command = resolved.stream.commands[i];
            std::printf("  PERF1-CMD[%zu] offset=%04X opcode=%02X kind=%u len=%u "
                        "bytes=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                        i, static_cast<unsigned>(command.bankOffset),
                        static_cast<unsigned>(command.opcode),
                        static_cast<unsigned>(command.kind),
                        static_cast<unsigned>(command.length),
                        static_cast<unsigned>(command.bytes[0]),
                        static_cast<unsigned>(command.bytes[1]),
                        static_cast<unsigned>(command.bytes[2]),
                        static_cast<unsigned>(command.bytes[3]),
                        static_cast<unsigned>(command.bytes[4]),
                        static_cast<unsigned>(command.bytes[5]),
                        static_cast<unsigned>(command.bytes[6]),
                        static_cast<unsigned>(command.bytes[7]));
        }
    }

    MASSResolvedProgramResource invalid{};
    assert(!MASSResourceProgramResolver::resolve(rom, -1, 0, invalid));
    assert(!MASSResourceProgramResolver::resolve(rom, 4, 0, invalid));
    assert(!MASSResourceProgramResolver::resolve(rom, 0, -1, invalid));
    assert(!MASSResourceProgramResolver::resolve(rom, 0, 128, invalid));
}

void testActualIC51(const char* path) {
    std::ifstream file(path, std::ios::binary);
    assert(file.good());
    std::vector<std::uint8_t> image(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    assert(image.size() == MASSResourceROM::kImageSize);

    MASSResourceROM rom;
    assert(rom.load(image.data(), image.size()));

    std::uint16_t address = 0;
    assert(rom.readResourceDescriptorAddress(MASSResourceBank::bank0, 0, address));
    assert(address == 0x24d4);
    assert(rom.readResourceDescriptorAddress(MASSResourceBank::bank1, 0, address));
    assert(address == 0x0f5b);

    const std::array<std::array<std::array<std::size_t, 3>, 2>, 2> expectedEndStates{{
        {{{159, 46, 51}, {165, 38, 53}}}, // bank 0: flag clear, then set
        {{{124, 55, 77}, {135, 60, 61}}}  // bank 1: flag clear, then set
    }};
    // Counts of real IC51 group-0x10 commands with nonzero byte +1,
    // bucketed by (opcode & 0x41): 0x00, 0x01, 0x40, 0x41.
    // These prove that all three 0x23C7 paths occur in factory resources.
    const std::array<std::array<std::size_t, 4>, 2> expectedModulationBranches{{
        {{55, 48, 72, 83}}, // flag 0x0A clear
        {{75, 42, 66, 82}}  // flag 0x0A set
    }};
    std::array<std::array<std::size_t, 4>, 2> modulationBranchCounts{};
    // Planner categories: packet, filler, stream-only, record-write,
    // pitch-context, conditional-context, invalid.
    std::array<std::array<std::size_t, 7>, 2> plannerStatusCounts{};
    std::array<std::size_t, 2> pitchParameterCommandCounts{};
    std::array<std::size_t, 2> group0ShortAdvanceCounts{};
    std::array<std::size_t, 2> group0ExtendedPacketCounts{};
    std::array<std::size_t, 2> group0MarkerRecordCounts{};
    constexpr std::array<std::uint8_t, 7> note72ObservedGroup08{{
        0x08u, 0x20u, 0x18u, 0xa0u, 0xf6u, 0x00u, 0x00u
    }};
    std::array<std::size_t, 2> exactNote72Group08Matches{};

    for (const auto bank : {MASSResourceBank::bank0, MASSResourceBank::bank1}) {
        std::set<std::uint16_t> pointers;
        const auto bankNumber = bank == MASSResourceBank::bank0 ? 0u : 1u;
        const auto* bankData = image.data() + bankNumber * MASSResourceROM::kBankSize;
        std::array<std::array<std::size_t, 3>, 2> endStates{};

        for (std::size_t i = 0; i < MASSResourceROM::kPointerCount; ++i) {
            assert(rom.readResourceDescriptorAddress(
                bank, static_cast<std::uint8_t>(i), address));
            assert(pointers.insert(address).second);

            MASSResourceDescriptor descriptor{};
            assert(MASSResourceDescriptorParser::parse(
                bankData, MASSResourceROM::kBankSize, address, descriptor));
            assert(descriptor.commandStreamPointer < MASSResourceROM::kBankSize);

            for (std::size_t flagIndex = 0; flagIndex < 2; ++flagIndex) {
                MASSDecodedResourceStream decoded{};
                assert(MASSCommandStreamDecoder::decode(
                    bankData, MASSResourceROM::kBankSize,
                    descriptor.commandStreamPointer, decoded, flagIndex != 0));
                assert(!decoded.truncated);
                MASSFirmwareCommandBoundaryState plannerState{};
                plannerState.flag0A = flagIndex != 0u;
                for (const auto& command : decoded.commands) {
                    if (command.kind == MASSResourceCommandKind::pitchParameter) {
                        if (command.length == note72ObservedGroup08.size() &&
                            std::equal(note72ObservedGroup08.begin(),
                                       note72ObservedGroup08.end(),
                                       command.bytes.begin())) {
                            ++exactNote72Group08Matches[flagIndex];
                            std::printf(
                                "IC51 EXACT NOTE72 GROUP08 RECORD: bank=%u pointerIndex=%zu "
                                "descriptor=%04X stream=%04X commandOffset=%04X flag0A=%u\\n",
                                static_cast<unsigned>(bankNumber), i,
                                static_cast<unsigned>(address),
                                static_cast<unsigned>(descriptor.commandStreamPointer),
                                static_cast<unsigned>(command.bankOffset),
                                static_cast<unsigned>(flagIndex));
                        }
                        MASSPitchParameterRegisterFields pitchFields{};
                        assert(MASSResourceCommandFieldDecoder::decodePitchParameter(
                            command, pitchFields));
                        assert(pitchFields.opcode == command.opcode);
                        ++pitchParameterCommandCounts[flagIndex];
                    }
                    const auto planned =
                        MASSFirmwareResourceCommandPlanner::plan(command, plannerState);

                    if (command.kind == MASSResourceCommandKind::conditionalRecord) {
                        if (flagIndex != 0u) {
                            assert(planned.status == MASSFirmwarePacketPlanStatus::recordWriteReady);
                            assert(planned.writesRecord && planned.packetCount == 0u);
                            assert(planned.recordBytes[0] == 0x38u);
                            assert(planned.recordPage == plannerState.ram2D);
                            assert(planned.recordOffset == plannerState.ram2E);
                            ++group0MarkerRecordCounts[flagIndex];
                        } else if (command.branchesToExtendedCommand) {
                            assert(planned.status == MASSFirmwarePacketPlanStatus::ready);
                            assert(planned.packetCount == 1u);
                            ++group0ExtendedPacketCounts[flagIndex];
                        } else {
                            assert(planned.status == MASSFirmwarePacketPlanStatus::streamAdvanceOnly);
                            assert(planned.packetCount == 0u && !planned.writesRecord);
                            ++group0ShortAdvanceCounts[flagIndex];
                        }
                    }

                    switch (planned.status) {
                        case MASSFirmwarePacketPlanStatus::ready:
                            assert(planned.packetCount >= 1u &&
                                   planned.packetCount <= 3u);
                            ++plannerStatusCounts[flagIndex][0];
                            break;
                        case MASSFirmwarePacketPlanStatus::fillerSlotOnly:
                            assert(planned.packetCount == 0u);
                            ++plannerStatusCounts[flagIndex][1];
                            break;
                        case MASSFirmwarePacketPlanStatus::streamAdvanceOnly:
                            assert(planned.packetCount == 0u);
                            ++plannerStatusCounts[flagIndex][2];
                            break;
                        case MASSFirmwarePacketPlanStatus::recordWriteReady:
                            assert(planned.packetCount == 0u && planned.writesRecord);
                            ++plannerStatusCounts[flagIndex][3];
                            break;
                        case MASSFirmwarePacketPlanStatus::requiresPitchHandlerState:
                            assert(planned.packetCount == 0u);
                            ++plannerStatusCounts[flagIndex][4];
                            break;
                        case MASSFirmwarePacketPlanStatus::requiresConditionalHandlerState:
                            assert(planned.packetCount == 0u);
                            ++plannerStatusCounts[flagIndex][5];
                            break;
                        default:
                            assert(false && "decoded IC51 command was not classified by planner");
                            ++plannerStatusCounts[flagIndex][5];
                            break;
                    }

                    if (command.kind != MASSResourceCommandKind::multiParameter ||
                        command.bytes[1] == 0)
                        continue;
                    const auto mask = static_cast<std::uint8_t>(command.opcode & 0x41u);
                    std::size_t bucket = 0;
                    switch (mask) {
                        case 0x00: bucket = 0; break;
                        case 0x01: bucket = 1; break;
                        case 0x40: bucket = 2; break;
                        case 0x41: bucket = 3; break;
                        default: assert(false && "unexpected 0x23C7 mask");
                    }
                    ++modulationBranchCounts[flagIndex][bucket];
                }
                if (decoded.endedByControlCommand) {
                    ++endStates[flagIndex][0];
                    if (!flagIndex) {
                        assert(decoded.fillsRemainingSlots);
                        assert(decoded.outputSlotsWritten == MASSCommandStreamDecoder::kMaximumSlots);
                    }
                } else if (decoded.terminated) {
                    ++endStates[flagIndex][1];
                } else if (decoded.slotLimitReached) {
                    ++endStates[flagIndex][2];
                } else {
                    assert(false && "resource stream ended without a firmware terminal state");
                }
            }
        }
        assert(pointers.size() == MASSResourceROM::kPointerCount);
        assert(endStates == expectedEndStates[bankNumber]);
    }
    assert(modulationBranchCounts == expectedModulationBranches);
    // Exact totals across all 512 reference IC51 descriptors.
    assert(group0ShortAdvanceCounts[0] == 1079u);
    assert(group0ExtendedPacketCounts[0] == 553u);
    assert(group0MarkerRecordCounts[1] == 1651u);
    assert(group0ShortAdvanceCounts[1] == 0u);
    assert(group0ExtendedPacketCounts[1] == 0u);
    std::printf("IC51 group-00 routes: short=%zu extended=%zu flag0A-record=%zu\\n",
                group0ShortAdvanceCounts[0], group0ExtendedPacketCounts[0],
                group0MarkerRecordCounts[1]);
    std::printf(
        "IC51 exact Note72 group-08 stream matches: flag0A-clear=%zu flag0A-set=%zu\\n",
        exactNote72Group08Matches[0], exactNote72Group08Matches[1]);
    for (std::size_t flagIndex = 0; flagIndex < 2u; ++flagIndex) {
        assert(plannerStatusCounts[flagIndex][0] > 0u);
        assert(pitchParameterCommandCounts[flagIndex] > 0u);
        assert(plannerStatusCounts[flagIndex][4] == pitchParameterCommandCounts[flagIndex]);
        assert(plannerStatusCounts[flagIndex][5] == 0u);
        assert(plannerStatusCounts[flagIndex][6] == 0u);
        std::printf(
            "IC51 planner flag0A=%u: ready=%zu filler=%zu stream-only=%zu record-write=%zu "
            "pitch-context=%zu decoded-pitch=%zu conditional-context=%zu invalid=%zu\\n",
            static_cast<unsigned>(flagIndex),
            plannerStatusCounts[flagIndex][0],
            plannerStatusCounts[flagIndex][1],
            plannerStatusCounts[flagIndex][2],
            plannerStatusCounts[flagIndex][3],
            plannerStatusCounts[flagIndex][4],
            pitchParameterCommandCounts[flagIndex],
            plannerStatusCounts[flagIndex][5],
            plannerStatusCounts[flagIndex][6]);
    }
}
}


void testMASS1EDDDescriptorOutputProjection() {
    MASSFirmwareXDataPageMemory memory;
    MASS1EDDDescriptorOutputInput input{};
    input.p2Page = 0x29u;
    input.recordOffset = 0x20u;
    input.ram2B = 0x42u;
    input.f0 = 0xa6u;
    input.internalBit0D = true;
    input.internalBit0A = false;
    memory.write(input.p2Page, input.recordOffset, 0x00u);

    // ACC.2 clear: the 0x210F arm calls 0x0DB7 with R2=0 and
    // R5=RAM[0x2B], then restores P2 from RAM[0x2D].
    auto result = MASS1EDDDescriptorOutputProjection::execute(memory, input);
    assert(result.route == MASS1EDDDescriptorOutputRoute::helper0DB7);
    assert(result.used0DB7 && result.p2RestoredToRAM2D);
    assert(!result.usedDirectPortWrites);
    assert(result.transactions.count == 1u);
    assert(result.r2 == 0x00u && result.r3 == 0x30u);
    assert(result.r4 == 0x85u && result.r5 == 0x42u);
    assert(result.helperPacket.bytes ==
           (std::array<std::uint8_t, 4>{{0x42u, 0x00u, 0x30u, 0x85u}}));
    assert(result.finalInternalBit0C);

    // ACC.2 set: the 0x20CC..0x210B arm emits three direct transactions.
    memory.clear(0u);
    input.p2Page = 0x09u;
    input.recordOffset = 0x05u; // RAM[2E]-0x0F wraps to 0xF6
    input.ram2B = 0x42u;
    input.ram3E = 0x12u;
    input.direct04 = 0x34u;
    input.f0 = 0xa6u;
    input.internalBit0A = true;
    input.internalBit0D = true;
    memory.write(input.p2Page, input.recordOffset, 0x04u);
    memory.write(input.p2Page, 0xf6u, 0xa1u);
    memory.write(input.p2Page, 0xf7u, 0xb2u);
    memory.write(input.p2Page, 0xf8u, 0x3fu);

    result = MASS1EDDDescriptorOutputProjection::execute(memory, input);
    assert(result.route == MASS1EDDDescriptorOutputRoute::directThreePacketPath);
    assert(!result.used0DB7 && result.usedDirectPortWrites);
    assert(result.transactions.count == 3u);
    assert(result.r2 == 0x06u && result.r3 == 0x00u && result.r4 == 0x80u);
    assert(result.r5 == 0x12u && result.r6 == 0x60u && result.r7 == 0x8au);
    assert(result.readOptionalRecordTail && result.finalInternalBit0C);
    assert(result.recordTailOffsets ==
           (std::array<std::uint8_t, 3>{{0xf6u, 0xf7u, 0xf8u}}));
    assert(result.recordTailBytes ==
           (std::array<std::uint8_t, 3>{{0xa1u, 0xb2u, 0x3fu}}));
    assert(result.transactions.packets[0].bytes ==
           (std::array<std::uint8_t, 4>{{0x40u, 0xa1u, 0xb2u, 0x87u}}));
    assert(result.transactions.packets[1].bytes ==
           (std::array<std::uint8_t, 4>{{0x42u, 0x12u, 0x60u, 0x8au}}));
    assert(result.transactions.packets[2].bytes ==
           (std::array<std::uint8_t, 4>{{0x41u, 0x06u, 0x00u, 0x80u}}));

    // The same E2 arm without bit 0A emits only the second and third blocks.
    input.internalBit0A = false;
    result = MASS1EDDDescriptorOutputProjection::execute(memory, input);
    assert(result.transactions.count == 2u);
    assert(!result.readOptionalRecordTail);
    assert(result.transactions.packets[0].bytes ==
           (std::array<std::uint8_t, 4>{{0x42u, 0x12u, 0x60u, 0x8au}}));
    assert(result.transactions.packets[1].bytes ==
           (std::array<std::uint8_t, 4>{{0x41u, 0x06u, 0x00u, 0x80u}}));
}

void testMASS2301ExternalTransferProjection() {
    const std::array<std::uint8_t, 3> payload{{0xa5u, 0x5au, 0xfdu}};
    const auto allFlags = MASS2301ExternalTransferProjection::build(
        payload, 0x07u, 0x20u, false);
    assert(allFlags.preTransferClearMask == 0u);
    assert(allFlags.postTransferSetMask == 0x32u);
    assert(allFlags.writes[0].address == 0xf9u);
    assert(allFlags.writes[0].value == 0xa5u);
    assert(allFlags.writes[1].address == 0xfau);
    assert(allFlags.writes[1].value == 0x5au);
    assert(allFlags.writes[2].address == 0xfbu);
    assert(allFlags.writes[2].value == 0x05u);
    assert((allFlags.finalPacket ==
            std::array<std::uint8_t, 4>{{0x2fu, 0x07u, 0x02u, 0x05u}}));
    assert(!allFlags.setsInternalBit0C);

    const auto noFlags = MASS2301ExternalTransferProjection::build(
        payload, 0x00u, 0x20u, true);
    assert(noFlags.preTransferClearMask == 0x32u);
    assert(noFlags.postTransferSetMask ==
           MASS2301ExternalTransferProjection::kPostTransferSetMask);
    assert(noFlags.setsInternalBit0C);

    const auto mixedFlags = MASS2301ExternalTransferProjection::build(
        payload, 0x05u, 0x31u, false);
    assert(mixedFlags.preTransferClearMask == 0x10u);
    assert(mixedFlags.writes[0].value == payload[0]);
    assert(mixedFlags.writes[1].value == payload[1]);
    assert(mixedFlags.writes[2].value == 0x05u);
    assert(mixedFlags.finalPacket[0] == 0x3fu);

    // The firmware fill starts at RAM[2E], writes 0x38 every eight bytes,
    // and stops exactly at F8. Starting at F8 performs no writes.
    auto padding = MASS2301ExternalTransferProjection::buildPaddingPlan(0x00u, false);
    assert(padding.valid && padding.count == 31u);
    assert(padding.writes[0].address == 0x00u);
    assert(padding.writes[0].value == 0x38u);
    assert(padding.writes[30].address == 0xf0u);
    assert(padding.resultingCursor == 0xf8u);

    padding = MASS2301ExternalTransferProjection::buildPaddingPlan(0xf8u, false);
    assert(padding.valid && padding.count == 0u);
    assert(padding.resultingCursor == 0xf8u);

    padding = MASS2301ExternalTransferProjection::buildPaddingPlan(0x18u, true);
    assert(padding.valid && padding.count == 0u);
    assert(padding.resultingCursor == 0x18u);

    padding = MASS2301ExternalTransferProjection::buildPaddingPlan(0x19u, false);
    assert(!padding.valid);
}

int main(int argc, char** argv) {
    testPointerTableAndPartMapping();
    testMASSPitchSlotGuardProjection();
    testMASS1EDDRecordRouteDecoder();
    testMASS0DCEExchangeDecoder();
    testMASS0DF7ProbeProjection();
    testMASS0E3AInitializationProjection();
    testMASS0E21ControlIndexWriter();
    testMASS2301ExternalTransferProjection();
    testMASS0DB7PacketBuilder();
    testMASS1EDDRecordPacketSequenceBuilder();
    testMASSFirmwarePitchSlotCorrectionProjection();
    testMASSFirmwarePitchInterpolationPacketProjection();
    testMASS09B9SlotInterpolationArithmetic();
    testMASS1C61PitchParameterExecutionProjection();
    testMASS1C61SecondaryTableAddress();
    testMASS1C61AccumulatorTransform();
    testMASS1C61InterpolationLookup();
    testMASS1C61InterpolationArithmetic();
    testMASS1EDDLookupIndexBuilder();
    testMASS1EDDPostLookup();
    testMASS1EDDParameterPipeline();
    testMASS1EDDSlotCoefficientStage();
    testMASS1EDDFullParameterPipeline();
    testMASS1890Arithmetic();
    testMASS2381AddressBuilder();
    testMASSModulationScaleMode41();
    testMASSIndexedPairMathProjection();
    testMASS1848Arithmetic();
    testFirmwareROMTableView();
    if (argc > 2)
        testActualFirmwareROMTables(argv[2]);
    testResourceSelectionRecordParser();
    testFirmwareXDataPageMemory();
    testMASSFirmwareEndpointSlotProjection();
    testMASSFirmwareEndpointSlotServiceProjection();
    testMASS1EDDDescriptorOutputProjection();
    testFirmwareResourceCommandPlanner();
    testCommandRegisterFieldDecoders();
    testMultiParameterPacketSequenceBuilder();
    testConditionalExtendedPacketBuilder();
    testFourByteParameterPacketBuilder();
    testTerminalHardwarePacketBuilder();
    testDescriptorParser();
    testCommandStreamDecoder();
    if (argc > 1) {
        testActualIC51(argv[1]);
        testActualBulkBlockLoader(argv[1]);
        testBankProgramResolver(argv[1]);
        testOriginalVoiceProgramRuntime(argv[1], argc > 2 ? argv[2] : nullptr);
    }
    return 0;
}
