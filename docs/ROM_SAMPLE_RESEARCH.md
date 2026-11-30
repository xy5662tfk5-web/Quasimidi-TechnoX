# TechnoX ROM and sample-format investigation

Status: ROM identity and byte layout verified; sample encoding and playback format remain unknown.

## 1. Verified ROM inventory

The repository contains two 128 KiB images:

| IC | Role in MAME | Size | CRC32 | SHA-1 |
|---|---|---:|---|---|
| IC4 mx27c1000 v1.05 | program | 131,072 bytes | 4d393cd9 | 9ee853f1e2f88fbfc86589c4d0f91003d0ff146f |
| IC51 nm27c010 v1.05 | samples region | 131,072 bytes | d669570e | 0645a1b022ed25a836152933e6df32da4448f49a |

The values match the MAME ROM declarations. MAME's TechnoX driver identifies an I8032-family CPU configuration (the source comments that the exact type and clock are unknown), an ACIA 6850 and the LCD. It registers the TechnoX as MACHINE_NO_SOUND | MACHINE_NOT_WORKING. The sample region is declared, but no sample playback device, codec or sample-address decoder is implemented.

Source: https://github.com/mamedev/mame/blob/master/src/mame/skeleton/qmquasar.cpp

## 2. Program ROM handling

MAME's init_quasar() descrambles the 128 KiB program region in 256-byte blocks using the address permutation and XOR shown in the source. The function operates on the program region only. It does not transform the IC51 sample region.

Do not apply the IC4 address permutation to IC51.

## 3. IC51 byte-level observations

A byte-level pass over the supplied IC51 image found:

- Size: 131,072 bytes (0x20000).
- Shannon entropy: approximately 4.8051 bits per byte.
- Zero bytes: 34,850.
- 0xFF bytes: 30,663.
- The image contains long 0xFF-filled areas and two apparent active-data spans:
  - 0x0000–0xE4FB
  - 0x10000–0x1AEFB
- The 0xFF-filled gaps/tails include 0xE4FC–0xFF36, 0xFF38–0xFFFF, 0x1AEFC–0x1FF36 and 0x1FF38–0x1FFFF. There are isolated non-0xFF bytes at 0xFF37 (0xF7) and 0x1FF37 (0xE5).
- No common RIFF/WAVE, AIFF, Ogg, FLAC or Standard MIDI container signatures were found in the image.

These are byte-layout observations, not proof of sample boundaries. The two active spans may reflect banks, tables, packed sample data or another firmware-specific layout. The isolated marker bytes are not assigned a meaning.

Entropy and adjacent-byte statistics do not identify a PCM/ADPCM codec. In particular, do not infer sample rate, bit depth, signedness, channel count, loop points or sample offsets from these statistics alone.

## 4. Firmware-staged IC51 block

Cold boot calls the IC4 bulk loader once with R7=`0x48`. The four-byte source/count header is read from physical IC51 bank 0, pointer-table entries 0x48 and 0x49:

| IC51 bank | Source | Length |
|---|---:|---:|
| 0 | `0x3C64` | 13,647 bytes (`0x354F`) |

The cold-boot machine trace records 13,651 IC51 bank-0 reads (four header bytes plus the 13,647-byte payload) and 64 bank-1 reads for descriptor-table data. The bank-1 values at pointer indexes 0x48 and 0x49 are descriptor addresses `0x295C` and `0x2574` (programs C/72 and C/73); they are **not** a second bulk-transfer header or a verified 9,588-byte startup payload.

The IC4 lookup at `0xADDD` is read from the descrambled program ROM. All 256 entries match the emulator's low-byte address permutation. The 8032 integration test executes the firmware's real bank-0 transfer and checks every staged byte against the IC51 source payload, including the final physical write at `0xF5B2`. The generated 16-KiB snapshot is compared byte-for-byte with the emulated `0xC000–0xFFFF` window.

This establishes how one startup resource block is copied into paged XDATA. The destination device, payload format, and relationship to the advertised waveform memory remain unknown.

# TechnoX IC51 descriptor and command-stream catalog

