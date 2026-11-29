# TechnoX waveform-memory acquisition checkpoint

## What is known

- Two contemporary 1995 trade sources report approximately **6 MB**: *Sound On Sound* (January 1995) describes a “6Mb sample ROM” in its TechnoX announcement, and *The Mix* (April 1995) reports six-megabyte sample memory. Later online listings report 64 MB, but these later figures conflict with the contemporaneous reports and are not supported by an available waveform dump. The actual fitted chip topology and exact byte count remain to be confirmed from board markings and a dump. Sources: [Sound On Sound, January 1995](https://www.worldradiohistory.com/Archive-All-Audio/Sound-on-Sound-UK/1995/Sound-on-Sound-1995-01.pdf), [The Mix, April 1995](https://www.muzines.co.uk/articles/revolt-into-style/12193?theme=2).
- The currently referenced public MAME TechnoX set listing contains only the IC4 and IC51 firmware ROMs (each 128 KiB); it does not provide a waveform-bank dump ([MAME set listing](https://www.planetemu.net/en/rom/mame-roms-merged/technox)).
- The project's IC51 stream catalog and the 16-KiB remapped startup-memory image are control/resource evidence. They are **not** a decoded PCM bank.
- Neither the exact physical memory topology nor the actual sample encoding/address map has been established. SAM9407 remains a candidate until the board marking and host wiring are verified.

The reported capacity is a cross-check, not an assumed exact file size. Do not pad, concatenate, byte-swap, or label candidate data as PCM merely to reach either 6 MB or 64 MB.

## Required capture package

For each board revision, preserve:

1. Sharp photos of both sides of the board and readable markings on every large memory/DSP IC.
2. One separate raw dump per ROM device, with chip marking, package, pin-1 orientation, programmer model and read settings.
3. For RAM/DRAM or inaccessible mapped memory, a documented bus/capture method and the address range actually read.
4. Exact byte count, CRC32 and SHA-256 for each image; repeat the read and compare hashes.
5. The physical chip order and any lane/address mapping only when established from pin wiring or a measured bus trace.

Never read or remove a device from a powered board. Do not select a voltage or programming algorithm by package appearance alone.

## SysEx dump boundary

The owner's manual's documented “Request Data” command and address table cover system/temporary parameters, Performance and Multi-Setup data, drum-set data, and sound-name banks. The documented map does **not** define a raw waveform/sample-ROM address range. Therefore a documented SysEx request/dump is useful for factory configuration and sound-name state, but is not evidence that the internal waveform memory can be read over MIDI. See the [TechnoX owner’s manual](https://www.deepsonic.ch/deep/docs_manuals/quasimidi_technox_manual.pdf), SysEx Request Data/address-map pages.

## Engine hand-off

The engine exposes `MASSWaveformMemoryView`, a non-owning immutable view over a caller-owned byte image. The memory owner must outlive the view and keep its bytes unchanged while the backend can access it. `MASSAudioEngine::setWaveformMemoryView()` forwards the view to the active backend and carries it across backend replacement. The current `BasicMASSVoiceBackend` only exposes raw-byte test access; it does not interpret or render the image.

`QuasimidiTechnoXAudioProcessor::loadWaveformMemoryFile(file)` now maps a selected file read-only with `juce::MemoryMappedFile`, validates the mapped pointer/size, and publishes the view to the engine. `hasWaveformMemoryFile()` and `getWaveformMemoryFileSize()` report the mapped state; `unloadWaveformMemoryFile()` disconnects the backend before releasing the OS mapping. Call load/unload only while audio processing is stopped. Do not resize or modify the mapped file until it has been unloaded; JUCE documents resizing a mapped file as undefined behavior. No UI file chooser is wired yet, and loading a dump does not imply that it is decoded or audible.

## External drum reference recordings (not a ROM dump)

Rhythm Lab lists a separate set of **94 drum samples recorded from a Quasimidi TechnoX**, in 24-bit / 44.1 kHz / stereo WAV format (about 9 MB): [Quasimidi Technox drum samples](https://rhythm-lab.com/quasimidi-technox-drum-samples/). This can serve as a listening/reference set for comparing drum-hit timbre and tails once a sample playback path exists. It is not the original 6 MB waveform-memory image, does not reveal IC51 sample addresses or the factory key map, and must not be inserted into the ROM catalog or described as an authentic ROM reconstruction. Check the pack's license/usage terms before distributing or bundling any files.

A separate public drum archive also lists 94 Technox-labeled WAVs, but its listing likewise does not claim to expose the raw instrument ROM: [KB6 free drum samples](https://samples.kb6.de/downloads_en.php).

## Additional public TechnoX drum recordings

A second public listing exists at [KB6 Free Drum Samples](https://samples.kb6.de/downloads_en.php): its catalog entry 213 is Quasimidi Technox, 94 WAV drum samples, 14,269 KB. The archive FAQ says its samples are offered free for personal use and may not be sold, resold or commercially redistributed. Treat it as another reference recording set, not ROM data. Do not bundle or redistribute it in the plugin or repository.

A separate [Drum Machine Collection listing](https://drum-machine.app/archive-player.html?q=Techno) exposes the same 94 instrument-named recordings and says its source is Internet Archive. The listing labels the collection as downloadable individual samples/ZIP, but neither listing establishes the raw sample-memory image, factory sample addresses, pitch zones or the complete melodic instrument library.

The public MAME TechnoX set remains only two controller firmware ROMs (IC4 and IC51); no waveform image is listed. This is why public sample recordings can support listening checks but cannot close the raw-memory acquisition gate.

## Integrity inspection

Run the evidence-first inspector against each candidate image:

```bash
python3 tools/inspect_technox_waveform_dump.py path/to/candidate.bin --json
```

When comparing a repeated read:

```bash
python3 tools/inspect_technox_waveform_dump.py second-read.bin \
  --expected-size 67108864 --expected-sha256 <sha256-from-first-read>
```

Use `--expected-size` only after the physical device capacity and intended combined image layout are verified. The inspector streams the file using bounded memory and reports size, CRC32, SHA-256 and a byte histogram. It deliberately performs **no PCM decoding**.

## Playback milestone after acquisition

Only after the dump is verified:

1. Identify the correct chip/lane/address assembly and confirm the resulting image size.
2. Determine sample encoding, byte order, address units, sample rate/clock, loop representation and compression from ROM structures or hardware captures.
3. Decode one known sample and add a byte-exact golden vector.
4. Connect that sample to one IC51 program descriptor and one voice.
5. Compare the rendered note against a dry recording from a physical TechnoX.

Until then, no sample address, codec or loop fields should be guessed in the real-time backend.
