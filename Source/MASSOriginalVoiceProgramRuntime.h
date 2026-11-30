#pragma once

#include "MASSResourceROM.h"
#include "MASSFirmwareResourceCommandPlanner.h"
#include "MASSFirmwarePitchParameterExecution.h"
#include "MASSFirmwareXDataPageMemory.h"
#include "MASSVoiceManager.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

struct MASSFirmwareQueuedPacketBatch {
    // One IC51 command may emit up to three ordered 0x0DB7 packets.
    // Keep that transaction boundary intact when handing packets downstream.
    std::array<MASSFirmwarePlannedPacket, 3> packets{};
    std::uint8_t packetCount = 0;
};

// Real-time-safe binding between an allocated host voice and the immutable
// IC51 program streams decoded at startup. This is the first original-resource
// execution boundary: it binds the exact selected bank/program and retains
// both transient firmware-flag stream variants without guessing which
// call-site context is active for a particular command.
//
// It intentionally does not decode waveform samples or claim that the
// reconstructed C000-FFFF image is PCM. The actual playback/DSP layer remains
// a separate implementation stage.
class MASSOriginalVoiceProgramRuntime {
public:
    static constexpr std::size_t kVoiceCount = VoiceManager::kVoiceCount;
    static constexpr std::size_t kFirmwareVariantCount = 2;
    static constexpr std::size_t kMaximumQueuedPackets = 48;

    struct VoiceProgramBinding {
        bool active = false;
        bool releasing = false;
        std::uint8_t part = 0;
        std::uint8_t channel = 0;
        std::uint8_t note = 0;
        std::uint8_t velocity = 0;
        std::uint8_t bankNumber = 0;
        std::uint8_t soundNumber = 0;
        std::uint8_t drumSetNumber = 0xff;
        std::array<const MASSResolvedProgramResource*, kFirmwareVariantCount> variants{};
        std::uint16_t descriptorAddress = 0;
        std::uint16_t streamPointer = 0;
        std::uint8_t slotsConsumed = 0;
        std::uint8_t outputSlotsWritten = 0;
        std::uint8_t fillerSlotsWritten = 0;
        std::size_t commandCount = 0;
        std::array<std::size_t, kFirmwareVariantCount> commandCursors{};
    };

    void setProgramCatalog(const MASSResourceProgramCatalog* catalog) noexcept {
        programCatalog_ = catalog;
    }

    void setExternalSoundMemoryImage(
        const MASSIC51ExternalSoundMemoryImage* image) noexcept {
        externalSoundMemoryImage_ = image;
    }

    const MASSResourceProgramCatalog* programCatalog() const noexcept {
        return programCatalog_;
    }

    const MASSIC51ExternalSoundMemoryImage* externalSoundMemoryImage() const noexcept {
        return externalSoundMemoryImage_;
    }

    void reset() noexcept {
        voices_.fill(VoiceProgramBinding{});
        packetQueues_.fill(PacketQueue{});
    }

    void resetVoice(int voiceIndex) noexcept {
        if (validVoice(voiceIndex)) {
            voices_[static_cast<std::size_t>(voiceIndex)] = VoiceProgramBinding{};
            packetQueues_[static_cast<std::size_t>(voiceIndex)] = PacketQueue{};
        }
    }

    // Synchronize from the authoritative VoiceSlot. This also handles mono
    // legato retargeting, which changes VoiceSlot note/program fields without
    // necessarily issuing a fresh backend noteOn callback.
    bool synchronizeVoice(int voiceIndex, const VoiceSlot& voice) noexcept {
        if (!validVoice(voiceIndex))
            return false;
        if (!voice.active) {
            resetVoice(voiceIndex);
            return false;
        }

        auto& binding = voices_[static_cast<std::size_t>(voiceIndex)];
        const bool resourceIdentityChanged =
            !binding.active ||
            binding.part != voice.part ||
            binding.bankNumber != voice.bankNumber ||
            binding.soundNumber != voice.soundNumber;
        if (resourceIdentityChanged)
            bind(voiceIndex, voice);
        else {
            binding.channel = voice.channel;
            binding.note = voice.note;
            binding.velocity = voice.velocity;
            binding.releasing = voice.releasing;
            binding.drumSetNumber = voice.drumSetNumber;
        }
        return binding.active;
    }

