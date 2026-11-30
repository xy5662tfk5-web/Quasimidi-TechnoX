# TechnoX original sound-core master checklist

Branch: `research/original-technox-audio-engine`
Purpose: one authoritative work queue for the original-audio reconstruction. This file separates proven firmware facts, unresolved hardware facts, implementation work, and validation. Update this checklist when a milestone is completed; do not reopen a completed item unless new evidence contradicts it.

**Current finishing mode:** prioritize one verified waveform, the first resource-backed voice, and Intel release validation. Freeze address-by-address research unless it directly blocks one of those results. The short ordered path and completion gates are in [`research/FINALIZATION_PLAN.md`](FINALIZATION_PLAN.md); the detailed open probes below remain reference material, not a reason to keep expanding scope.

## Ground rules

1. The target is the original TechnoX sound path, not a sound-alike.
2. Keep the working 8032/MCS-51 + MIDI + Part/Performance architecture intact.
3. Do not change the front-panel UI while working on the sound core.
4. Never assign DSP-register, sample, pitch, loop, envelope, filter, or FX meanings from packet patterns alone. Require a repeatable differential trace, ROM evidence, board documentation, or a hardware capture.
5. Keep the generic oscillator explicitly labelled as a test backend until a resource-backed original path replaces it.
6. Keep ROM parsing, catalog construction, and allocations off the audio callback.
7. Every new conclusion must include the ROM address/call path, test stimulus, captured bytes/registers, and a regression test or an explicit reason it cannot yet be tested.

## Verified foundation — do not duplicate

- IC4 v1.05 ROM audit and address descrambling are implemented; recorded MAME CRC32 values: IC4 `4d393cd9`, IC51 `d669570e`.
- Intel 8032/MCS-51 execution, timers, ACIA MIDI receive, IC4 bus integration, and two-bank IC51 access are implemented and regression-tested.
- Factory MIDI/SysEx parsing, 50 factory Performances, lossless 169-byte Performance images, four runtime Parts 13–16, and 512 bank/program resource entries are implemented.
- 21-slot voice manager, 16-Part state, MIDI CC/RPN/NRPN routing, Performance/Common and drum stores, and modulation framework exist.
- IC51 descriptor/resource command-stream decoding and both firmware flag variants are predecoded for all 512 programs.
- FX1 and FX2 have separate 21-entry directories, separate IC51 stream parsers, and 84 immutable upload plans across both banks.
- The IC4 bank-0 bulk transfer is reproduced byte-for-byte: IC51 source `0x3C64`, length `0x354F`, address mapping from IC4 `0xADDD`, final destination `0xF5B2`; the 16-KiB C000–FFFF startup image is plumbing, not decoded PCM.
- Per-voice bank/program identity and immutable program/FX/upload-plan catalogs reach the backend without parsing or allocation in the render callback.
- Firmware traces cover Note On/Off, velocity-sensitive command bytes, two-Part event expansion, IC51 nested-record copying, pitch interpolation operands, SoundHost writes/reads, and FF10 resource uploads.
- The 8032 firmware is emulated; the external sound processor and its original audio algorithms are not.
- DREAM SAM9407 is an unverified candidate for the TechnoX synthesis path. Public application references name TechnoX/Quasar/Raven, but only a readable board marking and pin-level connection can confirm the fitted device.
- ADSP-2105 is a separate candidate for FX1/FX2 based on Quasimidi-family reports; its presence and exact connection in this TechnoX unit are not yet physically confirmed.

## Current implementation truth

The external synthesis candidate under comparison is **DREAM SAM9407**; the separate FX candidate is **ADSP-2105**. Neither device is confirmed on the TechnoX board. Do not bind the emulator to either chip until board markings or a hardware capture establish the actual parts and bus mapping.

The IC4-to-M.A.S.S. software transport bridge is now validated as byte- and context-exact for complete four-byte transactions. Its semantic mapping to a physically confirmed sound device remains absent. The following are still absent: a decoded full waveform store, original factory-sample playback, proven original voice/filter/envelope behavior, and the separate original FX DSP implementation. `BasicMASSVoiceBackend` remains a generic diagnostic oscillator. Do not describe the plugin as an authentic-sounding TechnoX emulator until these components are implemented and compared with hardware/reference audio.

