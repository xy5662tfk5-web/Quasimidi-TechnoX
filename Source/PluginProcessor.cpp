#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "TechnoXPerformanceLayers.h"
#include "TechnoXPanelControlMap.h"
#include "BinaryData.h"

#include <cmath>
#include <limits>

namespace {
constexpr int kStateMagicV1 = 0x54584E50; // TXNP
constexpr int kStateMagicV2 = 0x54584E32; // TXN2: Part values + MIDI channels
constexpr int kStateMagicV3 = 0x54584E33; // TXN3: Part + four Common values + MIDI channels
constexpr int kStateMagicV4 = 0x54584E34; // TXN4: Part + five Common values + MIDI channels + routing mode
constexpr int kStateMagicV5 = 0x54584E35; // TXN5: adds all 16 Sequencer-Multi Parts
constexpr int kStateMagicV6 = 0x54584E36; // TXN6: stores Drum Set separately from Part Sound Number
constexpr int kPartStateBytesV2 = 50 * 4 * 24 + 4;
constexpr int kPartStateBytesV3 = 50 * 4 * 24 + 50 * 4 + 4;
constexpr int kPartStateBytesV4 = 50 * 4 * 24 + 50 * 5 + 4 + 1;
constexpr int kSequencerChannelBytesV5 = 16;
constexpr int kSequencerStateBytesV5 = 16 * 24;
constexpr int kPartStateBytesV5 = kPartStateBytesV4 + (kSequencerChannelBytesV5 - 4)
    + kSequencerStateBytesV5;
constexpr int kPartStateBytesV6 = kPartStateBytesV5 + 1;
}

QuasimidiTechnoXAudioProcessor::QuasimidiTechnoXAudioProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      voiceBackend(std::make_unique<technox::SAM9407VoiceBackend>()),
      massEngine(voiceBackend.get()),
      firmwarePeripheralBridge(massEngine)
{
    for (auto& performance : partValues)
        for (auto& part : performance)
            for (auto& parameter : part)
                parameter.store(0, std::memory_order_relaxed);
    initialiseSequencerPartStates();
    for (auto& performance : commonValues)
        for (auto& value : performance)
            value.store(-1, std::memory_order_relaxed);
    // Sequencer Multi Parts 1..16 default to MIDI channels 1..16.
    for (std::size_t part = 0; part < partMidiChannels.size(); ++part)
        partMidiChannels[part].store(static_cast<int>(part + 1), std::memory_order_relaxed);

    int sysexGzipSize = 0;
    int midiSize = 0;
    int catalogSize = 0;
    int resourceRomSize = 0;
    bool performanceBankLoaded = false;
    if (const auto* compressedData = BinaryData::getNamedResource(
            "technox_3140_factory_performances_syx_gz", sysexGzipSize)) {
        juce::MemoryInputStream compressedInput(
            compressedData, static_cast<std::size_t>(sysexGzipSize), false);
        juce::GZIPDecompressorInputStream decompressor(
            &compressedInput, false, juce::GZIPDecompressorInputStream::gzipFormat);
        juce::MemoryOutputStream rawSysEx;
        rawSysEx.writeFromInputStream(decompressor, -1);
        if (rawSysEx.getDataSize() > 0) {
            performanceBankLoaded = performanceBank.loadFromSysEx(
                rawSysEx.getData(), static_cast<std::size_t>(rawSysEx.getDataSize()));
        }
    }
    // Retain the MIDI wrapper as a compatibility fallback.
    if (!performanceBankLoaded) {
        if (const auto* midiData = BinaryData::getNamedResource("TECHNOX_MID", midiSize))
            performanceBankLoaded = performanceBank.loadFromMidi(midiData, midiSize);
    }
    if (const auto* catalogData = BinaryData::getNamedResource("technox_ins_json", catalogSize))
        soundCatalog.loadFromJson(catalogData, catalogSize);
    const auto* resourceData = BinaryData::getNamedResource(
        "technox_IC51_nm27c010_v105_bin", resourceRomSize);
    if (resourceData != nullptr &&
        resourceROM.load(reinterpret_cast<const std::uint8_t*>(resourceData),
                         static_cast<std::size_t>(resourceRomSize)) &&
        resourceProgramCatalog.loadBothFirmwareFlagVariants(resourceROM)) {
        // The catalog is immutable after construction. Every voice backend can
        // resolve its captured bank/program pair without parsing or allocating
        // on the audio thread.
        massEngine.setProgramCatalog(&resourceProgramCatalog);
    }
    int firmwareRomSize = 0;
    if (const auto* firmwareData = BinaryData::getNamedResource(
            "technox_IC4_mx27c1000_v105_bin", firmwareRomSize)) {
        firmwareMachine = std::make_unique<technox::TechnoX8032Machine>();
        if (firmwareMachine->loadIC4Rom(
                reinterpret_cast<const std::uint8_t*>(firmwareData),
                static_cast<std::size_t>(firmwareRomSize))) {
            if (resourceData != nullptr &&
                !firmwareMachine->loadIC51Rom(
                    reinterpret_cast<const std::uint8_t*>(resourceData),
                    static_cast<std::size_t>(resourceRomSize))) {
                firmwareMachine.reset();
            } else {
                firmwareMachine->reset(); // CPU starts at the original reset vector
            }
        } else {
            firmwareMachine.reset();
        }
    }
    if (firmwareMachine != nullptr)
        firmwareMachine->setSoundHostPeripheral(&firmwarePeripheralBridge);

    if (firmwareMachine != nullptr && resourceROM.isLoaded()) {
        // Extract the firmware-visible, descrambled IC4 code once on startup.
        // The FX catalog then resolves both IC51 banks and every block stream
        // before the real-time audio thread can access it.
        std::array<std::uint8_t, technox::TechnoX8032Machine::kCodeSpaceSize>
            firmwareCode{};
        for (std::size_t address = 0; address < firmwareCode.size(); ++address)
            firmwareCode[address] = firmwareMachine->readCode(
                static_cast<std::uint16_t>(address));

        // Reconstruct the exact 16-KiB C000-FFFF memory image produced by
        // the original AF1A/AF05 startup transfer. The parser uses IC51 bank 0,
        // R7=0x48 and the real IC4 remap table at 0xADDD; it does not infer
        // PCM/sample semantics from these bytes.
        if (externalSoundMemoryImage.load(
                resourceROM, firmwareCode.data(), firmwareCode.size())) {
            massEngine.setExternalSoundMemoryImage(&externalSoundMemoryImage);
        }

        const bool fx1Loaded = resourceFX1Catalog.load(
            resourceROM, firmwareCode.data(), firmwareCode.size());
        if (fx1Loaded)
            massEngine.setFX1ResourceCatalog(&resourceFX1Catalog);

        const bool fx2Loaded = resourceFX2Catalog.load(
            resourceROM, firmwareCode.data(), firmwareCode.size());
        if (fx2Loaded)
            massEngine.setFX2ResourceCatalog(&resourceFX2Catalog);

        // Materialize the exact FF10 byte streams for all 21 FX1 and 21 FX2
        // types in both IC51 banks. These vectors are built once at startup;
        // a future SoundHost backend receives read-only plans and never parses
        // descriptors or allocates memory inside processBlock().
        if (fx1Loaded && fx2Loaded &&
            resourceFXUploadPlans.load(resourceFX1Catalog, resourceFX2Catalog)) {
            massEngine.setFXUploadPlanCatalog(&resourceFXUploadPlans);
        }
    }

    initialisePartStates();
    initialiseCommonControlsFromBank();
    syncCurrentPerformanceToEngine();

    // Optional externally captured WAV bank. This is separate from factory
    // IC4/IC51 resources and is loaded before the audio callback starts.
    const auto sampleBankDirectory =
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Quasimidi TechnoX")
            .getChildFile("SampleBank");
    const auto capturedWaveformFile =
        sampleBankDirectory.getChildFile("waveforms.raw");
    const auto capturedMapFile =
        sampleBankDirectory.getChildFile("sample_map.json");
    if (capturedWaveformFile.existsAsFile() && capturedMapFile.existsAsFile()) {
        const bool waveformLoaded = loadWaveformMemoryFile(capturedWaveformFile);
        const bool mapLoaded = waveformLoaded &&
            loadSAM9407SampleMapFile(capturedMapFile);
        if (!mapLoaded) {
            clearSAM9407SampleMap();
            unloadWaveformMemoryFile();
            sampleBankStatus.store(static_cast<int>(
                waveformLoaded ? SampleBankStatus::invalidMap : SampleBankStatus::invalidWaveform),
                std::memory_order_release);
            juce::Logger::writeToLog(
                "TechnoX SampleBank ignored: waveform/map pair failed validation.");
        } else {
            activeSampleBankDirectory = sampleBankDirectory;
            sampleBankStatus.store(static_cast<int>(SampleBankStatus::loaded),
                                    std::memory_order_release);
            juce::Logger::writeToLog(
                "TechnoX external SampleBank loaded from user Application Support.");
        }
    } else if (capturedWaveformFile.existsAsFile() || capturedMapFile.existsAsFile()) {
        sampleBankStatus.store(static_cast<int>(SampleBankStatus::missingFiles),
                               std::memory_order_release);
        juce::Logger::writeToLog(
            "TechnoX SampleBank not loaded: both waveforms.raw and sample_map.json are required.");
    }
}