    bool noteOn(int voiceIndex, const VoiceSlot& voice) noexcept {
        if (!validVoice(voiceIndex) || !voice.active)
            return false;
        bind(voiceIndex, voice);
        return voices_[static_cast<std::size_t>(voiceIndex)].active;
    }

    void noteOff(int voiceIndex) noexcept {
        if (!validVoice(voiceIndex))
            return;
        auto& binding = voices_[static_cast<std::size_t>(voiceIndex)];
        if (binding.active)
            binding.releasing = true;
    }

    const VoiceProgramBinding* bindingForVoice(int voiceIndex) const noexcept {
        return validVoice(voiceIndex) ? &voices_[static_cast<std::size_t>(voiceIndex)] : nullptr;
    }

    const MASSResolvedProgramResource* programForVoice(
        int voiceIndex, bool firmwareFlag0ASet) const noexcept {
        const auto* binding = bindingForVoice(voiceIndex);
        if (binding == nullptr || !binding->active)
            return nullptr;
        return binding->variants[firmwareFlag0ASet ? 1u : 0u];
    }

    const MASSResourceCommand* commandForVoice(
        int voiceIndex, bool firmwareFlag0ASet,
        std::size_t commandIndex) const noexcept {
        const auto* program = programForVoice(voiceIndex, firmwareFlag0ASet);
        if (program == nullptr || commandIndex >= program->stream.commands.size())
            return nullptr;
        return &program->stream.commands[commandIndex];
    }

    void rewindCommandStream(int voiceIndex, bool firmwareFlag0ASet) noexcept {
        if (!validVoice(voiceIndex))
            return;
        auto& binding = voices_[static_cast<std::size_t>(voiceIndex)];
        binding.commandCursors[firmwareFlag0ASet ? 1u : 0u] = 0;
        packetQueues_[static_cast<std::size_t>(voiceIndex)] = PacketQueue{};
    }

    const MASSResourceCommand* peekNextCommand(
        int voiceIndex, bool firmwareFlag0ASet) const noexcept {
        const auto* binding = bindingForVoice(voiceIndex);
        if (binding == nullptr || !binding->active)
            return nullptr;
        const auto variant = firmwareFlag0ASet ? 1u : 0u;
        const auto* program = binding->variants[variant];
        const auto cursor = binding->commandCursors[variant];
        if (program == nullptr || cursor >= program->stream.commands.size())
            return nullptr;
        return &program->stream.commands[cursor];
    }

    const MASSResourceCommand* nextCommand(
        int voiceIndex, bool firmwareFlag0ASet) noexcept {
        const auto* command = peekNextCommand(voiceIndex, firmwareFlag0ASet);
        if (command != nullptr)
            (void) advanceCommand(voiceIndex, firmwareFlag0ASet);
        return command;
    }

    // Plan the current immutable command without advancing its cursor.
    // This is useful when the caller is collecting a missing firmware-boundary
    // snapshot: a requires* result can be retried without rewinding the stream.
    MASSFirmwarePacketPlan previewNextCommand(
        int voiceIndex, bool firmwareFlag0ASet,
        const MASSFirmwareCommandBoundaryState& state) const noexcept {
        const auto* command = peekNextCommand(voiceIndex, firmwareFlag0ASet);
        if (command == nullptr) {
            MASSFirmwarePacketPlan exhausted{};
            exhausted.status = MASSFirmwarePacketPlanStatus::commandStreamExhausted;
            return exhausted;
        }
        return MASSFirmwareResourceCommandPlanner::plan(*command, state);
    }