The exporter reconstructs the two IC51 pointer banks from the IC4 v1.05 firmware parsing rules mirrored in \`Source/MASSResourceROM.h\`. It exports the raw descriptor fields and both reachable command-stream interpretations (\`firmware flag 0x0A clear/set\`) for every pointer entry.

Run from the repository root:

\`\`\`bash
python3 tools/export_ic51_resource_catalog.py --output /tmp/technox-ic51-resource-catalog.json
\`\`\`

Use \`--without-program-names\` to omit external Technox.ins labels, or \`--allow-unverified-rom\` for a controlled non-reference fixture. The size and structural checks still apply.

## Recovered organization

- IC51 is modeled as two 64-KiB pointer/data banks.
- Each physical bank starts with 256 big-endian 16-bit descriptor pointers.
- Pointer indexes 0x00–0x7F map to named program bank A or C; indexes 0x80–0xFF map to B or D.
- A selected descriptor has an 8-byte fixed header, Table A, Table B, and a little-endian 16-bit command-stream pointer.
- Both flag-0x0A stream interpretations are kept in the export. Raw fields remain raw; no audio semantics are invented.

## Startup-header overlap

The words at pointer indexes 0x48 and 0x49 are also read by IC4's startup bulk loader as a four-byte source/count header. The export preserves both interpretations:

| Pointer bank | Source | Byte count | Descriptor addresses inside range | Stream starts inside range |
|---|---:|---:|---:|---:|
| 0 | 0x3C64 | 13,647 (0x354F) | 98 | 39 |
| 1 | 0x295C | 9,588 (0x2574) | 78 | 20 |

This overlap is structural evidence only. It does not prove the copied blocks are PCM or that these ranges are waveform addresses.

## Validation on the reference IC51 image

- 512 pointer-selected descriptor records: 256 per physical bank.
- 512 distinct descriptor addresses across the four named A–D program banks.
- Distinct command-stream starts: 172 in pointer bank 0 and 161 in pointer bank 1.
- No command stream is truncated under either tested flag-0x0A variant.

The exporter does not decode PCM/ADPCM, infer sample rate, signedness, loop points, key zones or physical waveform addresses. Those require the external sound device's memory map/codec or validated real-hardware captures.

## 5. The 6 MB / 64 MB specification discrepancy

Two contemporary product-era sources identify an approximately 6 MB sample store: the January 1995 *Sound On Sound* announcement calls it a “6Mb sample ROM”, and the April 1995 *The Mix* review reports six-megabyte sample memory. Later secondary TechnoX specification pages describe a 64 MB ROM sample bank. The public MAME dump inventory currently exposes only the 128 KiB IC51 resource image as the samples region, not the advertised full waveform bank. The contemporary 6 MB statements are better supported than the later 64 MB database entries, but neither resolves the actual fitted chip capacity, chip count, address lanes or precise binary dump length. Do not treat the IC51 dump as a complete 6 MB or 64 MB waveform library.

Sources: [Sound On Sound, January 1995](https://www.worldradiohistory.com/Archive-All-Audio/Sound-on-Sound-UK/1995/Sound-on-Sound-1995-01.pdf), [The Mix, April 1995](https://www.muzines.co.uk/articles/revolt-into-style/12193?theme=2), [Vintage Synth Explorer](https://www.vintagesynth.com/quasimidi/technox).

Reference: https://www.vintagesynth.com/quasimidi/technox

## 6. What is still needed to decode sound

1. Complete, verified ROM/EPROM inventory from a physical TechnoX, including PCB photographs and IC markings.
2. A disassembly of the descrambled IC4 firmware, especially the routines that read IC51 and configure the sound hardware.
3. A real hardware MIDI/audio capture set: known single notes, velocities, note-off/release, program changes, pitch bend, modulation, and selected Part parameter changes.
4. Repeated tests at different sample rates/notes to identify sample playback rates, loop boundaries and interpolation.
5. Only after these steps: implement a candidate decoder and compare its output against hardware recordings.

## 7. Consequence for M.A.S.S.

The project now has a voice allocator, a 16-Part parameter store, a modulation matrix, per-Part Mod Wheel source storage and a backend interface. The backend remains deliberately silent. This separates the already verified MIDI/Part/control model from the unknown audio engine and avoids inventing a sound that merely resembles the TechnoX.