bool QuasimidiTechnoXAudioProcessor::installVoiceBackend(
    std::unique_ptr<technox::IMASSVoiceBackend> backend) noexcept
{
    if (backend == nullptr)
        return false;

    // MASSAudioEngine clears the old backend and prepares the replacement
    // using the current host sample rate/block size before ownership changes.
    massEngine.setBackend(backend.get());
    voiceBackend = std::move(backend);
    return true;
}

bool QuasimidiTechnoXAudioProcessor::loadWaveformMemoryFile(const juce::File& file)
{
    if (!file.existsAsFile())
        return false;

    auto mappedFile = std::make_unique<juce::MemoryMappedFile>(
        file, juce::MemoryMappedFile::readOnly);
    const auto* mappedBytes = static_cast<const std::uint8_t*>(mappedFile->getData());
    const auto mappedSize = mappedFile->getSize();

    if (!technox::SAM9407ExternalMemoryBus::isValidImageByteCount(
            static_cast<std::uint64_t>(mappedSize)))
        return false;

    technox::MASSWaveformMemoryView candidateView;
    if (!candidateView.attach(mappedBytes, mappedSize))
        return false;

    // New builder manifests bind a map to the exact waveform byte image.
    // Preserve legacy maps without a fingerprint, but never accept a mismatched
    // image when a fingerprint is present.
    if (sampleMapHasWaveformIntegrityMetadata) {
        if (mappedSize != sampleMapExpectedWaveformByteCount)
            return false;
        const auto actualHash = juce::SHA256(mappedBytes, mappedSize).toHexString().toLowerCase();
        if (actualHash != sampleMapExpectedWaveformSHA256)
            return false;
    }

    // A map may have been loaded before the waveform image. Reject a short
    // replacement before publishing it, rather than leaving mapped voices
    // silently unresolved. The caller must keep audio stopped here.
    if (const auto* backend =
            dynamic_cast<const technox::SAM9407VoiceBackend*>(voiceBackend.get())) {
        if (backend->sampleMappingCount() != 0u &&
            !backend->sampleMappingsFitMemory(candidateView))
            return false;
    }

    // The new view points into mappedFile. Move ownership first, then publish
    // the stable view object to the backend. The caller must keep audio stopped.
    waveformMemoryView = candidateView;
    waveformMemoryFile = std::move(mappedFile);
    sampleBankWaveformBytes.store(mappedSize, std::memory_order_release);
    massEngine.setWaveformMemoryView(&waveformMemoryView);
    return true;
}

void QuasimidiTechnoXAudioProcessor::unloadWaveformMemoryFile() noexcept
{
    // Remove the pointer from the backend before the OS mapping is destroyed.
    massEngine.setWaveformMemoryView(nullptr);
    waveformMemoryView.detach();
    waveformMemoryFile.reset();
    sampleBankWaveformBytes.store(0, std::memory_order_release);
}