    // Commit exactly one command after its preview has been handled. The
    // caller owns this commit boundary because some command classes require
    // additional IC4 state before they can be executed.
    bool advanceCommand(int voiceIndex, bool firmwareFlag0ASet) noexcept {
        if (!validVoice(voiceIndex))
            return false;
        auto& binding = voices_[static_cast<std::size_t>(voiceIndex)];
        const auto variant = firmwareFlag0ASet ? 1u : 0u;
        const auto* program = binding.active ? binding.variants[variant] : nullptr;
        if (program == nullptr ||
            binding.commandCursors[variant] >= program->stream.commands.size())
            return false;
        ++binding.commandCursors[variant];
        return true;
    }

    // Transactionally stage a firmware-classified command. 0x0DB7 packets are
    // copied into the bounded per-voice transport queue. The 0x1BEF
    // [0x38,R2,R3,R4] record write is applied to the shared P2:R0 XDATA image;
    // it is not reclassified as a mailbox packet. Snapshot-dependent commands
    // and packet batches that do not fit remain at the cursor.
    bool stageNextCommand(
        int voiceIndex, bool firmwareFlag0ASet,
        const MASSFirmwareCommandBoundaryState& state,
        MASSFirmwarePacketPlan& stagedPlan) noexcept {
        if (!validVoice(voiceIndex))
            return false;
        auto& queue = packetQueues_[static_cast<std::size_t>(voiceIndex)];
        const auto preview = previewNextCommand(
            voiceIndex, firmwareFlag0ASet, state);
        const bool terminal =
            preview.status == MASSFirmwarePacketPlanStatus::ready ||
            preview.status == MASSFirmwarePacketPlanStatus::fillerSlotOnly ||
            preview.status == MASSFirmwarePacketPlanStatus::streamAdvanceOnly ||
            preview.status == MASSFirmwarePacketPlanStatus::recordWriteReady ||
            preview.status == MASSFirmwarePacketPlanStatus::extendedBranchSuppressed;
        if (!terminal)
            return false;
        // Reserve and copy the complete batch first. No cursor movement is
        // visible until every packet has a queue slot. The queue is private to
        // this runtime, so the reservation cannot be interleaved by a consumer.
        if (queue.count > kMaximumQueuedPackets ||
            preview.packetCount > kMaximumQueuedPackets - queue.count ||
            (preview.packetCount != 0u &&
             queue.batchCount >= kMaximumQueuedPackets))
            return false;

        const auto previousCount = queue.count;
        const auto previousBatchCount = queue.batchCount;
        if (preview.packetCount != 0u &&
            !appendPacketBatch(queue, preview))
            return false;

        // Commit the IC51 cursor last. If the binding became invalid between
        // preview and commit, roll back both packet and batch reservations.
        if (!advanceCommand(voiceIndex, firmwareFlag0ASet)) {
            queue.count = previousCount;
            queue.batchCount = previousBatchCount;
            return false;
        }
        if (preview.status == MASSFirmwarePacketPlanStatus::recordWriteReady)
            xdataMemory_.writeRecord(
                preview.recordPage, preview.recordOffset, preview.recordBytes);
        stagedPlan = preview;
        return true;
    }

    // Enqueue a fully planned packet batch produced by another verified
    // firmware stage (for example, a later interpolation writer). This does
    // not move an IC51 command cursor; the caller owns that stage's commit.
    bool enqueuePacketBatch(
        int voiceIndex, const MASSFirmwarePacketPlan& plan) noexcept {
        if (!validVoice(voiceIndex) ||
            plan.status != MASSFirmwarePacketPlanStatus::ready)
            return false;
        return appendPacketBatch(
            packetQueues_[static_cast<std::size_t>(voiceIndex)], plan);
    }

    // Copy the complete next command batch for an atomic downstream handoff.
    // The returned value owns its bytes and does not expose the queue storage.
    bool peekQueuedBatch(
        int voiceIndex, MASSFirmwareQueuedPacketBatch& batch) const noexcept {
        batch = MASSFirmwareQueuedPacketBatch{};
        if (!validVoice(voiceIndex))
            return false;
        const auto& queue = packetQueues_[static_cast<std::size_t>(voiceIndex)];
        if (queue.batchCount == 0u)
            return false;
        const auto count = queue.batchPacketCounts[queue.batchHead];
        if (count == 0u || count > batch.packets.size() || count > queue.count)
            return false;
        batch.packetCount = count;
        for (std::size_t i = 0; i < count; ++i)
            batch.packets[i] =
                queue.packets[(queue.head + i) % kMaximumQueuedPackets];
        return true;
    }

