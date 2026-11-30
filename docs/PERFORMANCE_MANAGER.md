# TechnoX Performance Manager

## Factory data source and direct SysEx import

- `technox_3140_factory_performances.syx.gz` is a compressed, byte-exact copy of the factory RAM Performance dump `3140.syx`.
- `PerformanceBank::loadFromSysEx()` accepts concatenated complete `F0...F7` messages directly. It validates all 300 frames before replacing the active bank.
- The Standard MIDI File loader remains available as a compatibility fallback; both loaders converge on the same frame validator.
- Every original message is retained byte-for-byte, including reserved/unknown bytes. The parser does not rewrite, normalize, or discard unknown payload fields.

## Typed Part models and runtime routing

- The 50 records contain six messages each: Name, Common, and four stored Part blocks 13–16.
- Each `Performance` stores four parsed `PartEditModel` views alongside the original opaque SysEx frames.
- All 200 Part blocks are checked against their source Performance index and Part number. Raw Bank/Program fields remain 7-bit values and are not inferred from the sound-name text.
- Selecting a Performance seeds the processor's per-Performance Part state. During audio-thread synchronization, the four stored Parts are copied to runtime Part indices 12–15.
- The engine's Note On path reads each Part's raw Bank/Program fields into `VoiceSlot`. `MASSOriginalVoiceProgramRuntime` then resolves that exact pair through the immutable IC51 `MASSResourceProgramCatalog`, retaining both transient firmware-flag variants.
- The import-only `setPartParameterRaw()` preserves every captured 7-bit value, including Pitch Sensitivity 26 in 198 of the 200 stored Part blocks. The editor-facing setter continues to enforce the documented parameter range.

## Record shape

| Message type | Meaning | Complete frame size |
|---|---|---:|
| `0x05` | Performance name | 17 bytes |
| `0x00` | Common block | 74 bytes |
| `0x01`–`0x04` | Stored Parts 13–16 | 33 bytes each |

The framing header is `F0 3F 00 22 44`. Source Performance indexes run from 5 through 54. Part payload bytes start at frame offset 8.

## Validation

`technox_performance_bank_tests` loads the 3140 dump and verifies all 50 records, all 200 typed Part models, exact byte round-trip, the 76 distinct Bank/Program pairs, both IC51 firmware-flag resource variants for every Part, the path through `MASSAudioEngine` Note On into `MASSOriginalVoiceProgramRuntime`, the MIDI compatibility loader, and transactional rejection of malformed SysEx.

## Evidence boundary

This connects factory Performance settings and Part Bank/Program identity to the existing IC51 resource/command catalog and IC4-derived runtime infrastructure. It does **not** decode IC51 resources as PCM, identify waveform addresses, emulate the external DSP, or prove authentic factory audio. `MASSWaveformMemoryView` remains a separate immutable raw-byte interface for a future verified waveform dump and codec.