bool QuasimidiTechnoXAudioProcessor::loadSAM9407SampleMapFile(const juce::File& file)
{
    auto* backend = dynamic_cast<technox::SAM9407VoiceBackend*>(voiceBackend.get());
    if (backend == nullptr || !file.existsAsFile())
        return false;

    const auto root = juce::JSON::parse(file.loadFileAsString());
    const auto* rootObject = root.getDynamicObject();
    if (rootObject == nullptr ||
        rootObject->getProperty("format").toString() != "technox-sam9407-map-v1")
        return false;

    const auto entriesValue = rootObject->getProperty("entries");
    const auto* entries = entriesValue.getArray();
    if (entries == nullptr || entries->isEmpty() ||
        entries->size() > static_cast<int>(technox::SAM9407VoiceBackend::kMaximumSampleMappings))
        return false;

    auto readInteger = [](const juce::DynamicObject& object,
                          const char* key, std::int64_t& destination) -> bool
    {
        const auto value = object.getProperty(juce::Identifier(key));
        if (value.isInt()) {
            destination = static_cast<std::int64_t>(static_cast<int>(value));
            return true;
        }
        if (value.isInt64()) {
            destination = static_cast<std::int64_t>(value);
            return true;
        }
        if (!value.isDouble())
            return false;

        const double number = static_cast<double>(value);
        // A JSON number used as an address/range field must be an exact,
        // finite integer. The upper bound is exclusive because 2^63 is the
        // first double outside the signed 64-bit range.
        constexpr double kInt64Minimum = -9223372036854775808.0;
        constexpr double kInt64MaximumExclusive = 9223372036854775808.0;
        if (!std::isfinite(number) || std::trunc(number) != number ||
            number < kInt64Minimum || number >= kInt64MaximumExclusive)
            return false;

        destination = static_cast<std::int64_t>(number);
        return true;
    };

    const bool hasWaveformByteCount =
        rootObject->hasProperty(juce::Identifier("waveform_byte_count"));
    const bool hasWaveformSHA256 =
        rootObject->hasProperty(juce::Identifier("waveform_sha256"));
    if (hasWaveformByteCount != hasWaveformSHA256)
        return false;

    bool candidateHasWaveformIntegrityMetadata = hasWaveformByteCount;
    std::size_t candidateWaveformByteCount = 0;
    juce::String candidateWaveformSHA256;
    if (candidateHasWaveformIntegrityMetadata) {
        std::int64_t byteCount = 0;
        if (!readInteger(*rootObject, "waveform_byte_count", byteCount) ||
            byteCount <= 0 ||
            static_cast<std::uint64_t>(byteCount) >
                static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
            return false;

        candidateWaveformByteCount = static_cast<std::size_t>(byteCount);
        candidateWaveformSHA256 =
            rootObject->getProperty("waveform_sha256").toString().trim().toLowerCase();
        if (candidateWaveformSHA256.length() != 64)
            return false;
        for (int i = 0; i < candidateWaveformSHA256.length(); ++i) {
            const auto character = candidateWaveformSHA256[i];
            const bool decimal = character >= '0' && character <= '9';
            const bool hexadecimal =
                character >= 'a' && character <= 'f';
            if (!decimal && !hexadecimal)
                return false;
        }

        if (waveformMemoryView.isAttached()) {
            if (candidateWaveformByteCount != waveformMemoryView.sizeInBytes())
                return false;
            const auto actualHash = juce::SHA256(
                waveformMemoryView.data(), waveformMemoryView.sizeInBytes())
                    .toHexString().toLowerCase();
            if (actualHash != candidateWaveformSHA256)
                return false;
        }
    }

    std::array<technox::SAM9407SampleMapEntry,
               technox::SAM9407VoiceBackend::kMaximumSampleMappings> parsed{};
    std::size_t parsedCount = 0;

    for (const auto& item : *entries) {
        const auto* object = item.getDynamicObject();
        if (object == nullptr)
            return false;

        std::int64_t bank = 0, program = 0, start = 0, end = 0;
        std::int64_t sampleRate = 44100, rootNote = 60, tuneCents = 0;
        std::int64_t gain = 127, pan = 64, loopStart = 0, loopEnd = 0;
        std::int64_t keyLow = 0, keyHigh = 127;
        std::int64_t velocityLow = 0, velocityHigh = 127;
        std::int64_t layer = 0;
        if (!readInteger(*object, "bank", bank) ||
            !readInteger(*object, "program", program) ||
            !readInteger(*object, "start_word", start) ||
            !readInteger(*object, "end_word", end) ||
            bank < 0 || bank > 255 || program < 0 || program > 255 ||
            start < 0 || end < 0)
            return false;

        const auto optionalInteger = [&](const char* key, std::int64_t& value) {
            return !object->hasProperty(juce::Identifier(key)) ||
                readInteger(*object, key, value);
        };
        if (!optionalInteger("sample_rate", sampleRate) ||
            !optionalInteger("root_note", rootNote) ||
            !optionalInteger("tune_cents", tuneCents) ||
            !optionalInteger("gain", gain) ||
            !optionalInteger("pan", pan) ||
            !optionalInteger("key_low", keyLow) ||
            !optionalInteger("key_high", keyHigh) ||
            !optionalInteger("velocity_low", velocityLow) ||
            !optionalInteger("velocity_high", velocityHigh) ||
            !optionalInteger("layer", layer) ||
            !optionalInteger("loop_start_word", loopStart) ||
            !optionalInteger("loop_end_word", loopEnd))
            return false;

        technox::SAM9407SampleMapEntry entry{};
        entry.bank = static_cast<std::uint8_t>(bank);
        entry.program = static_cast<std::uint8_t>(program);
        if (end > static_cast<std::int64_t>(
                technox::SAM9407ExternalMemoryBus::kAddressSpaceWordCount) ||
            start > end || sampleRate < 0 || sampleRate > 192000 ||
            rootNote < 0 || rootNote > 127 ||
            tuneCents < -1200 || tuneCents > 1200 ||
            gain < 0 || gain > 127 || pan < 0 || pan > 127 ||
            keyLow < 0 || keyLow > 127 || keyHigh < keyLow || keyHigh > 127 ||
            velocityLow < 0 || velocityLow > 127 ||
            velocityHigh < velocityLow || velocityHigh > 127 ||
            layer < 0 || layer >= static_cast<std::int64_t>(
                technox::SAM9407VoiceBackend::kMaximumLayersPerVoice) ||
            loopStart < 0 || loopEnd < 0 ||
            loopStart > static_cast<std::int64_t>(
                technox::SAM9407ExternalMemoryBus::kAddressSpaceWordCount) ||
            loopEnd > static_cast<std::int64_t>(
                technox::SAM9407ExternalMemoryBus::kAddressSpaceWordCount))
            return false;

        entry.startWord = static_cast<std::uint32_t>(start);
        entry.endWord = static_cast<std::uint32_t>(end);
        entry.sampleRate = static_cast<std::uint32_t>(sampleRate);
        entry.rootNote = static_cast<std::uint8_t>(rootNote);
        entry.tuneCents = static_cast<std::int16_t>(tuneCents);
        entry.gain = static_cast<std::uint8_t>(gain);
        entry.pan = static_cast<std::uint8_t>(pan);
        entry.keyLow = static_cast<std::uint8_t>(keyLow);
        entry.keyHigh = static_cast<std::uint8_t>(keyHigh);
        entry.velocityLow = static_cast<std::uint8_t>(velocityLow);
        entry.velocityHigh = static_cast<std::uint8_t>(velocityHigh);
        entry.layer = static_cast<std::uint8_t>(layer);
        entry.loopStartWord = static_cast<std::uint32_t>(loopStart);
        entry.loopEndWord = static_cast<std::uint32_t>(loopEnd);

        const auto byteOrder = object->getProperty("byte_order").toString().toLowerCase();
        if (byteOrder == "little_endian")
            entry.byteOrder = technox::SAM9407SampleByteOrder::littleEndian;
        else if (byteOrder == "big_endian")
            entry.byteOrder = technox::SAM9407SampleByteOrder::bigEndian;
        else
            return false;

        const auto loopMode = object->getProperty("loop_mode").toString().toLowerCase();
        if (loopMode == "one_shot" || loopMode.isEmpty())
            entry.loopMode = technox::SAM9407LoopMode::oneShot;
        else if (loopMode == "forward")
            entry.loopMode = technox::SAM9407LoopMode::forward;
        else if (loopMode == "alternating")
            entry.loopMode = technox::SAM9407LoopMode::alternating;
        else
            return false;

        parsed[parsedCount++] = entry;
    }

    // Validate the complete replacement before publishing it to the backend.
    technox::SAM9407VoiceBackend validator;
    for (std::size_t i = 0; i < parsedCount; ++i)
        if (!validator.addSampleMapping(parsed[i]))
            return false;

    // If memory is already mapped, validate all exclusive end-word addresses
    // against its actual length before replacing the currently active map.
    // When the map is loaded first, loadWaveformMemoryFile performs the
    // symmetric check before attaching the image.
    if (waveformMemoryView.isAttached() &&
        !validator.sampleMappingsFitMemory(waveformMemoryView))
        return false;

    backend->clearSampleMappings();
    for (std::size_t i = 0; i < parsedCount; ++i) {
        if (!backend->addSampleMapping(parsed[i])) {
            backend->clearSampleMappings();
            return false;
        }
    }
    sampleMapHasWaveformIntegrityMetadata = candidateHasWaveformIntegrityMetadata;
    sampleMapExpectedWaveformByteCount = candidateWaveformByteCount;
    sampleMapExpectedWaveformSHA256 = candidateWaveformSHA256;
    sampleBankMappingCount.store(parsedCount, std::memory_order_release);
    return true;
}

void QuasimidiTechnoXAudioProcessor::clearSAM9407SampleMap() noexcept
{
    if (auto* backend = dynamic_cast<technox::SAM9407VoiceBackend*>(voiceBackend.get()))
        backend->clearSampleMappings();
    sampleMapHasWaveformIntegrityMetadata = false;
    sampleMapExpectedWaveformByteCount = 0;
    sampleMapExpectedWaveformSHA256.clear();
    sampleBankMappingCount.store(0, std::memory_order_release);
}

std::size_t QuasimidiTechnoXAudioProcessor::getSAM9407SampleMappingCount() const noexcept
{
    return sampleBankMappingCount.load(std::memory_order_acquire);
}

juce::File QuasimidiTechnoXAudioProcessor::getDefaultSampleBankDirectory() const
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Quasimidi TechnoX").getChildFile("SampleBank");
}

juce::File QuasimidiTechnoXAudioProcessor::getSampleBankDirectoryForDisplay() const
{
    return activeSampleBankDirectory.isDirectory()
        ? activeSampleBankDirectory : getDefaultSampleBankDirectory();
}

bool QuasimidiTechnoXAudioProcessor::loadSampleBankFromDirectory(
    const juce::File& directory)
{
    if (!directory.isDirectory())
        return false;

    // Sample mappings and the memory-mapped backing image are read directly by
    // the audio callback. Pause processing and take JUCE's callback lock before
    // replacing either object, so no voice can retain a pointer into an unmapped file.
    const bool wasSuspended = isSuspended();
    suspendProcessing(true);
    bool loaded = false;
    {
        const juce::ScopedLock callbackLock(getCallbackLock());
        activeSampleBankDirectory = directory;
        clearSAM9407SampleMap();
        unloadWaveformMemoryFile();

        const auto waveform = directory.getChildFile("waveforms.raw");
        const auto map = directory.getChildFile("sample_map.json");
        if (!waveform.existsAsFile() || !map.existsAsFile()) {
            sampleBankStatus.store(static_cast<int>(SampleBankStatus::missingFiles),
                                   std::memory_order_release);
        } else if (!loadWaveformMemoryFile(waveform)) {
            sampleBankStatus.store(static_cast<int>(SampleBankStatus::invalidWaveform),
                                   std::memory_order_release);
        } else if (!loadSAM9407SampleMapFile(map)) {
            clearSAM9407SampleMap();
            unloadWaveformMemoryFile();
            sampleBankStatus.store(static_cast<int>(SampleBankStatus::invalidMap),
                                   std::memory_order_release);
        } else {
            activeSampleBankDirectory = directory;
            sampleBankStatus.store(static_cast<int>(SampleBankStatus::loaded),
                                   std::memory_order_release);
            loaded = true;
        }
    }
    suspendProcessing(wasSuspended);
    return loaded;
}

bool QuasimidiTechnoXAudioProcessor::rescanSampleBank()
{
    const auto directory = getSampleBankDirectoryForDisplay();
    return loadSampleBankFromDirectory(directory);
}