    // Consume every remaining packet from exactly one command transaction.
    // A downstream transport must use this API rather than infer batch
    // boundaries from adjacent four-byte packets.
    bool consumeQueuedBatch(int voiceIndex) noexcept {
        if (!validVoice(voiceIndex))
            return false;
        auto& queue = packetQueues_[static_cast<std::size_t>(voiceIndex)];
        if (queue.batchCount == 0u)
            return false;
        const auto count = queue.batchPacketCounts[queue.batchHead];
        if (count == 0u || count > queue.count)
            return false;
        queue.head = (queue.head + count) % kMaximumQueuedPackets;
        queue.count -= count;
        queue.batchHead = (queue.batchHead + 1u) % kMaximumQueuedPackets;
        --queue.batchCount;
        return true;
    }

    // Legacy packet-at-a-time access remains available for diagnostics. It
    // updates the batch descriptor, while production transport should prefer
    // peekQueuedBatch/consumeQueuedBatch to preserve command atomicity.
    const MASSFirmwarePlannedPacket* peekQueuedPacket(int voiceIndex) const noexcept {
        if (!validVoice(voiceIndex))
            return nullptr;
        const auto& queue = packetQueues_[static_cast<std::size_t>(voiceIndex)];
        return queue.count == 0u ? nullptr : &queue.packets[queue.head];
    }

    bool consumeQueuedPacket(int voiceIndex) noexcept {
        if (!validVoice(voiceIndex))
            return false;
        auto& queue = packetQueues_[static_cast<std::size_t>(voiceIndex)];
        if (queue.count == 0u || queue.batchCount == 0u)
            return false;
        auto& batchCount = queue.batchPacketCounts[queue.batchHead];
        if (batchCount == 0u)
            return false;
        queue.head = (queue.head + 1u) % kMaximumQueuedPackets;
        --queue.count;
        --batchCount;
        if (batchCount == 0u) {
            queue.batchHead = (queue.batchHead + 1u) % kMaximumQueuedPackets;
            --queue.batchCount;
        }
        return true;
    }

    std::size_t queuedPacketCount(int voiceIndex) const noexcept {
        if (!validVoice(voiceIndex))
            return 0u;
        return packetQueues_[static_cast<std::size_t>(voiceIndex)].count;
    }

    std::size_t queuedBatchCount(int voiceIndex) const noexcept {
        if (!validVoice(voiceIndex))
            return 0u;
        return packetQueues_[static_cast<std::size_t>(voiceIndex)].batchCount;
    }

    // Consume one immutable IC51 command and route its already-decoded kind
    // through the exact packet builders. Caller supplies the register/flag
    // snapshot at the corresponding firmware handler boundary.
    MASSFirmwarePacketPlan planNextCommand(
        int voiceIndex, bool firmwareFlag0ASet,
        const MASSFirmwareCommandBoundaryState& state) noexcept {
        const auto* command = peekNextCommand(voiceIndex, firmwareFlag0ASet);
        if (command == nullptr) {
            MASSFirmwarePacketPlan exhausted{};
            exhausted.status = MASSFirmwarePacketPlanStatus::commandStreamExhausted;
            return exhausted;
        }
        auto result = MASSFirmwareResourceCommandPlanner::plan(*command, state);
        // The IC51 cursor advances only when the command's firmware path is
        // fully classified. Snapshot-dependent commands remain pending so
        // the caller can collect IC4 state and retry the same record.
        switch (result.status) {
            case MASSFirmwarePacketPlanStatus::ready:
            case MASSFirmwarePacketPlanStatus::fillerSlotOnly:
            case MASSFirmwarePacketPlanStatus::streamAdvanceOnly:
            case MASSFirmwarePacketPlanStatus::extendedBranchSuppressed:
                (void) advanceCommand(voiceIndex, firmwareFlag0ASet);
                break;
            case MASSFirmwarePacketPlanStatus::recordWriteReady:
                // This branch writes the IC4 record buffer, not the 0x8000
                // external-device mailbox. Apply it to writable XDATA first.
                xdataMemory_.writeRecord(
                    result.recordPage, result.recordOffset, result.recordBytes);
                (void) advanceCommand(voiceIndex, firmwareFlag0ASet);
                break;
            case MASSFirmwarePacketPlanStatus::commandStreamExhausted:
            case MASSFirmwarePacketPlanStatus::requiresPitchHandlerState:
            case MASSFirmwarePacketPlanStatus::requiresConditionalHandlerState:
            case MASSFirmwarePacketPlanStatus::invalidCommand:
                break;
        }
        return result;
    }

