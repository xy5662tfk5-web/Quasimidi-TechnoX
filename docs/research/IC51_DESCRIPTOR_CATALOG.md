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