## Remaining work — ordered by dependency

- [x] Add a bounded-memory integrity inspector for candidate external waveform dumps (size, CRC32, SHA-256 and byte histogram) plus four standalone Python tests; register the tests with CTest. This validates acquired bytes only and deliberately does not decode PCM.
- [x] Add a non-owning immutable `MASSWaveformMemoryView`; route it through `MASSAudioEngine` to the active `IMASSVoiceBackend`, preserve it across backend replacement, and test bounds/span/detach/hand-off. The current oscillator deliberately does not render from this raw view.
- [x] Add a processor-level read-only `juce::MemoryMappedFile` loader/unloader for an externally acquired waveform image. The mapping lifetime is owned by the processor and changes are documented as stopped-audio-only; no sample decode or audio rendering is claimed.
- [x] Identify an external reference source of 94 drum hits explicitly recorded from a physical TechnoX (24-bit/44.1 kHz stereo). Track it as audition/comparison material only; it is not a ROM image, waveform address map or licensed project asset by default.

### A. Finish the firmware-to-command data path

Status: **in progress / partial evidence**

- [ ] Decode the complete `0x09DA–0x0A55` fixed-point expression into neutral, width-accurate arithmetic stages, including carry, sign, truncation, saturation, and byte order.
- [ ] Run one-variable-at-a-time tests for event-record bytes `+1/+2/+3` and the source coefficient tables `0x28C8/0x2888/0x2898`, including the corresponding Slot-1 pages.
- [ ] Validate the direct/indirect IRAM-write probe added for `RAM[0x36/0x37]` in the isolated `0x044C–0x0550` consumer fixture. It now records address, old/new byte, direct vs `@Ri`, candidate PC/opcode bytes, caller, A/B/PSW/DPTR/R0–R7, P2/P3, machine cycle and shared sequence ID. Existing differentials show dependence on `0x2020+slot` and `0x2B61+slot`; the exact writer branch and complete producer chain remain open until the trace is checked by CI and the emitted opcodes are reviewed.
- [x] Compose group-08 pitch command decoding through the 1C61 lookup/accumulator projection, while requiring explicit snapshots for XDATA `0x2067`, the 1D2F address inputs and the direct-RAM bypass. The real factory stream runtime test executes a group-08 record; the still-unknown snapshot producers are not guessed.
- [x] Add the 1E4B slot-correction projection with explicit guard/register snapshots and a diagnostic comparison against the earlier 1C61 accumulator. The Note 66 downstream vector `D5:1F:A2` remains distinct from the pre-correction `D5:1E:02`; the R3 delta's producer remains open.
- [x] Compose the 09B9 interpolation arithmetic through the 0A4F register tuple and 0DB7 packet/mask/phase result. The Note 65 and Note 72 captured vectors are regression-tested; this does not imply a SAM9407 register map.
- [x] Close the real Note 72 1C61 MOVC inputs: normalize R7 to `75`, use base DPTR `3903`, fetch at `3978`, verify ROM bytes `53/99/01`, and capture the actual pre-accumulator R2=`80` separately from the IC51 raw R2=`20`. Real-ROM pitch projection and 8032 trace assertions added.
- [x] Replace the Note72 R2 constant with the decoded `0x1D51..0x1D78` producer: derive initial A from R4.5, add `RAM[0x34]`, evaluate 8051 signed OV, and apply the firmware's conditional R7 boundary correction. Test the no-OV Note72 path plus both OV branches.
- [x] Locate the exact seven-byte Note72 group-08 record uniquely in raw IC51 at bank 1 offset `0x160C`; confirm the IC4 typed-record path dispatches to `0x1C61` and reads the same seven bytes. The exact parent descriptor/stream cursor for the Note72 run remains open.
- [x] Review Note 72 real-ROM snapshots at `0x1D2F/0x1D51/0x1D53/0x1D76/0x1D78/0x1D95/0x1D9D/0x1DC8/0x1E04` and XDATA `0x2067`; the 1C61 projection now derives normalized R7, secondary MOVC address, and pre-accumulator R2 from the captured RAM[0x2F]/RAM[0x34] inputs. CI validation passed in run [45874257408](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/45874257408) on code commit `1d645f2` (11/11 CTest plus Python unit tests).
- [x] Trace the velocity-sensitive register path through `0x1848 -> 0x2089–0x208E -> 0x210F/0x211F -> 0x0DB7`: the same-note velocity 100/50 differential pins the two `0x1848` returns, the `SWAP/RR/ANL` projection into R3/R4, and the final packet bytes. The semantic units of the output fields remain unknown; see `docs/research/VELOCITY_TO_COMMAND_BYTE_PATH.md`.
- [x] Trace the producer and consumer of XDATA `0x2018/0x2019`: IC4 `0x02D1` calculates a per-slot indexed curve value and `0x0392` stores high/low bytes at `0x2000+2*slot`; slot `0x0C` therefore uses `0x2018/0x2019`. The Note 72 regression checks the `0x1E4B/0x1E51` read order and `0x1E53/0x1E54` guard. See `docs/research/2026-11-30_IC4_PITCH_GUARD_AND_PACKET_BRANCH.md`.
- [x] Pin the executed `0x2092` branch for the natural Note 72 path: `JNB ACC.2,0x210F` is observed with ACC.2 clear and reaches the short-packet writer. The regression asserts opcode, bit address, accumulator bit and caller context. Validated in Intel CI run [46369759628](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46369759628), commit `1f180f6dbbbc5d2be30623df3fbeadd05349770a`.
- [x] Execute the alternative `0x2092` ACC.2-set path in a controlled real-firmware rerun. The test forces ACC.2 only at the instruction boundary after the original `0x2091` MOVX, verifies fall-through to `0x2095`, observes the `0x20CC–0x210B` writer, and captures 2 ordinary multi-packets (550 total transactions, versus 549 in the natural short-route pass). This is explicitly a synthetic branch-condition intervention, not a claim about naturally observed hardware state. Source commit `5a8ee7295ec75a33c503c675c768aa0afd0e88e4`; corrected type qualification commit `dc35c26c1ec691d83fe9d41b5e5ff0e1ba051be9`; the full CI run is pending. The optional bit-`0x0A` prelude remains untested.
- [ ] Connect event IDs, 12-byte per-event records, nested IC51 descriptors, allocated Part pages, pitch interpolation records, and SoundHost writes into one end-to-end data-flow document.
- [ ] Separate values originating from real factory Performance/MIDI input from synthetic test overrides. Replace overrides with real producers where possible.