    // Preview a group-08 command against a partial or complete captured
    // handler snapshot without consuming it. Missing boundary state can then
    // be acquired and the same command retried.
    MASS1C61PitchExecutionResult previewNextPitchCommand(
        int voiceIndex, bool firmwareFlag0ASet,
        const MASSFirmwareROMView& firmwareROM,
        const MASS1C61PitchExecutionSnapshot& snapshot) const noexcept {
        const auto* command = peekNextCommand(voiceIndex, firmwareFlag0ASet);
        if (command == nullptr) {
            MASS1C61PitchExecutionResult exhausted{};
            exhausted.status = MASS1C61PitchExecutionStatus::commandStreamExhausted;
            return exhausted;
        }
        return MASS1C61PitchParameterExecutionProjection::execute(
            firmwareROM, *command, snapshot);
    }

    // Group-08 path uses a different evidence-bounded projection than the
    // 0x1EDD packet builder. Its address-selection inputs are supplied as a
    // captured handler snapshot; no SAM9407 register semantics are inferred.
    MASS1C61PitchExecutionResult planNextPitchCommand(
        int voiceIndex, bool firmwareFlag0ASet,
        const MASSFirmwareROMView& firmwareROM,
        const MASS1C61PitchExecutionSnapshot& snapshot) noexcept {
        const auto* command = peekNextCommand(voiceIndex, firmwareFlag0ASet);
        if (command == nullptr) {
            MASS1C61PitchExecutionResult exhausted{};
            exhausted.status = MASS1C61PitchExecutionStatus::commandStreamExhausted;
            return exhausted;
        }
        auto result = MASS1C61PitchParameterExecutionProjection::execute(
            firmwareROM, *command, snapshot);
        // A group-08 command is committed only after the complete captured
        // handler state has produced a valid result. Missing snapshots or
        // failed table reads leave the cursor on this command for retry.
        if (result.ready())
            (void) advanceCommand(voiceIndex, firmwareFlag0ASet);
        return result;
    }

    std::size_t commandCursor(int voiceIndex, bool firmwareFlag0ASet) const noexcept {
        const auto* binding = bindingForVoice(voiceIndex);
        return binding != nullptr
            ? binding->commandCursors[firmwareFlag0ASet ? 1u : 0u] : 0u;
    }

    // Read access to the reconstructed startup memory window is intentionally
    // range-checked. This exposes bytes to a future verified decoder without
    // assigning them a PCM/sample interpretation.
    // Writable IC4 XDATA work memory (P2 selects page, offset wraps at 0xFF).
    std::uint8_t readXData(std::uint8_t page, std::uint8_t offset) const noexcept {
        return xdataMemory_.read(page, offset);
    }
    void writeXData(std::uint8_t page, std::uint8_t offset,
                    std::uint8_t value) noexcept {
        xdataMemory_.write(page, offset, value);
    }
    void clearXData(std::uint8_t value = 0u) noexcept {
        xdataMemory_.clear(value);
    }
    const MASSFirmwareXDataPageMemory& xdataMemory() const noexcept {
        return xdataMemory_;
    }