void QuasimidiTechnoXAudioProcessor::unloadSampleBank()
{
    const bool wasSuspended = isSuspended();
    suspendProcessing(true);
    {
        const juce::ScopedLock callbackLock(getCallbackLock());
        clearSAM9407SampleMap();
        unloadWaveformMemoryFile();
        activeSampleBankDirectory = juce::File{};
        sampleBankStatus.store(static_cast<int>(SampleBankStatus::notLoaded),
                               std::memory_order_release);
    }
    suspendProcessing(wasSuspended);
}

void QuasimidiTechnoXAudioProcessor::initialisePartStates()
{
    for (std::size_t performanceIndex = 0; performanceIndex < performanceBank.count(); ++performanceIndex) {
        const auto* performance = performanceBank.at(performanceIndex);
        if (performance == nullptr)
            continue;
        for (std::size_t partIndex = 0; partIndex < 4; ++partIndex) {
            const auto* model = performance->partModel(partIndex);
            if (model == nullptr || !model->isLoaded())
                continue;
            for (std::size_t parameter = 0; parameter < 24; ++parameter) {
                const int value = model->rawValue(parameter);
                if (value >= 0)
                    partValues[performanceIndex][partIndex][parameter].store(value, std::memory_order_relaxed);
            }
        }
    }
}

void QuasimidiTechnoXAudioProcessor::initialiseSequencerPartStates() noexcept
{
    for (std::size_t part = 0; part < sequencerPartValues.size(); ++part) {
        for (std::size_t parameter = 0; parameter < sequencerPartValues[part].size(); ++parameter)
            sequencerPartValues[part][parameter].store(0, std::memory_order_relaxed);

        // Match the engine's neutral defaults for a new Sequencer-Multi Part.
        sequencerPartValues[part][static_cast<std::size_t>(technox::PartParameter::trackMode)]
            .store(1, std::memory_order_relaxed);
        sequencerPartValues[part][static_cast<std::size_t>(technox::PartParameter::transpose)]
            .store(24, std::memory_order_relaxed);
        sequencerPartValues[part][static_cast<std::size_t>(technox::PartParameter::tune)]
            .store(64, std::memory_order_relaxed);
    }
}

void QuasimidiTechnoXAudioProcessor::initialiseCommonControlsFromBank() noexcept
{
    for (std::size_t performanceIndex = 0; performanceIndex < 50; ++performanceIndex) {
        const auto* performance = performanceBank.at(performanceIndex);
        if (performance == nullptr)
            continue;
        const auto& frame = performance->commonBlock.completeMessage;
        if (frame.size() != 74 || frame[0] != 0xF0 || frame[73] != 0xF7)
            continue;
        // Manual Common parameter map: FX1 type 0x2A, FX2 type 0x32,
        // Arpeggiator packed flags/resolution 0x3C, speed 0x3D.
        const int performanceMode = frame[8 + 0x01];
        const int fx1Type = frame[8 + 0x2A];
        const int fx2Type = frame[8 + 0x32];
        const int arpPacked = frame[8 + 0x3C];
        const int arpSpeed = frame[8 + 0x3D];
        if (performanceMode <= 3)
            commonValues[performanceIndex][0].store(performanceMode, std::memory_order_relaxed);
        if (fx1Type <= 127)
            commonValues[performanceIndex][1].store(
                std::min(fx1Type, technox::MASSCommonControlStore::kFXTypeMaximumIndex),
                std::memory_order_relaxed);
        if (fx2Type <= 127)
            commonValues[performanceIndex][2].store(
                std::min(fx2Type, technox::MASSCommonControlStore::kFXTypeMaximumIndex),
                std::memory_order_relaxed);
        commonValues[performanceIndex][3].store(arpPacked & 0x03, std::memory_order_relaxed);
        commonValues[performanceIndex][4].store(arpSpeed, std::memory_order_relaxed);
    }
}

void QuasimidiTechnoXAudioProcessor::syncCurrentPerformanceToEngine() noexcept
{
    const int performanceIndex = getCurrentProgram();
    if (performanceIndex < 0 || performanceIndex >= 50)
        return;
    massEngine.clearPerformanceImage();
    massEngine.clearCommonModulationDepths();
    const auto* selectedPerformance = performanceBank.at(static_cast<std::size_t>(performanceIndex));
    bool performanceImageValid = selectedPerformance != nullptr &&
        selectedPerformance->nameBlock.completeMessage.size() == 17 &&
        selectedPerformance->commonBlock.completeMessage.size() == 74;
    if (performanceImageValid) {
        const auto& nameFrame = selectedPerformance->nameBlock.completeMessage;
        for (int byte = 0; byte < 8; ++byte)
            performanceImageValid = massEngine.setPerformanceNameByte(byte, nameFrame[8 + static_cast<std::size_t>(byte)])
                && performanceImageValid;
        const auto& commonFrame = selectedPerformance->commonBlock.completeMessage;
        for (int byte = 0; byte < 65; ++byte)
            performanceImageValid = massEngine.setPerformanceCommonByte(byte, commonFrame[8 + static_cast<std::size_t>(byte)])
                && performanceImageValid;
        // Manual Common image bytes 0x09..0x28 store four rows of eight
        // modulation depths. Preserve their raw seven-bit values; DSP scaling
        // is still under reverse engineering.
        for (int source = 0; source < 4; ++source)
            for (int destination = 0; destination < 8; ++destination) {
                const int offset = 0x09 + source * 8 + destination;
                massEngine.setCommonModulationDepth(
                    source, destination, commonFrame[8 + static_cast<std::size_t>(offset)]);
            }
        for (int part = 0; part < 4; ++part) {
            const auto& frame = selectedPerformance->parts[static_cast<std::size_t>(part)].completeMessage;
            if (frame.size() != 33) { performanceImageValid = false; continue; }
            for (int byte = 0; byte < 24; ++byte)
                performanceImageValid = massEngine.setPerformancePartByte(part, byte,
                    frame[8 + static_cast<std::size_t>(byte)]) && performanceImageValid;
        }
    }
    massEngine.markPerformanceImageLoaded(performanceImageValid);

    for (int slot = 0; slot < 4; ++slot) {
        for (std::size_t parameter = 0; parameter < 24; ++parameter) {
            const int value = getPartParameterRaw(performanceIndex, slot,
                static_cast<technox::PartParameter>(parameter));
            if (value >= 0)
                massEngine.setPartParameterRaw(12 + slot,
                    static_cast<technox::PartParameter>(parameter), value);
        }
    }
    constexpr technox::MASSCommonControl controls[] = {
        technox::MASSCommonControl::performanceMode, technox::MASSCommonControl::fx1Type,
        technox::MASSCommonControl::fx2Type, technox::MASSCommonControl::arpResolution,
        technox::MASSCommonControl::arpSpeed
    };
    for (std::size_t i = 0; i < 5; ++i) {
        const int value = commonValues[static_cast<std::size_t>(performanceIndex)][i]
            .load(std::memory_order_acquire);
        if (value >= 0)
            massEngine.setCommonControl(controls[i], value);
        else
            massEngine.clearCommonControl(controls[i]);
    }
}

void QuasimidiTechnoXAudioProcessor::syncSequencerPartsToEngine() noexcept
{
    // Sequencer Multi is a distinct live 16-Part state, not the selected
    // factory Performance image. Clear Performance-only global data first.
    massEngine.clearPerformanceImage();
    massEngine.clearCommonModulationDepths();
    constexpr technox::MASSCommonControl performanceOnlyControls[] = {
        technox::MASSCommonControl::performanceMode,
        technox::MASSCommonControl::fx1Type,
        technox::MASSCommonControl::fx2Type,
        technox::MASSCommonControl::arpResolution,
        technox::MASSCommonControl::arpSpeed
    };
    for (const auto control : performanceOnlyControls)
        massEngine.clearCommonControl(control);

    for (int part = 0; part < 16; ++part) {
        massEngine.resetPartControllers(part);
        for (std::size_t parameter = 0; parameter < 24; ++parameter) {
            const int value = getSequencerPartParameterRaw(
                part, static_cast<technox::PartParameter>(parameter));
            if (value >= 0)
                massEngine.setPartParameter(part,
                    static_cast<technox::PartParameter>(parameter), value);
        }
    }
    massEngine.setDrumSet(9, getSequencerDrumSet());
}