Exit condition: a deterministic Note On/Off/velocity/pitch/Part differential produces a fully documented, repeatable firmware data-flow trace up to the external-device boundary.

### B. Identify and model the external sound device

Status: **partially mapped at firmware level; physical device/protocol still unconfirmed**

- [x] Static IC4 provenance: reachable writer at `0x3829` sets IRAM bit `0x1B` iff SFR `0x8E == 1` at the check; `0xAF05` conditionally switches SFR `0x8E` from 1 to 2 for one `MOVX @R0,A), then restores 1.
- [x] Identify P3 control activity: P3.2 is cleared at `0x34EB`, `0xAF1A`, and `0xB34D`, and set at `0xAF73`; P3.1/P3.4/P3.5 are also actively sequenced around external reads. These are firmware-level observations, not confirmed pin functions.
- [x] Decode the host-port helper structure: `0x0DB7` writes R5 selector + R2/R3/R4 payload; `0x0DCE` synchronizes its internal phase bit to R4.7, emits `0x40/0xC0` on offset 3 only when the phase changes, then reads back offsets 1–3 into R2/R3/R4; `0x0E21` is a separate phase-code + selector operation.
- [x] Add P3 write provenance: port writes now retain PC, previous/new latch, changed mask, P2 and SFR `0x8E`; separate P3.2 control writes are retained even when the bit does not change. The real-ROM boot test asserts P3.2 write sites `0xAF1A` and `0xAF73`. Full CTest/unit-test workflow passed 29/29 steps.
- [ ] Establish the external semantics of the phase-triggered offset-2 read. Its return value is discarded by IC4 immediately, so it may be a read-side-effect handshake, but this must be verified rather than labelled ACK.

- [x] Validate the offline merged trace collector and real-ROM fixture. Each retained IC51, host-window, FF10, external-sound-memory, P3 and SFR `0x8E` event carries a machine-wide sequence ID; the merger sorts by `(machineCycle,eventSequence)`, duplicate classifications of one physical write share the same ID, and the real-ROM regression passed in Actions run `45874257408`.
- [x] Add a firmware-side IC51 command-to-packet planner and connect it to the per-voice command cursor. Recovered branches return exact four-byte packet sequences, pass through the `0x0DB7` `R4 & 0xBF` mask, and expose per-packet/final bit-`0x0C` latch state; non-emitting branches preserve the latch. Pitch and context-dependent branches remain explicit. All 512 factory entries are classified under both `firmwareFlag0A` variants; CI validation passed in run `45874257408`.
- [x] Forward complete contiguous IC4 writes to `0x8000–0x8003` as one immutable four-byte transaction into the active M.A.S.S. backend, retaining all four per-byte bus contexts while preserving raw per-register callbacks. Reject non-contiguous partial sequences as packets. The real-ROM warm Note On regression compares all 549 machine-side transactions against backend delivery: exact bytes, return PC, cycle and all per-byte context fields. The five event packets and 544-packet firmware sweep remain semantically opaque. Validated by Intel CI run [46366569489](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46366569489), commit `de7cef449022731d4e00ad6f9592f3270c897748`.
- [x] Exclude the standalone `0x40/0xC0` register-3 phase strobes from completing an incomplete `0,1,2,3` packet. The implementation and regression reject both values after a staged three-byte prefix while retaining raw register-3 write events. Validated in Intel CI run [46369759628](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46369759628), commit `1f180f6dbbbc5d2be30623df3fbeadd05349770a`. The original `0x0DB7` mask `R4 & 0xBF` supports the distinction.
- [ ] Extend the report with focused boot/upload/Note On/Note Off/controller/FX windows and retain explicit labels for synthetic test responses. Same-cycle ordering is now recoverable from shared sequence IDs; the current fixture prints only the latest 256 merged entries.
- [ ] Separate boot/configuration, external-memory load, Note On, Note Off, pitch, controller, and FX traffic using isolated stimuli.
- [ ] Determine the four host-register meanings only from repeatable evidence; retain neutral register names until then.
- [ ] Establish ready/busy/ack behavior, read semantics, control-phase timing, and device selection. The `0x40/0xC0` writes to offset 3 are observed control-phase values, not yet decoded as ACK/BUSY. Current open-bus and synthetic-ready responses are test fixtures, not hardware behavior.
- [ ] Resolve P3.2 polarity/function. The C++ `soundDeviceResetReleased` label is a working compatibility hypothesis only: firmware clears P3.2 for the bulk transfer and memory test, and existing SoundHost contexts include P3.2-low states.
- [ ] Identify the fitted synthesis device from readable TechnoX board markings, schematics or a hardware capture, then map the 8032 host aperture/glue logic to its actual host interface. SAM9407 remains only one candidate until this is proven.
- [x] Add a datasheet-level SAM9407 BOOT-pin bootstrap boundary model: accept 256 already-decoded 16-bit host-burst words into word addresses `0x0100–0x01FF`, then expose external entry `0x0100`. Regression tests cover BOOT-low, the exact 255/256-word boundary, address limits, extra-word rejection and reset. This is isolated from IC4 because the physical host-port/address mapping remains unverified.
- [x] Add a functional SAM9407 external-memory bus abstraction for 25-bit word addressing, S1/S0 cycle classes, PCM-ROM/SRAM/DRAM windows, and 16-bit reads/writes. The resource-backed voice backend now performs sample fetches through the synthesis-access bus class. This is a datasheet-level candidate model, not proof that TechnoX uses SAM9407.
- [x] Validate raw waveform-memory file size before publishing it to the backend: non-empty, even byte count (16-bit words), no more than the 25-bit word bus capacity (64 MiB theoretical maximum). Reject invalid images rather than reporting a successful load while the backend has no readable memory window.
- [x] Record the IC4-loaded 16-KiB XDATA window as a separate resource image: the firmware copies 13,647 bytes from IC51 bank 0 source 0x3C64 through the IC4 0xADDD low-address permutation into 0xC000–0xFFFF, ending at 0xF5B2. The CI artifact is this reconstructed control/resource window, not the multi-megabyte sample waveform store.
- [x] Separate Performance-mode Program Change / Note On / Note Off ACIA stages from Multi-mode resource-load and synthetic-ready voice tests. The current regression logs show zero `0x8000–0x8003` traffic for the isolated Performance-mode events; in the Multi-mode fixture, the first Note On emits 546 transactions and warm Note Ons 549, including a 544-command IC4 configuration sweep. All external ready/status responses remain synthetic and the command meanings are unassigned.
- [ ] Determine the external memory topology and the path to the advertised multi-megabyte waveform store. Do not treat the 128-KiB IC51 dump or the 16-KiB startup image as the complete sample ROM.
- [x] Record the conflicting TechnoX capacity reports: the contemporary April 1995 review states 6 MB, while later product databases state 64 MB. Neither value is treated as confirmed until the fitted memory devices/topology are identified; SAM9407's 64 MB address-space maximum is not proof of installed capacity.

Exit condition: documented host protocol and memory topology with enough evidence to implement a device model without guessed register meanings.

### C. Recover waveform/sample representation

Status: **not implemented**

- [x] Add an evidence-only Dream `.94B` structural inspector and regression tests for PRIO/IMAP/RLOC/PARA/SAMP chunks, size bounds, odd-byte alignment, duplicates, missing chunks and SAMP integrity. It is a third-party format reference only; no TechnoX PCM or program mapping is inferred.
- [ ] Locate or obtain the actual waveform/sample memory dump(s), board memory map, or equivalent verified source.
- [ ] Determine sample encoding/codec, packing, endianness, address units, bank mapping, sample rate/clock, loop start/end, interpolation, and any compression.
- [ ] Decode a small set of known resources first and validate decoded waveform boundaries against hardware or a trusted reference.
- [ ] Map IC51 descriptors/command streams to waveform identifiers and per-voice playback parameters; distinguish descriptor bytes from waveform bytes.
- [ ] Build an offline decoder and golden test vectors before connecting it to real-time playback.

Exit condition: reproducible decoding of real waveform data with validated address/loop/rate metadata.

### D. Implement the original voice engine

Status: **architecture exists; original synthesis absent**

- [ ] Specify the actual voice/slot allocation rules and how the 21 firmware slots relate to sound-device voices.
- [ ] Implement sample address/start/stop, pitch increment, interpolation, loop, per-voice gain, velocity, envelopes, modulation and controller behavior from recovered evidence.
- [ ] Reconstruct original filter and modulation algorithms only when their coefficients, tables, and arithmetic are supported by firmware or hardware evidence.
- [ ] Replace `BasicMASSVoiceBackend` incrementally with a resource-backed backend behind `IMASSVoiceBackend`; retain the test oscillator only for diagnostics.
- [ ] Ensure deterministic rendering, bounded work, no allocation/locks in the audio callback, and correct voice stealing/retrigger behavior.

Exit condition: original sample-backed notes render with matching pitch, velocity, envelope, modulation, and polyphony behavior against a hardware/reference capture.

### E. Implement original FX1/FX2

Status: **resource upload metadata implemented; DSP absent**

- [ ] Trace real Performance/controller producers into the FX event dispatcher and prove how FX1/FX2 values reach the firmware handlers (remove synthetic selector assumptions).
- [ ] Identify the receiving device and determine whether FX streams configure the same processor or a separate DSP.
- [ ] Decode FX1/FX2 parameter streams and map each algorithm's parameters from firmware/UI state to the device.
- [ ] Implement the original algorithms or emulate the confirmed DSP behavior. Do not substitute generic JUCE Reverb/Chorus.
- [ ] Validate all 21 entries per family, including the `no Effect` index, with known reference settings.

Exit condition: FX1 and FX2 produce independently validated original behavior, not merely correct resource uploads.

### F. Integration and release validation

Status: **Intel AU/VST3/Standalone build and current regression workflow validated; authentic engine not release-ready**

- [ ] Add golden tests for decoded waveform data, voice commands, playback timing, envelopes, pitch, modulation and FX.
- [x] Run the full CTest/Python regression suite on the current audio-engine/test sources: Intel workflow 45862138151 completed successfully; CTest 11/11 passed, including waveform-memory view and dump-inspector tests, and the Python job passed.
- [x] Build x86_64 Intel AU, VST3 and Standalone for macOS Monterey-compatible deployment; artifacts verified and uploaded by workflow 45862138151.
- [x] Revalidate the live packet bridge on the current branch: Intel C++ build, full unit-test job, full macOS CTest regression step, Catalina 10.15 deployment-target check, AU/VST3/Standalone packaging and artifact upload all passed in workflow [46366569489](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46366569489), HEAD `de7cef449022731d4e00ad6f9592f3270c897748`.
- [ ] Install/load the AU in Logic on the user's macOS Monterey system and compare real factory sounds against a physical TechnoX/reference captures.
- [ ] Compare controlled notes/Performances against a physical TechnoX or trusted recordings. Record what is and is not matched.
- [ ] Only then mark the sound engine authentic/complete.

## Immediate next sprint

1. Identify the actual waveform-memory ICs, capacity, data width and chip-select routing from a clear TechnoX board photo, readable markings or PCB capture. The contemporary review reports 6 MB while later listings report 64 MB; resolve the discrepancy from fitted memory chips and board routing before setting a physical capacity.
2. Obtain a verified waveform-memory dump or capture the physical memory contents. The public MAME TechnoX set contains only IC4 and IC51 control ROM images, not the multi-megabyte sample store.
3. Confirm or reject the SAM9407 candidate from the fitted chip marking and bus wiring; keep the new 25-bit/S1-S0 memory model isolated until this is proven.
4. For one factory sound, trace the IC51 resource descriptor to its waveform address, sample format, loop and pitch parameters. Do not infer these from the third-party .94B container.
5. Feed one validated waveform through the memory bus and render one Note On/Off against a physical unit/reference capture. Scale to all factory sounds only after this test matches.

## Evidence / documentation index

- `research/ORIGINAL_AUDIO_ENGINE_STATUS.md` — detailed verified checkpoint and trace history.
- `docs/research/VELOCITY_TO_COMMAND_BYTE_PATH.md` — velocity-sensitive arithmetic to packet-byte path.
- `docs/research/PITCH_INTERPOLATION_SLOT_TRACE.md` — pitch interpolation source triplets and arithmetic.
- `docs/research/NOTE65_TWO_PART_EVENT_TRACE.md` — event expansion and per-event records.
- `docs/research/MASS_RESOURCE_TO_VOICE_DISPATCH.md` — nested IC51 record transfer.
- `docs/research/SINE_SLOT1_SOUNDHOST_WRITER_TRACE.md` and `docs/research/SINE_SLOT_RECORD_ACCUMULATOR_TRACE.md` — slot-state to SoundHost writer evidence.
- `docs/research/FX_SELECTOR_DISPATCH_AND_UPLOAD_PLANS.md` — FX dispatch and upload-plan evidence.
- `docs/research/SOUND_DEVICE_BUS_SIGNAL_AUDIT.md` — SFR 0x8E/bit 0x1B provenance, P3 control-line sites, SoundHost/FF10/external-memory separation and Section B experiments.
- `tests/test_technox_8032_machine.cpp` — real-ROM firmware/MIDI/bus integration fixtures.
- `tests/test_mass_resource_rom.cpp` — IC51 descriptors, streams, catalogs, arithmetic and backend hand-off tests.

## Update protocol

For every new research session:
1. Read this checklist and the last section of `ORIGINAL_AUDIO_ENGINE_STATUS.md`.
2. Pick one unchecked item from the earliest incomplete dependency section.
3. State the evidence source and expected test before changing code.
4. Update the relevant detailed trace document, then this checklist.
5. Mark an item complete only when the test/evidence exists in the branch. Never count a planned investigation as implemented work.