    bool readExternalSoundMemory(std::uint16_t address,
                                 std::uint8_t& value) const noexcept {
        if (externalSoundMemoryImage_ == nullptr ||
            !externalSoundMemoryImage_->isLoaded() ||
            address < MASSIC51ExternalSoundMemoryImage::kBaseAddress ||
            static_cast<std::size_t>(address -
                MASSIC51ExternalSoundMemoryImage::kBaseAddress) >=
                MASSIC51ExternalSoundMemoryImage::kImageSize)
            return false;
        value = externalSoundMemoryImage_->byteAt(address);
        return true;
    }

private:
    struct PacketQueue {
        std::array<MASSFirmwarePlannedPacket, kMaximumQueuedPackets> packets{};
        std::array<std::uint8_t, kMaximumQueuedPackets> batchPacketCounts{};
        std::size_t head = 0;
        std::size_t count = 0;
        std::size_t batchHead = 0;
        std::size_t batchCount = 0;
    };

    static bool appendPacketBatch(
        PacketQueue& queue, const MASSFirmwarePacketPlan& plan) noexcept {
        if (plan.status != MASSFirmwarePacketPlanStatus::ready ||
            plan.packetCount == 0u ||
            plan.packetCount > plan.packets.size() ||
            queue.count > kMaximumQueuedPackets ||
            plan.packetCount > kMaximumQueuedPackets - queue.count ||
            queue.batchCount >= kMaximumQueuedPackets)
            return false;

        for (std::size_t i = 0; i < plan.packetCount; ++i) {
            const auto tail = (queue.head + queue.count) % kMaximumQueuedPackets;
            queue.packets[tail] = plan.packets[i];
            ++queue.count;
        }
        const auto batchTail =
            (queue.batchHead + queue.batchCount) % kMaximumQueuedPackets;
        queue.batchPacketCounts[batchTail] = plan.packetCount;
        ++queue.batchCount;
        return true;
    }

    const MASSResourceProgramCatalog* programCatalog_ = nullptr;
    const MASSIC51ExternalSoundMemoryImage* externalSoundMemoryImage_ = nullptr;
    std::array<VoiceProgramBinding, kVoiceCount> voices_{};
    std::array<PacketQueue, kVoiceCount> packetQueues_{};
    MASSFirmwareXDataPageMemory xdataMemory_{};

    static constexpr bool validVoice(int voiceIndex) noexcept {
        return voiceIndex >= 0 && voiceIndex < static_cast<int>(kVoiceCount);
    }

    void bind(int voiceIndex, const VoiceSlot& voice) noexcept {
        auto& binding = voices_[static_cast<std::size_t>(voiceIndex)];
        binding = VoiceProgramBinding{};
        packetQueues_[static_cast<std::size_t>(voiceIndex)] = PacketQueue{};
        binding.active = true;
        binding.releasing = voice.releasing;
        binding.part = voice.part;
        binding.channel = voice.channel;
        binding.note = voice.note;
        binding.velocity = voice.velocity;
        binding.bankNumber = voice.bankNumber;
        binding.soundNumber = voice.soundNumber;
        binding.drumSetNumber = voice.drumSetNumber;

        if (programCatalog_ == nullptr || !programCatalog_->isLoaded())
            return;

        // Firmware flag 0x0A is a transient interpreter branch, not a stable
        // Part/Performance setting. Cache both already-decoded outcomes and
        // leave branch selection to the exact command handler that needs it.
        binding.variants[0] = programCatalog_->find(
            voice.bankNumber, voice.soundNumber, false);
        binding.variants[1] = programCatalog_->find(
            voice.bankNumber, voice.soundNumber, true);

        // Both variants refer to the same descriptor bank/address for this
        // program. Keep a neutral summary while preserving both streams.
        const auto* summary = binding.variants[0] != nullptr
            ? binding.variants[0] : binding.variants[1];
        if (summary != nullptr) {
            binding.descriptorAddress = summary->descriptorAddress;
            binding.streamPointer = summary->descriptor.commandStreamPointer;
            binding.slotsConsumed = summary->stream.slotsConsumed;
            binding.outputSlotsWritten = summary->stream.outputSlotsWritten;
            binding.fillerSlotsWritten = summary->stream.fillerSlotsWritten;
            binding.commandCount = summary->stream.commands.size();
        }
    }
};

} // namespace technox