bool QuasimidiTechnoXAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

void QuasimidiTechnoXAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    massEngine.prepare(sampleRate, samplesPerBlock);
    firmwareCycleTarget = firmwareMachine != nullptr
        ? static_cast<double>(firmwareMachine->elapsedMachineCycles()) : 0.0;
}
void QuasimidiTechnoXAudioProcessor::releaseResources() {}

void QuasimidiTechnoXAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                   juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    const int numSamples = buffer.getNumSamples();
    const double hostSampleRate = getSampleRate();
    const double firmwareBlockStartTarget = firmwareCycleTarget;
    const double firmwareCyclesPerSample =
        firmwareMachine != nullptr && hostSampleRate > 0.0
            ? static_cast<double>(firmwareMachine->machineCyclesPerSecond()) / hostSampleRate
            : 0.0;
    // Host Program Change callbacks may arrive on the message thread. Defer
    // the full Performance image/voice-state replacement until this audio
    // callback so MASSAudioEngine's VoiceManager/backend are never mutated
    // concurrently with render().
    const auto activeRoutingMode = getMidiRoutingMode();
    if (activeRoutingMode == MidiRoutingMode::performanceOmni) {
        if (pendingPerformanceSync.exchange(false, std::memory_order_acq_rel))
            syncCurrentPerformanceToEngine();
    } else {
        if (pendingSequencerSync.exchange(false, std::memory_order_acq_rel))
            syncSequencerPartsToEngine();
    }

    const int performanceIndex = getCurrentProgram();

    if (activeRoutingMode == MidiRoutingMode::performanceOmni) {
        // GUI-originated Performance Part edits are drained on the audio thread.
        panelPartEditMailbox.consume(performanceIndex,
            [this](const technox::PanelPartEditMailbox::Edit& edit) {
                massEngine.setPartParameter(12 + edit.partIndex, edit.parameter, edit.rawValue);
                massEngine.setPerformancePartByte(edit.partIndex,
                    static_cast<int>(edit.parameter), edit.rawValue);
            });
    } else {
        // Sequencer Multi has a separate live 16-Part state and mailbox.
        panelSequencerPartEditMailbox.consume(
            [this](const technox::PanelSequencerPartEditMailbox::Edit& edit) {
                massEngine.setPartParameter(edit.partIndex, edit.parameter, edit.rawValue);
            });
    }

    const int pendingDrumSet = pendingSequencerDrumSet.exchange(-1, std::memory_order_acq_rel);
    if (pendingDrumSet >= 0)
        massEngine.setDrumSet(9, pendingDrumSet);

    const int channelCount = buffer.getNumChannels();
    int renderedSamples = 0;

    // Render audio up to each MIDI event before applying it. Ignoring
    // MidiMessageMetadata::samplePosition made every note/controller change
    // take effect at the start of the block and caused timing jitter.
    const auto renderUntil = [this, &buffer, channelCount, &renderedSamples](int endSample)
    {
        const int end = juce::jlimit(renderedSamples, buffer.getNumSamples(), endSample);
        const int count = end - renderedSamples;
        if (count <= 0)
            return;

        std::array<float*, 2> channels{};
        for (int channel = 0; channel < channelCount; ++channel)
            channels[static_cast<std::size_t>(channel)] = buffer.getWritePointer(channel, renderedSamples);
        massEngine.render(channels.data(), channelCount, count);
        renderedSamples = end;
    };

    const auto clockFirmwareToSample =
        [this, firmwareBlockStartTarget, firmwareCyclesPerSample, numSamples](int samplePosition)
    {
        if (firmwareMachine == nullptr || firmwareMachine->cpuFaulted() ||
            firmwareCyclesPerSample <= 0.0)
            return;
        const int sample = juce::jlimit(0, numSamples, samplePosition);
        firmwareCycleTarget = firmwareBlockStartTarget +
            static_cast<double>(sample) * firmwareCyclesPerSample;
        const auto targetCycles = static_cast<std::uint64_t>(firmwareCycleTarget);
        const auto currentCycles = firmwareMachine->elapsedMachineCycles();
        if (targetCycles > currentCycles)
            firmwareMachine->runForMachineCycles(targetCycles - currentCycles);
    };

    const auto handleMessage = [this, performanceIndex, activeRoutingMode](const juce::MidiMessage& message)
    {
        if (message.isController()) {
            if (message.getControllerNumber() == 124)
                setMidiRoutingMode(MidiRoutingMode::partChannels);
            else if (message.getControllerNumber() == 125)
                setMidiRoutingMode(MidiRoutingMode::performanceOmni);
        }
        // A MIDI mode command takes effect on the next audio block, after the
        // corresponding 16-Part/Performance state has been synchronized.
        const bool omniPerformance = activeRoutingMode == MidiRoutingMode::performanceOmni;
        std::array<int, 16> targetSlots{};
        int targetCount = 0;
        if (omniPerformance) {
            for (int slot = 0; slot < 4; ++slot)
                if (isPerformancePartActive(slot))
                    targetSlots[static_cast<std::size_t>(targetCount++)] = slot;
        } else {
            const int slot = partSlotForMidiChannel(message.getChannel());
            if (slot >= 0)
                targetSlots[static_cast<std::size_t>(targetCount++)] = slot;
        }

        if (message.isNoteOn()) {
            for (int i = 0; i < targetCount; ++i) {
                const int slot = targetSlots[static_cast<std::size_t>(i)];
                const int enginePart = omniPerformance ? 12 + slot : slot;
                massEngine.noteOn(static_cast<std::uint8_t>(enginePart),
                                  static_cast<std::uint8_t>(message.getChannel()),
                                  static_cast<std::uint8_t>(message.getNoteNumber()),
                                  static_cast<std::uint8_t>(message.getVelocity()));
            }
        } else if (message.isNoteOff()) {
            massEngine.noteOff(static_cast<std::uint8_t>(message.getChannel()),
                               static_cast<std::uint8_t>(message.getNoteNumber()));
        } else if (message.isAllSoundOff()) {
            massEngine.allSoundsOff(message.getChannel());
        } else if (message.isAllNotesOff()) {
            massEngine.allNotesOff(message.getChannel());
        } else if (message.isPitchWheel()) {
            const int bend = message.getPitchWheelValue() - 8192;
            for (int i = 0; i < targetCount; ++i) {
                const int enginePart = omniPerformance
                    ? 12 + targetSlots[static_cast<std::size_t>(i)]
                    : targetSlots[static_cast<std::size_t>(i)];
                massEngine.setPitchBend(enginePart, bend);
            }
        } else if (message.isChannelPressure()) {
            const int pressure = message.getChannelPressureValue();
            for (int i = 0; i < targetCount; ++i) {
                const int enginePart = omniPerformance
                    ? 12 + targetSlots[static_cast<std::size_t>(i)]
                    : targetSlots[static_cast<std::size_t>(i)];
                massEngine.setAftertouch(enginePart, pressure);
            }
        } else if (message.isController()) {
            const int controller = message.getControllerNumber();
            const int value = message.getControllerValue();
            const int freeControllerNumber = massEngine.performanceImage().isLoaded()
                ? massEngine.performanceImage().commonByte(0x04) : -1;
            if (controller == 80)
                setCommonControlRaw(performanceIndex, technox::MASSCommonControl::fx1Type, value);
            else if (controller == 81)
                setCommonControlRaw(performanceIndex, technox::MASSCommonControl::fx2Type, value);
            else if (controller == 82)
                setCommonControlRaw(performanceIndex, technox::MASSCommonControl::arpResolution, value);
            else if (controller == 83)
                setCommonControlRaw(performanceIndex, technox::MASSCommonControl::arpSpeed, value);

            const auto bankSelectChange = !omniPerformance
                ? midiControlRouter.decodePartBankSelect(controller, value)
                : std::optional<technox::MidiControlRouter::BankSelectChange>{};
            const auto partChange = midiControlRouter.handleControlChange(message.getChannel(), controller, value);
            const auto drumChange = controller == 6
                ? midiControlRouter.decodeDrumNrpnDataEntry(message.getChannel(), value)
                : std::optional<technox::MidiControlRouter::DrumParameterChange>{};
            const auto rpnChange = controller == 6
                ? midiControlRouter.decodeRpnDataEntry(message.getChannel(), value)
                : std::optional<technox::MidiControlRouter::RpnParameterChange>{};
            const auto rpnLsbChange = controller == 38
                ? midiControlRouter.decodeRpnDataEntryLsb(message.getChannel(), value)
                : std::optional<technox::MidiControlRouter::RpnParameterChange>{};

            for (int i = 0; i < targetCount; ++i) {
                const int slot = targetSlots[static_cast<std::size_t>(i)];
                const int enginePart = omniPerformance ? 12 + slot : slot;
                if (bankSelectChange.has_value()) {
                    if (omniPerformance)
                        setPartParameterRaw(performanceIndex, slot,
                            technox::PartParameter::bankNumber, bankSelectChange->bankNumber);
                    else
                        setSequencerPartParameterRaw(slot,
                            technox::PartParameter::bankNumber, bankSelectChange->bankNumber);
                }
                if (partChange.has_value()) {
                    if (omniPerformance)
                        setPartParameterRaw(performanceIndex, slot,
                            partChange->parameter, partChange->rawValue);
                    else
                        setSequencerPartParameterRaw(slot,
                            partChange->parameter, partChange->rawValue);
                }
                if (controller == 1)
                    massEngine.setModWheel(enginePart, value);
                else if (controller == 11)
                    massEngine.setExpression(enginePart, value);
                else if (controller == 64)
                    massEngine.setSustainPedal(enginePart, value >= 64);
                else if (controller == 65)
                    massEngine.setPortamento(enginePart, value >= 64);
                else if (controller == 67)
                    massEngine.setSoftPedal(enginePart, value >= 64);
                else if (controller == 121)
                    massEngine.resetPartControllers(enginePart);
                // Free Controller is an independently selected CC number and
                // may intentionally overlap a conventional controller.
                if (controller == freeControllerNumber && freeControllerNumber >= 0 && controller <= 97)
                    massEngine.setFreeController(enginePart, value);
                if (drumChange.has_value())
                    massEngine.setDrumParameter(enginePart, drumChange->keyNumber,
                                                drumChange->parameterIndex, drumChange->rawValue);
                if (rpnChange.has_value())
                    massEngine.setRpn(enginePart, rpnChange->parameterIndex, rpnChange->rawValue);
                if (rpnLsbChange.has_value())
                    massEngine.setRpnLsb(enginePart, rpnLsbChange->parameterIndex, rpnLsbChange->rawValue);
            }
        } else if (message.isProgramChange() && !omniPerformance) {
            for (int i = 0; i < targetCount; ++i) {
                const int slot = targetSlots[static_cast<std::size_t>(i)];
                const int program = message.getProgramChangeNumber();
                if (slot == 9) {
                    // MIDI channel 10 addresses the dedicated Drum Set number
                    // (manual SysEx address 02 7E 00), not Part Sound Number.
                    if (program >= 0 && program <= 7) {
                        sequencerDrumSet.store(program, std::memory_order_release);
                        massEngine.setDrumSet(9, program);
                    }
                } else {
                    setSequencerPartParameterRaw(
                        slot, technox::PartParameter::soundNumber, program);
                }
            }
        }
    };

    for (const auto metadata : midiMessages) {
        const int eventSample = juce::jlimit(renderedSamples, numSamples, metadata.samplePosition);
        renderUntil(eventSample);
        clockFirmwareToSample(eventSample);
        const auto& message = metadata.getMessage();
        if (firmwareMachine != nullptr && !firmwareMachine->cpuFaulted()) {
            const auto* rawBytes = message.getRawData();
            const auto rawSize = message.getRawDataSize();
            if (rawBytes != nullptr && rawSize > 0)
                firmwareMachine->scheduleAciaMidiBytes(
                    rawBytes, static_cast<std::size_t>(rawSize),
                    static_cast<std::uint64_t>(firmwareCycleTarget));
        }
        handleMessage(message);
    }
    renderUntil(numSamples);
    clockFirmwareToSample(numSamples);
    buffer.applyGain(getOutputGain());
}
void QuasimidiTechnoXAudioProcessor::setCurrentProgram(int index)
{
    if (index >= 0 && performanceBank.select(static_cast<std::size_t>(index)))
        pendingPerformanceSync.store(true, std::memory_order_release);
}

