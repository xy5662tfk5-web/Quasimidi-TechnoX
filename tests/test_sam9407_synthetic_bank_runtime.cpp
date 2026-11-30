#include "../Source/SAM9407VoiceBackend.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace technox;

namespace {

bool readFile(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input.good())
        return false;
    bytes.assign(std::istreambuf_iterator<char>(input),
                 std::istreambuf_iterator<char>());
    return input.good() || input.eof();
}

std::string readText(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input.good())
        return {};
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

bool jsonInteger(const std::string& object, const char* key,
                 std::int64_t& value) {
    const std::string token = std::string("\"") + key + "\"";
    const auto keyPosition = object.find(token);
    if (keyPosition == std::string::npos)
        return false;
    const auto colon = object.find(':', keyPosition + token.size());
    if (colon == std::string::npos)
        return false;
    auto number = colon + 1u;
    while (number < object.size() &&
           (object[number] == ' ' || object[number] == '\n' ||
            object[number] == '\r' || object[number] == '\t'))
        ++number;
    if (number == object.size())
        return false;
    char* end = nullptr;
    const auto parsed = std::strtoll(object.c_str() + number, &end, 10);
    if (end == object.c_str() + number)
        return false;
    value = static_cast<std::int64_t>(parsed);
    return true;
}

bool jsonString(const std::string& object, const char* key,
                std::string& value) {
    const std::string token = std::string("\"") + key + "\"";
    const auto keyPosition = object.find(token);
    if (keyPosition == std::string::npos)
        return false;
    const auto colon = object.find(':', keyPosition + token.size());
    if (colon == std::string::npos)
        return false;
    const auto quote = object.find('"', colon + 1u);
    if (quote == std::string::npos)
        return false;
    const auto end = object.find('"', quote + 1u);
    if (end == std::string::npos)
        return false;
    value = object.substr(quote + 1u, end - quote - 1u);
    return true;
}

bool parseEntry(const std::string& object, SAM9407SampleMapEntry& entry) {
    std::int64_t bank = 0, program = 0, layer = 0;
    std::int64_t keyLow = 0, keyHigh = 127, velocityLow = 0, velocityHigh = 127;
    std::int64_t start = 0, end = 0, loopStart = 0, loopEnd = 0;
    std::int64_t sampleRate = 0, rootNote = 60, tuneCents = 0, gain = 127, pan = 64;
    if (!jsonInteger(object, "bank", bank) ||
        !jsonInteger(object, "program", program) ||
        !jsonInteger(object, "start_word", start) ||
        !jsonInteger(object, "end_word", end) ||
        !jsonInteger(object, "sample_rate", sampleRate) ||
        !jsonInteger(object, "root_note", rootNote) ||
        !jsonInteger(object, "tune_cents", tuneCents) ||
        !jsonInteger(object, "gain", gain) ||
        !jsonInteger(object, "pan", pan) ||
        !jsonInteger(object, "loop_start_word", loopStart) ||
        !jsonInteger(object, "loop_end_word", loopEnd) ||
        !jsonInteger(object, "key_low", keyLow) ||
        !jsonInteger(object, "key_high", keyHigh) ||
        !jsonInteger(object, "velocity_low", velocityLow) ||
        !jsonInteger(object, "velocity_high", velocityHigh) ||
        !jsonInteger(object, "layer", layer))
        return false;
    if (bank < 0 || bank > 255 || program < 0 || program > 255 ||
        start < 0 || end < 0 || sampleRate < 0 ||
        rootNote < 0 || rootNote > 127 || tuneCents < -1200 || tuneCents > 1200 ||
        gain < 0 || gain > 127 || pan < 0 || pan > 127 ||
        layer < 0 || layer >= static_cast<std::int64_t>(
            SAM9407VoiceBackend::kMaximumLayersPerVoice))
        return false;

    std::string byteOrder, loopMode;
    if (!jsonString(object, "byte_order", byteOrder) ||
        !jsonString(object, "loop_mode", loopMode))
        return false;

    entry.bank = static_cast<std::uint8_t>(bank);
    entry.program = static_cast<std::uint8_t>(program);
    entry.layer = static_cast<std::uint8_t>(layer);
    entry.startWord = static_cast<std::uint32_t>(start);
    entry.endWord = static_cast<std::uint32_t>(end);
    entry.loopStartWord = static_cast<std::uint32_t>(loopStart);
    entry.loopEndWord = static_cast<std::uint32_t>(loopEnd);
    entry.sampleRate = static_cast<std::uint32_t>(sampleRate);
    entry.rootNote = static_cast<std::uint8_t>(rootNote);
    entry.tuneCents = static_cast<std::int16_t>(tuneCents);
    entry.gain = static_cast<std::uint8_t>(gain);
    entry.pan = static_cast<std::uint8_t>(pan);
    entry.keyLow = static_cast<std::uint8_t>(keyLow);
    entry.keyHigh = static_cast<std::uint8_t>(keyHigh);
    entry.velocityLow = static_cast<std::uint8_t>(velocityLow);
    entry.velocityHigh = static_cast<std::uint8_t>(velocityHigh);

    if (byteOrder == "little_endian")
        entry.byteOrder = SAM9407SampleByteOrder::littleEndian;
    else if (byteOrder == "big_endian")
        entry.byteOrder = SAM9407SampleByteOrder::bigEndian;
    else
        return false;

    if (loopMode == "one_shot")
        entry.loopMode = SAM9407LoopMode::oneShot;
    else if (loopMode == "forward")
        entry.loopMode = SAM9407LoopMode::forward;
    else if (loopMode == "alternating")
        entry.loopMode = SAM9407LoopMode::alternating;
    else
        return false;
    return true;
}

