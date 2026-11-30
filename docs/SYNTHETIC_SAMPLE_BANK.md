# Synthetic TechnoX audition sample bank

This generator creates **original synthetic placeholder PCM** for auditioning the existing sample-playback backend. It is not a waveform-ROM dump, not a reconstruction of Quasimidi factory samples, and must not be described as authentic TechnoX factory audio.

## First 76 factory-used programs

The generator reads the 3140 factory Performance SysEx and validates its 50 records / 200 Parts. The default output contains one distinct PCM sample for each of the 76 unique Bank/Program pairs found in those 200 Part assignments. Program names come from \`data/technox_ins.json\`.

Run from the repository root:

\`\`\`bash
python3 tools/generate_synthetic_technox_bank.py \\
  --sysex technox_3140_factory_performances.syx.gz \\
  --catalog data/technox_ins.json \\
  --output-dir "$HOME/Library/Application Support/Quasimidi TechnoX/SampleBank"
\`\`\`

The plugin already loads \`waveforms.raw\` and \`sample_map.json\` from that directory at construction. Restart the plugin or Standalone after generation. Back up any existing SampleBank files before overwriting them.

## Expand to all 512 names

Add \`--all-512\` to create all 4 x 128 catalog identities. This creates synthetic placeholder sounds for programs not referenced by the factory Performance bank as well.

## Playback and architecture boundary

The default sustained loop is 1024 cycles (about 3.9 seconds at C4), with a slow seam-safe harmonic-balance sweep. This replaces the earlier 64-cycle loop (about 0.245 seconds at C4), which repeated rapidly and sounded like a static test tone. One-shot plucks, bells, percussion and effects keep their own decaying behavior. These are still synthetic audition sounds, not reconstructed factory patches.

The PCM is routed through the existing \`SAM9407VoiceBackend\` sample memory reader, which is installed behind \`MASSAudioEngine\`; notes still arrive through the current Part/VoiceSlot routing. The backend's \`MASSOriginalVoiceProgramRuntime\` remains active for program binding and firmware resource tracking.

This generator does **not** decode IC51 command streams into PCM, infer the internal waveform-ROM address map, model the original filter/envelope/FX DSP, or claim that the installed TechnoX hardware uses a SAM9407. It is a temporary, replaceable external sample bank for validating audible program selection, sample playback, pitch, looping, and the current voice path. Original IC4/IC51 binaries, their firmware resource images, all 50 Performance records, and opaque SysEx bytes remain unchanged.

The generated map includes a provenance marker \`synthetic-placeholder-not-rom\` and a SHA-256 fingerprint binding it to the generated raw PCM image. A future verified waveform dump and map can replace this external bank without rewriting Performance data or the firmware resources.

## End-to-end renderer regression

CTest generates a small 8-kHz/12-cycle version of the 76-program placeholder bank, loads its real `sample_map.json` and `waveforms.raw` into the dependency-free `SAM9407VoiceBackend`, then renders every Bank/Program at the same reference key and velocity. The regression requires all 76 mappings to resolve, produce non-silent output, and have 76 distinct rendered signatures. This checks the path between PCM generation, sample-map fields, Bank/Program selection and the sample renderer.

This validates only the replaceable synthetic audition path. It does not decode IC51 into PCM, identify the physical TechnoX sound chip, or claim original factory timbres.