const juce::String QuasimidiTechnoXAudioProcessor::getProgramName(int index)
{
    const auto* performance = index >= 0
        ? performanceBank.at(static_cast<std::size_t>(index)) : nullptr;
    return performance != nullptr ? juce::String::fromUTF8(performance->name.c_str())
                                   : juce::String();
}

juce::String QuasimidiTechnoXAudioProcessor::getCurrentPerformanceName() const
{
    const auto* performance = performanceBank.current();
    return performance != nullptr ? juce::String::fromUTF8(performance->name.c_str())
                                   : juce::String("Bank not loaded");
}

int QuasimidiTechnoXAudioProcessor::getPartParameterRaw(
    int performanceIndex, int partIndex, technox::PartParameter parameter) const noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    if (performanceIndex < 0 || performanceIndex >= 50 || partIndex < 0 || partIndex >= 4 ||
        parameterIndex >= 24)
        return -1;
    return partValues[static_cast<std::size_t>(performanceIndex)]
                     [static_cast<std::size_t>(partIndex)][parameterIndex]
                         .load(std::memory_order_acquire);
}

bool QuasimidiTechnoXAudioProcessor::setPartParameterRaw(
    int performanceIndex, int partIndex, technox::PartParameter parameter, int rawValue) noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    const auto* descriptor = technox::PartEditModel::descriptor(parameterIndex);
    if (performanceIndex < 0 || performanceIndex >= 50 || partIndex < 0 || partIndex >= 4 ||
        descriptor == nullptr || rawValue < 0 || rawValue > descriptor->maximum)
        return false;
    partValues[static_cast<std::size_t>(performanceIndex)]
              [static_cast<std::size_t>(partIndex)][parameterIndex]
                  .store(rawValue, std::memory_order_release);
    if (performanceIndex == getCurrentProgram()) {
        massEngine.setPartParameter(12 + partIndex, parameter, rawValue);
        massEngine.setPerformancePartByte(partIndex, static_cast<int>(parameterIndex), rawValue);
    }
    return true;
}

bool QuasimidiTechnoXAudioProcessor::queuePanelPartParameterRaw(
    int performanceIndex, int partIndex, technox::PartParameter parameter, int rawValue) noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    const auto* descriptor = technox::PartEditModel::descriptor(parameterIndex);
    if (performanceIndex < 0 || performanceIndex >= 50 || partIndex < 0 || partIndex >= 4 ||
        descriptor == nullptr || rawValue < 0 || rawValue > descriptor->maximum)
        return false;

    // Keep the canonical UI/Performance model immediately readable. The
    // engine-side mutation is deferred to processBlock through the mailbox.
    partValues[static_cast<std::size_t>(performanceIndex)]
              [static_cast<std::size_t>(partIndex)][parameterIndex]
                  .store(rawValue, std::memory_order_release);
    return panelPartEditMailbox.publish(performanceIndex, partIndex, parameter, rawValue);
}

int QuasimidiTechnoXAudioProcessor::getSequencerPartParameterRaw(
    int partIndex, technox::PartParameter parameter) const noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    if (partIndex < 0 || partIndex >= static_cast<int>(sequencerPartValues.size()) ||
        parameterIndex >= 24)
        return -1;
    return sequencerPartValues[static_cast<std::size_t>(partIndex)][parameterIndex]
        .load(std::memory_order_acquire);
}

bool QuasimidiTechnoXAudioProcessor::setSequencerPartParameterRaw(
    int partIndex, technox::PartParameter parameter, int rawValue) noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    const auto* descriptor = technox::PartEditModel::descriptor(parameterIndex);
    if (partIndex < 0 || partIndex >= static_cast<int>(sequencerPartValues.size()) ||
        descriptor == nullptr || rawValue < 0 || rawValue > descriptor->maximum)
        return false;

    sequencerPartValues[static_cast<std::size_t>(partIndex)][parameterIndex]
        .store(rawValue, std::memory_order_release);
    massEngine.setPartParameter(partIndex, parameter, rawValue);
    return true;
}

