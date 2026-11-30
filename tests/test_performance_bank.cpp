#include "../Source/TechnoXPerformanceBank.h"
#include "../Source/MASSAudioEngine.h"
#include "../Source/MASSOriginalVoiceProgramRuntime.h"
#include "../Source/MASSResourceROM.h"
#include <cassert>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

using namespace technox;

namespace {
std::vector<std::uint8_t> readBytes(const char* path) {
    std::ifstream input(path, std::ios::binary);
    assert(input.good());
    return std::vector<std::uint8_t>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}
std::vector<std::uint8_t> readGzipBytes(const char* path) {
    const auto compressed = readBytes(path);
    juce::MemoryInputStream input(compressed.data(), compressed.size(), false);
    juce::GZIPDecompressorInputStream decompressor(
        &input, false, juce::GZIPDecompressorInputStream::gzipFormat);
    juce::MemoryOutputStream output;
    output.writeFromInputStream(decompressor, -1);
    const auto* begin = static_cast<const std::uint8_t*>(output.getData());
    return std::vector<std::uint8_t>(begin, begin + output.getDataSize());
}

class RuntimeProbeBackend final : public IMASSVoiceBackend {
public:
    void setProgramCatalog(const MASSResourceProgramCatalog* catalog) noexcept override {
        runtime.setProgramCatalog(catalog);
    }
    void prepare(double, int) override {}
    void noteOn(int voiceIndex, const VoiceSlot& voice) noexcept override {
        lastVoice = voice;
        lastVoiceIndex = voiceIndex;
        noteBound = runtime.noteOn(voiceIndex, voice);
    }
    void noteOff(int voiceIndex, const VoiceSlot&) noexcept override { runtime.noteOff(voiceIndex); }
    void resetVoice(int voiceIndex, const VoiceSlot&) noexcept override { runtime.resetVoice(voiceIndex); }
    bool isVoiceFinished(int) const noexcept override { return false; }
    void render(float* const*, int, int, const VoiceManager&, const ModulationMatrix&,
                const MASSPartParameterStore&, const MASSModulationSourceStore&,
                const MASSPartRuntimeControlStore&, const MASSCommonControlStore&,
                const MASSPerformanceImageStore&, const MASSDrumParameterStore&) noexcept override {}
    MASSOriginalVoiceProgramRuntime runtime;
    VoiceSlot lastVoice{};
    int lastVoiceIndex = -1;
    bool noteBound = false;
};

void testMalformedImportIsTransactional(const std::vector<std::uint8_t>& source) {
    PerformanceBank bank;
    assert(bank.loadFromSysEx(source.data(), source.size()));
    assert(bank.count() == 50u);
    auto malformed = source;
    malformed[1] = 0x80u;
    assert(!bank.loadFromSysEx(malformed.data(), malformed.size()));
    assert(bank.count() == 50u);
    assert(bank.at(0) != nullptr && bank.at(0)->name == "ArpPad");
}

void testDirectSysExAndModels(const std::vector<std::uint8_t>& sysex,
                              const std::vector<std::uint8_t>& midi) {
    PerformanceBank bank;
    assert(bank.loadFromSysEx(sysex.data(), sysex.size()));
    assert(bank.count() == 50u);
    assert(bank.current() != nullptr && bank.current()->name == "ArpPad");

    std::set<unsigned> uniquePrograms;
    std::size_t parts = 0;
    std::vector<std::uint8_t> reconstructed;
    reconstructed.reserve(sysex.size());
    for (std::size_t p = 0; p < bank.count(); ++p) {
        const auto* performance = bank.at(p);
        assert(performance != nullptr && performance->sourceIndex == p + 5u);
        assert(performance->nameBlock.completeMessage.size() == 17u);
        assert(performance->commonBlock.completeMessage.size() == 74u);
        reconstructed.insert(reconstructed.end(),
            performance->nameBlock.completeMessage.begin(), performance->nameBlock.completeMessage.end());
        reconstructed.insert(reconstructed.end(),
            performance->commonBlock.completeMessage.begin(), performance->commonBlock.completeMessage.end());

        for (std::size_t part = 0; part < 4u; ++part) {
            const auto* model = performance->partModel(part);
            assert(model != nullptr && model->isLoaded());
            assert(model->sourcePerformanceIndex() == performance->sourceIndex);
            assert(model->partNumber() == 13u + part);
            assert(model->runtimeEventId() == 12u + part);
            assert(model->bankNumber() >= 0 && model->bankNumber() <= 3);
            assert(model->soundNumber() >= 0 && model->soundNumber() <= 127);
            const auto& frame = performance->parts[part].completeMessage;
            assert(frame.size() == PartEditModel::kFrameSize);
            assert(model->originalSysEx() == frame);
            for (std::size_t i = 0; i < PartEditModel::kDataSize; ++i)
                assert(model->rawValue(i) == frame[PartEditModel::kDataOffset + i]);
            uniquePrograms.insert(static_cast<unsigned>(model->bankNumber() * 128 + model->soundNumber()));
            reconstructed.insert(reconstructed.end(), frame.begin(), frame.end());
            ++parts;
        }
    }
    assert(parts == 200u);
    assert(uniquePrograms.size() == 76u);
    assert(reconstructed == sysex);

    auto edited = *bank.at(0)->partModel(0);
    const auto original = edited.originalSysEx();
    const auto reserved = original[7];
    assert(edited.setRawValue(3u, static_cast<std::uint8_t>((edited.rawValue(3u) + 1) & 0x7f)));
    assert(edited.originalSysEx() == original);
    assert(edited.editedSysEx()[7] == reserved);

    PerformanceBank midiBank;
    assert(midiBank.loadFromMidi(midi.data(), static_cast<int>(midi.size())));
    assert(midiBank.count() == 50u);
    for (std::size_t i = 0; i < 50u; ++i) {
        assert(midiBank.at(i)->sourceIndex == bank.at(i)->sourceIndex);
        assert(midiBank.at(i)->name == bank.at(i)->name);
    }
}

void testAll200AssignmentsResolve(const PerformanceBank& bank,
                                  const MASSResourceProgramCatalog& catalog) {
    assert(catalog.isLoaded());
    MASSOriginalVoiceProgramRuntime runtime;
    runtime.setProgramCatalog(&catalog);
    std::size_t checked = 0;
    for (std::size_t p = 0; p < bank.count(); ++p) {
        for (std::size_t part = 0; part < 4u; ++part) {
            const auto* model = bank.at(p)->partModel(part);
            const int bankNumber = model->bankNumber();
            const int soundNumber = model->soundNumber();
            const auto* clearVariant = catalog.find(bankNumber, soundNumber, false);
            const auto* setVariant = catalog.find(bankNumber, soundNumber, true);
            assert(clearVariant != nullptr && setVariant != nullptr);
            assert(clearVariant->bankNumber == bankNumber && clearVariant->soundNumber == soundNumber);
            assert(setVariant->bankNumber == bankNumber && setVariant->soundNumber == soundNumber);

            VoiceSlot voice{};
            voice.active = true;
            voice.part = static_cast<std::uint8_t>(model->runtimeEventId());
            voice.channel = static_cast<std::uint8_t>(part + 1u);
            voice.note = 60u;
            voice.velocity = 100u;
            voice.bankNumber = static_cast<std::uint8_t>(bankNumber);
            voice.soundNumber = static_cast<std::uint8_t>(soundNumber);
            runtime.resetVoice(0);
            assert(runtime.noteOn(0, voice));
            const auto* binding = runtime.bindingForVoice(0);
            assert(binding != nullptr && binding->active);
            assert(binding->variants[0] == clearVariant && binding->variants[1] == setVariant);
            ++checked;
        }
    }
    assert(checked == 200u);
}

void testEngineNoteOnUsesPerformanceProgram(const PerformanceBank& bank,
                                            const MASSResourceProgramCatalog& catalog) {
    RuntimeProbeBackend backend;
    MASSAudioEngine engine(&backend);
    engine.setProgramCatalog(&catalog);
    engine.prepare(44100.0, 64);
    bool tested = false;
    for (std::size_t p = 0; p < bank.count() && !tested; ++p) {
        for (std::size_t part = 0; part < 4u && !tested; ++part) {
            const auto* model = bank.at(p)->partModel(part);
            if (model->rawValue(static_cast<std::size_t>(PartParameter::trackMode)) == 0)
                continue;
            const int runtimePart = static_cast<int>(model->partNumber() - 1u);
            for (std::size_t parameter = 0; parameter < PartEditModel::kDataSize; ++parameter)
                assert(engine.setPartParameterRaw(runtimePart,
                    static_cast<PartParameter>(parameter), model->rawValue(parameter)));
            engine.noteOn(static_cast<std::uint8_t>(runtimePart),
                          static_cast<std::uint8_t>(runtimePart + 1), 60u, 100u);
            assert(backend.lastVoice.active && backend.noteBound);
            assert(backend.lastVoice.bankNumber == model->bankNumber());
            assert(backend.lastVoice.soundNumber == model->soundNumber());
            const auto* binding = backend.runtime.bindingForVoice(backend.lastVoiceIndex);
            assert(binding != nullptr && binding->active);
            assert(binding->variants[0] == catalog.find(
                model->bankNumber(), model->soundNumber(), false));
            tested = true;
        }
    }
    assert(tested);
}
} // namespace

int main(int argc, char** argv) {
    assert(argc == 4);
    const auto sysex = readGzipBytes(argv[1]);
    const auto midi = readBytes(argv[2]);
    const auto ic51 = readBytes(argv[3]);
    testMalformedImportIsTransactional(sysex);
    testDirectSysExAndModels(sysex, midi);
    PerformanceBank bank;
    assert(bank.loadFromSysEx(sysex.data(), sysex.size()));
    MASSResourceROM rom;
    assert(rom.load(ic51.data(), ic51.size()));
    MASSResourceProgramCatalog catalog;
    assert(catalog.loadBothFirmwareFlagVariants(rom));
    testAll200AssignmentsResolve(bank, catalog);
    testEngineNoteOnUsesPerformanceProgram(bank, catalog);
    return 0;
}