std::vector<SAM9407SampleMapEntry> readEntries(const std::string& json) {
    std::vector<SAM9407SampleMapEntry> entries;
    const auto arrayKey = json.find("\"entries\"");
    assert(arrayKey != std::string::npos);
    const auto arrayStart = json.find('[', arrayKey);
    assert(arrayStart != std::string::npos);
    auto cursor = arrayStart + 1u;
    for (;;) {
        const auto objectStart = json.find('{', cursor);
        if (objectStart == std::string::npos)
            break;
        const auto objectEnd = json.find('}', objectStart + 1u);
        assert(objectEnd != std::string::npos);
        const auto object = json.substr(objectStart, objectEnd - objectStart + 1u);
        SAM9407SampleMapEntry entry{};
        assert(parseEntry(object, entry));
        entries.push_back(entry);
        cursor = objectEnd + 1u;
        const auto arrayEnd = json.find(']', cursor);
        const auto nextObject = json.find('{', cursor);
        if (arrayEnd != std::string::npos &&
            (nextObject == std::string::npos || nextObject > arrayEnd))
            break;
    }
    return entries;
}

std::uint64_t renderedSignature(const std::array<float, 256>& left,
                                const std::array<float, 256>& right,
                                double& energy) {
    std::uint64_t hash = 1469598103934665603ull;
    energy = 0.0;
    const auto addByte = [&hash](std::uint8_t byte) {
        hash ^= byte;
        hash *= 1099511628211ull;
    };
    for (std::size_t i = 0; i < left.size(); ++i) {
        assert(std::isfinite(left[i]) && std::isfinite(right[i]));
        energy += std::abs(static_cast<double>(left[i])) +
                  std::abs(static_cast<double>(right[i]));
        std::uint32_t l = 0, r = 0;
        std::memcpy(&l, &left[i], sizeof(l));
        std::memcpy(&r, &right[i], sizeof(r));
        for (unsigned shift = 0; shift < 32; shift += 8) {
            addByte(static_cast<std::uint8_t>(l >> shift));
            addByte(static_cast<std::uint8_t>(r >> shift));
        }
    }
    return hash;
}

} // namespace

int main(int argc, char** argv) {
    assert(argc == 3);
    std::vector<std::uint8_t> waveform;
    assert(readFile(argv[1], waveform));
    assert(!waveform.empty() && (waveform.size() & 1u) == 0u);

    const auto mapText = readText(argv[2]);
    assert(!mapText.empty());
    assert(mapText.find("\"format\": \"technox-sam9407-map-v1\"") != std::string::npos);
    assert(mapText.find("\"kind\": \"synthetic-placeholder-not-rom\"") != std::string::npos);

    const auto entries = readEntries(mapText);
    assert(entries.size() == 76u);

    MASSWaveformMemoryView waveformView;
    assert(waveformView.attach(waveform.data(), waveform.size()));

    SAM9407VoiceBackend backend;
    std::set<std::pair<unsigned, unsigned>> bankPrograms;
    for (const auto& entry : entries) {
        assert(bankPrograms.insert({entry.bank, entry.program}).second);
        assert(backend.addSampleMapping(entry));
    }
    assert(backend.sampleMappingCount() == 76u);
    assert(backend.sampleMappingsFitMemory(waveformView));
    backend.setWaveformMemoryView(&waveformView);
    backend.prepare(22050.0, 256);

    MASSPartParameterStore parts;
    assert(parts.set(0, PartParameter::level, 127));
    MASSModulationSourceStore sources;
    MASSPartRuntimeControlStore runtimeControls;
    MASSCommonControlStore commonControls;
    MASSPerformanceImageStore performanceImage;
    MASSDrumParameterStore drumParameters;
    ModulationMatrix modulation;

    std::set<std::uint64_t> renderedSignatures;
    for (const auto& entry : entries) {
        VoiceManager voices;
        const int voiceIndex = voices.noteOn(
            0u, 1u, 60u, 100u, 0, entry.bank, entry.program, 0xffu);
        assert(voiceIndex == 0);
        backend.noteOn(voiceIndex, voices.voices()[0]);
        assert(!backend.isVoiceFinished(voiceIndex));

        std::array<float, 256> left{};
        std::array<float, 256> right{};
        float* channels[] = {left.data(), right.data()};
        backend.render(channels, 2, static_cast<int>(left.size()), voices,
                       modulation, parts, sources, runtimeControls,
                       commonControls, performanceImage, drumParameters);
        double energy = 0.0;
        const auto signature = renderedSignature(left, right, energy);
        assert(energy > 0.01);
        assert(renderedSignatures.insert(signature).second);
    }

    assert(renderedSignatures.size() == 76u);
    std::cout << "Rendered " << entries.size()
              << " factory-used Bank/Program samples; "
              << renderedSignatures.size()
              << " unique output signatures, all voices resolved.\n";
    return 0;
}