bool QuasimidiTechnoXAudioProcessor::queueSequencerPartParameterRaw(
    int partIndex, technox::PartParameter parameter, int rawValue) noexcept
{
    const auto parameterIndex = static_cast<std::size_t>(parameter);
    const auto* descriptor = technox::PartEditModel::descriptor(parameterIndex);
    if (partIndex < 0 || partIndex >= static_cast<int>(sequencerPartValues.size()) ||
        descriptor == nullptr || rawValue < 0 || rawValue > descriptor->maximum)
        return false;
    sequencerPartValues[static_cast<std::size_t>(partIndex)][parameterIndex]
        .store(rawValue, std::memory_order_release);
    return panelSequencerPartEditMailbox.publish(partIndex, parameter, rawValue);
}

int QuasimidiTechnoXAudioProcessor::getSequencerDrumSet() const noexcept
{
    return juce::jlimit(0, 7, sequencerDrumSet.load(std::memory_order_acquire));
}

bool QuasimidiTechnoXAudioProcessor::queueSequencerDrumSet(int drumSet) noexcept
{
    if (drumSet < 0 || drumSet > 7)
        return false;
    sequencerDrumSet.store(drumSet, std::memory_order_release);
    pendingSequencerDrumSet.store(drumSet, std::memory_order_release);
    return true;
}

juce::String QuasimidiTechnoXAudioProcessor::getSequencerPartSoundName(int partIndex) const
{
    if (partIndex < 0 || partIndex >= static_cast<int>(sequencerPartValues.size()))
        return "Part unavailable";
    if (partIndex == 9)
        return juce::String("DRUM SET ") + juce::String(getSequencerDrumSet() + 1);
    const int bank = getSequencerPartParameterRaw(partIndex, technox::PartParameter::bankNumber);
    const int sound = getSequencerPartParameterRaw(partIndex, technox::PartParameter::soundNumber);
    return soundCatalog.nameFor(bank, sound);
}

int QuasimidiTechnoXAudioProcessor::getCommonControlRaw(
    int performanceIndex, technox::MASSCommonControl control) const noexcept
{
    const auto index = static_cast<std::size_t>(control);
    if (performanceIndex < 0 || performanceIndex >= 50 || index >= 5)
        return -1;
    return commonValues[static_cast<std::size_t>(performanceIndex)][index].load(std::memory_order_acquire);
}

bool QuasimidiTechnoXAudioProcessor::setCommonControlRaw(
    int performanceIndex, technox::MASSCommonControl control, int rawValue) noexcept
{
    const auto index = static_cast<std::size_t>(control);
    constexpr int maxima[5] = {
        3, technox::MASSCommonControlStore::kFXTypeMaximumIndex,
        technox::MASSCommonControlStore::kFXTypeMaximumIndex, 3, 127
    };
    if (performanceIndex < 0 || performanceIndex >= 50 || index >= 5 || rawValue < 0)
        return false;
    if (control == technox::MASSCommonControl::fx1Type ||
        control == technox::MASSCommonControl::fx2Type)
        rawValue = std::min(rawValue, technox::MASSCommonControlStore::kFXTypeMaximumIndex);
    else if (rawValue > maxima[index])
        return false;
    commonValues[static_cast<std::size_t>(performanceIndex)][index].store(rawValue, std::memory_order_release);
    if (performanceIndex == getCurrentProgram()) {
        massEngine.setCommonControl(control, rawValue);
        constexpr std::array<int, 5> payloadOffsets{{0x01, 0x2A, 0x32, 0x3C, 0x3D}};
        massEngine.setPerformanceCommonByte(payloadOffsets[index], rawValue);
    }
    return true;
}

int QuasimidiTechnoXAudioProcessor::getPartMidiChannel(int partIndex) const noexcept
{
    if (partIndex < 0 || partIndex >= static_cast<int>(partMidiChannels.size()))
        return 0;
    return partMidiChannels[static_cast<std::size_t>(partIndex)].load(std::memory_order_acquire);
}

bool QuasimidiTechnoXAudioProcessor::setPartMidiChannel(int partIndex, int midiChannel) noexcept
{
    if (partIndex < 0 || partIndex >= static_cast<int>(partMidiChannels.size()) ||
        midiChannel < 1 || midiChannel > 16)
        return false;
    for (int other = 0; other < static_cast<int>(partMidiChannels.size()); ++other)
        if (other != partIndex && getPartMidiChannel(other) == midiChannel)
            return false;
    partMidiChannels[static_cast<std::size_t>(partIndex)].store(midiChannel, std::memory_order_release);
    return true;
}

MidiRoutingMode QuasimidiTechnoXAudioProcessor::getMidiRoutingMode() const noexcept
{
    return midiRoutingMode.load(std::memory_order_acquire) == 1
        ? MidiRoutingMode::partChannels : MidiRoutingMode::performanceOmni;
}

void QuasimidiTechnoXAudioProcessor::setMidiRoutingMode(MidiRoutingMode mode) noexcept
{
    midiRoutingMode.store(static_cast<int>(mode), std::memory_order_release);
    if (mode == MidiRoutingMode::performanceOmni)
        pendingPerformanceSync.store(true, std::memory_order_release);
    else
        pendingSequencerSync.store(true, std::memory_order_release);
}

bool QuasimidiTechnoXAudioProcessor::isPerformancePartActive(int partIndex) const noexcept
{
    if (partIndex < 0 || partIndex >= 4)
        return false;
    const int performanceIndex = static_cast<int>(performanceBank.selectedIndex());
    const int mode = getCommonControlRaw(performanceIndex, technox::MASSCommonControl::performanceMode);
    if (mode < 0 || mode > 3 || partIndex > mode)
        return false;
    const int trackMode = getPartParameterRaw(performanceIndex, partIndex, technox::PartParameter::trackMode);
    return technox::isPerformanceLayerActive(mode, partIndex, trackMode);
}

int QuasimidiTechnoXAudioProcessor::partSlotForMidiChannel(int channel) const noexcept
{
    technox::SequencerMidiChannelMap channels{};
    for (std::size_t part = 0; part < channels.size(); ++part)
        channels[part] = getPartMidiChannel(static_cast<int>(part));
    return technox::sequencerPartIndexForMidiChannel(channels, channel);
}

bool QuasimidiTechnoXAudioProcessor::getEditedPartSysEx(
    int performanceIndex, int partIndex, std::vector<std::uint8_t>& destination) const
{
    const auto* performance = performanceBank.at(performanceIndex < 0 ? 50 : static_cast<std::size_t>(performanceIndex));
    if (performance == nullptr || partIndex < 0 || partIndex >= 4)
        return false;
    auto model = performance->makePartEditModel(static_cast<std::size_t>(partIndex));
    if (!model.isLoaded())
        return false;
    for (std::size_t parameter = 0; parameter < 24; ++parameter) {
        const int value = getPartParameterRaw(performanceIndex, partIndex,
            static_cast<technox::PartParameter>(parameter));
        if (value < 0 || !model.setRawValue(parameter, static_cast<std::uint8_t>(value)))
            return false;
    }
    destination = model.editedSysEx();
    return true;
}

juce::String QuasimidiTechnoXAudioProcessor::getCurrentPartSoundName(int partIndex) const
{
    const int performance = static_cast<int>(performanceBank.selectedIndex());
    const int bank = getPartParameterRaw(performance, partIndex, technox::PartParameter::bankNumber);
    const int sound = getPartParameterRaw(performance, partIndex, technox::PartParameter::soundNumber);
    return soundCatalog.nameFor(bank, sound);
}

juce::String QuasimidiTechnoXAudioProcessor::getCurrentPartResourceSummary(int partIndex) const
{
    if (partIndex < 0 || partIndex >= 4)
        return "Part unavailable";

    const int performance = static_cast<int>(performanceBank.selectedIndex());
    const int bank = getPartParameterRaw(performance, partIndex, technox::PartParameter::bankNumber);
    const int sound = getPartParameterRaw(performance, partIndex, technox::PartParameter::soundNumber);
    const auto index = static_cast<std::size_t>(partIndex);
    if (bank != resolvedResourceBanks[index] || sound != resolvedResourcePrograms[index]) {
        technox::MASSResolvedProgramResource resolved{};
        resolvedResourceValid[index] = technox::MASSResourceProgramResolver::resolve(
            resourceROM, bank, sound, resolved);
        resolvedResourceBanks[index] = bank;
        resolvedResourcePrograms[index] = sound;
        if (resolvedResourceValid[index])
            resolvedResources[index] = std::move(resolved);
    }

    if (!resolvedResourceValid[index])
        return resourceROM.isLoaded() ? "IC51 resource unavailable" : "IC51 ROM not embedded";

    const auto& resource = resolvedResources[index];
    return juce::String::formatted("IC51 %04X  STREAM %04X  %d CMD",
        static_cast<int>(resource.descriptorAddress),
        static_cast<int>(resource.descriptor.commandStreamPointer),
        static_cast<int>(resource.stream.commands.size()));
}

