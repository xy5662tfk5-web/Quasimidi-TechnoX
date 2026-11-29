# Quasimidi TechnoX Lab

A JUCE-based Intel-Mac-oriented reconstruction and reverse-engineering project for the Quasimidi TechnoX. The project builds Audio Unit, VST3 and Standalone formats.

## Implemented and regression-tested

- Original 1200 × 112 SVG front-panel artwork, basic interactive control zones and an LCD-style editor display.
- JUCE 8.0.13 CMake project; Intel x86_64 macOS target with a 10.15 deployment minimum.
- MCS-51/Intel 8032 execution core, timers, MC6850-compatible ACIA MIDI receive path and the TechnoX IC4 v1.05 firmware bus model.
- IC4 ROM address descrambling, IC51 two-bank selection, the firmware-derived resource pointer/descriptor tables and command-stream decoding.
- Factory MIDI/SysEx parsing, 50 factory Performances, lossless 169-byte Performance images and the mapping of the four stored Performance Parts to runtime Parts 13–16.
- Startup decoding of all 512 bank/program resource entries, retaining both firmware-confirmed interpreter flag variants.
- Separate 21-entry FX1 and FX2 directories and their two IC51 upload-stream formats, predecoded for both IC51 banks.
- Byte-exact reconstruction of the 16-KiB C000–FFFF memory image produced by the IC4/IC51 startup transfer.
- Firmware arithmetic models for the recovered lookup tables, 0x1848 fixed-point helper, 0x1EDD parameter path and subsequent slot/modulation coefficient stages.
- A 21-slot voice manager, 16-Part parameter state, Performance/Common and drum stores, MIDI CC/RPN/NRPN routing, and a modulation-matrix framework.
- An interchangeable `IMASSVoiceBackend` interface with the SAM9407-oriented `SAM9407VoiceBackend` selected by the plugin processor. It supports mapped 16-bit sample playback, independent sample layers, key/velocity zones, pitch stepping, interpolation and one-shot/forward/alternating loops through a 25-bit word-address memory bus. This is a candidate playback model, not a confirmed TechnoX chip implementation.

The firmware/MIDI regression now also isolates Note On, Note Off, velocity changes, IC51-to-FF10 resource transfers and the four-byte command traffic at XDATA 0x8000–0x8003. See the current verified checkpoint in [`research/ORIGINAL_AUDIO_ENGINE_STATUS.md`](research/ORIGINAL_AUDIO_ENGINE_STATUS.md).

## What is not yet implemented

**The original TechnoX audio engine is not complete.** The plugin now selects a SAM9407-oriented sample backend, but SAM9407 remains an unverified hardware candidate. The backend produces audio only when both a waveform-memory image and a matching explicit bank/program sample map are loaded; no factory TechnoX waveform image or factory sample map is currently bundled. The external sound processor behind IC4's command interface is unconfirmed, and IC51 resource commands are not yet decoded into waveform addresses. The authentic sample codec/address map, original voice algorithms, exact filter/envelope behaviour and original FX DSP remain open.

The reconstructed 16-KiB C000–FFFF startup image is verified memory plumbing; it must not be mistaken for a complete PCM/sample library. Two contemporary trade sources (*Sound On Sound*, January 1995 and *The Mix*, April 1995) report an approximately 6 MB sample ROM/memory, while later online listings say 64 MB. The exact fitted capacity, chip layout and complete waveform dump remain unverified. SAM9407 remains an unverified candidate, not a confirmed chip identification.

## Build on Intel macOS

Install Xcode Command Line Tools and CMake, then run:

```bash
cmake -S . -B build -DCMAKE_OSX_ARCHITECTURES=x86_64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

CMake fetches JUCE 8.0.13. The project declares AU, VST3 and Standalone formats and targets macOS 10.15 or later.

## Regression tests

The dependency-free C++17 test targets cover the MCS-51 core, TechnoX 8032 bus/firmware integration, firmware transactions, M.A.S.S. resource ROM parsing, MIDI control routing, Part editing, Performance layers and the generic audio backend. Python tests cover MIDI/SysEx parsing, ROM/disassembly analysis and bounded-memory waveform-dump integrity inspection. C++ tests cover the raw waveform-memory view and backend hand-off.

## Project map

- `assets/technox_front_panel.svg` — supplied front-panel artwork.
- `Source/PluginProcessor.*` — JUCE processor and engine/resource wiring.
- `Source/PluginEditor.*` — front-panel UI and LCD-style display.
- `Source/TechnoX8032Machine.h` and `Source/MCS51Core.h` — firmware execution and bus model.
- `Source/MASSResourceROM.h` — IC51 directories, descriptors, streams and arithmetic/resource models.
- `Source/MASSAudioEngine.h`, `Source/MASSVoiceManager.h`, `Source/SAM9407VoiceBackend.h` and `Source/SAM9407ExternalMemoryBus.h` — audio framework and candidate sample-playback backend. `BasicMASSVoiceBackend.h` remains a diagnostic test oscillator.
- `Source/MASSWaveformMemoryView.h` — immutable bounds-checked view for a separately acquired raw waveform-memory image; `PluginProcessor` can map a dump read-only, without assuming codec or sample semantics.
- `Source/SAM9407VoiceBackend.h` — candidate 16-bit sample renderer with four independent layers per voice, per-layer key/velocity zones and waveform-image bounds validation; these external-map regions are not decoded factory IC51 zones.
- `tools/build_sam9407_sample_bank.py --manifest` — import external WAV references using key/velocity regions and up to four independent layers; not a factory ROM decoder.
- `research/ORIGINAL_AUDIO_ENGINE_STATUS.md` — verified progress, evidence boundaries and next reverse-engineering steps.
- `research/FINALIZATION_PLAN.md` — short path to one verified waveform, the original voice renderer and Intel release validation.
- `docs/research/SAM9407_ARCHITECTURE_AND_TECHNOX_BRIDGE.md` — SAM9407 candidate architecture, separate host/sample-memory domains and evidence required before identifying the fitted chip.
- `docs/research/WAVEFORM_MEMORY_ACQUISITION.md` — acquisition and hash-validation requirements for the missing waveform bank (contemporary sources say 6 MB; later listings conflict).
- `tools/inspect_technox_waveform_dump.py` — bounded-memory size/CRC32/SHA-256 and byte-distribution inspection; deliberately does not guess PCM format.
- `Source/MASSFirmwareResourceCommandPlanner.h` — recovered IC51 command-to-packet dispatch, with explicit unresolved pitch/conditional states.
- `Source/MASSFirmwarePitchParameterExecution.h` — snapshot-driven group-08 / 1C61 lookup and accumulator projection.
- `Source/MASSFirmwarePitchSlotCorrectionProjection.h` — 1E4B slot guard/writeback projection.
- `Source/MASSFirmwarePitchInterpolationPacketProjection.h` — 09B9 interpolation through 0A4F and the 0DB7 packet formatter.