juce::AudioProcessorEditor* QuasimidiTechnoXAudioProcessor::createEditor()
{
    return new QuasimidiTechnoXAudioProcessorEditor(*this);
}

void QuasimidiTechnoXAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::MemoryOutputStream stream(destData, false);
    stream.writeInt(kStateMagicV6);
    stream.writeInt(getCurrentProgram());
    for (const auto& performance : partValues)
        for (const auto& part : performance)
            for (const auto& parameter : part)
                stream.writeByte(static_cast<char>(parameter.load(std::memory_order_acquire)));
    for (const auto& performance : commonValues)
        for (const auto& value : performance)
            stream.writeByte(static_cast<char>(value.load(std::memory_order_acquire)));
    for (const auto& channel : partMidiChannels)
        stream.writeByte(static_cast<char>(channel.load(std::memory_order_acquire)));
    stream.writeByte(static_cast<char>(static_cast<int>(getMidiRoutingMode())));
    for (const auto& part : sequencerPartValues)
        for (const auto& parameter : part)
            stream.writeByte(static_cast<char>(parameter.load(std::memory_order_acquire)));
    stream.writeByte(static_cast<char>(getSequencerDrumSet()));
}

void QuasimidiTechnoXAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes < 8)
        return;
    juce::MemoryInputStream stream(data, static_cast<size_t>(sizeInBytes), false);
    const int magic = stream.readInt();
    const int program = stream.readInt();
    if (magic == kStateMagicV1) {
        setCurrentProgram(program);
        return;
    }
    if (magic != kStateMagicV2 && magic != kStateMagicV3 &&
        magic != kStateMagicV4 && magic != kStateMagicV5 &&
        magic != kStateMagicV6)
        return;
    const int requiredBytes = magic == kStateMagicV2 ? kPartStateBytesV2
        : (magic == kStateMagicV3 ? kPartStateBytesV3
        : (magic == kStateMagicV4 ? kPartStateBytesV4
        : (magic == kStateMagicV5 ? kPartStateBytesV5 : kPartStateBytesV6)));
    if (sizeInBytes < 8 + requiredBytes)
        return;

    for (std::size_t performance = 0; performance < partValues.size(); ++performance)
        for (std::size_t part = 0; part < partValues[performance].size(); ++part)
            for (std::size_t parameter = 0; parameter < partValues[performance][part].size(); ++parameter) {
                const int value = static_cast<unsigned char>(stream.readByte());
                const auto maximum = technox::kPartParameterDescriptors[parameter].maximum;
                partValues[performance][part][parameter].store(
                    juce::jlimit(0, static_cast<int>(maximum), value), std::memory_order_release);
            }

    if (magic == kStateMagicV4 || magic == kStateMagicV5 ||
        magic == kStateMagicV6) {
        constexpr int maxima[5] = {
            3, technox::MASSCommonControlStore::kFXTypeMaximumIndex,
            technox::MASSCommonControlStore::kFXTypeMaximumIndex, 3, 127
        };
        for (std::size_t performance = 0; performance < commonValues.size(); ++performance)
            for (std::size_t control = 0; control < 5; ++control) {
                const int value = static_cast<unsigned char>(stream.readByte());
                commonValues[performance][control].store(
                    value == 0xff ? -1 : juce::jlimit(0, maxima[control], value),
                    std::memory_order_release);
            }
    } else if (magic == kStateMagicV3) {
        initialiseCommonControlsFromBank();
        constexpr int oldMaxima[4] = {
            technox::MASSCommonControlStore::kFXTypeMaximumIndex,
            technox::MASSCommonControlStore::kFXTypeMaximumIndex, 3, 127
        };
        for (std::size_t performance = 0; performance < commonValues.size(); ++performance)
            for (std::size_t control = 0; control < 4; ++control) {
                const int value = static_cast<unsigned char>(stream.readByte());
                commonValues[performance][control + 1].store(
                    value == 0xff ? -1 : juce::jlimit(0, oldMaxima[control], value),
                    std::memory_order_release);
            }
    } else {
        initialiseCommonControlsFromBank();
    }

    // V1–V4 stored four channels for the old four-slot editor. V5 stores
    // all 16 Sequencer-Multi channel assignments. Read the old fields to keep
    // stream alignment, but only migrate them to Parts 13–16 when they form a
    // valid, unique map that does not collide with the default Part 1–12 map.
    if (magic == kStateMagicV5 || magic == kStateMagicV6) {
        technox::SequencerMidiChannelMap restoredChannels{};
        for (auto& value : restoredChannels)
            value = static_cast<unsigned char>(stream.readByte());
        if (technox::isValidSequencerMidiChannelMap(restoredChannels)) {
            for (std::size_t channelIndex = 0; channelIndex < restoredChannels.size(); ++channelIndex)
                partMidiChannels[channelIndex].store(
                    restoredChannels[channelIndex], std::memory_order_release);
        } else {
            for (std::size_t part = 0; part < partMidiChannels.size(); ++part)
                partMidiChannels[part].store(static_cast<int>(part + 1), std::memory_order_release);
        }
    } else {
        std::array<int, 4> legacyChannels{};
        for (auto& value : legacyChannels)
            value = static_cast<unsigned char>(stream.readByte());

        const auto migratedChannels =
            technox::migrateLegacyPerformancePartChannels(legacyChannels);
        for (std::size_t part = 0; part < migratedChannels.size(); ++part)
            partMidiChannels[part].store(
                migratedChannels[part], std::memory_order_release);
    }
    if (magic == kStateMagicV4 || magic == kStateMagicV5 ||
        magic == kStateMagicV6) {
        const int mode = static_cast<unsigned char>(stream.readByte());
        midiRoutingMode.store(mode == 1 ? 1 : 0, std::memory_order_release);
    } else {
        midiRoutingMode.store(static_cast<int>(MidiRoutingMode::performanceOmni), std::memory_order_release);
    }

    if (magic == kStateMagicV5 || magic == kStateMagicV6) {
        for (std::size_t partIndex = 0; partIndex < sequencerPartValues.size(); ++partIndex)
            for (std::size_t parameter = 0;
                 parameter < sequencerPartValues[partIndex].size(); ++parameter) {
                const int value = static_cast<unsigned char>(stream.readByte());
                const auto maximum = technox::kPartParameterDescriptors[parameter].maximum;
                sequencerPartValues[partIndex][parameter].store(
                    juce::jlimit(0, static_cast<int>(maximum), value), std::memory_order_release);
            }

        if (magic == kStateMagicV5) {
            // V5 stored the kit in Part 10's Sound Number. Migrate it to the
            // dedicated Drum Set state introduced in V6.
            const int legacyKit = sequencerPartValues[9]
                [static_cast<std::size_t>(technox::PartParameter::soundNumber)]
                    .load(std::memory_order_acquire);
            sequencerDrumSet.store(juce::jlimit(0, 7, legacyKit), std::memory_order_release);
            sequencerPartValues[9]
                [static_cast<std::size_t>(technox::PartParameter::soundNumber)]
                    .store(0, std::memory_order_release);
        } else {
            const int restoredDrumSet = static_cast<unsigned char>(stream.readByte());
            sequencerDrumSet.store(juce::jlimit(0, 7, restoredDrumSet),
                                   std::memory_order_release);
        }
    } else {
        initialiseSequencerPartStates();
        sequencerDrumSet.store(0, std::memory_order_release);
    }
    pendingSequencerDrumSet.store(-1, std::memory_order_release);

    setCurrentProgram(program);
    if (getMidiRoutingMode() == MidiRoutingMode::performanceOmni) {
        pendingPerformanceSync.store(true, std::memory_order_release);
        pendingSequencerSync.store(false, std::memory_order_release);
    } else {
        pendingPerformanceSync.store(false, std::memory_order_release);
        pendingSequencerSync.store(true, std::memory_order_release);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new QuasimidiTechnoXAudioProcessor();
}
