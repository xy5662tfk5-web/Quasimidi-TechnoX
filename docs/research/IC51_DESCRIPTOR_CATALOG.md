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

## Startup header and pointer-table interpretation

Cold boot calls the IC4 bulk loader once with selector R7 = 0x48. In **physical IC51 bank 0 only**, pointer-table words 0x48 and 0x49 are consumed together as the four-byte source/count header:

| Physical pointer bank | Source | Byte count | Exclusive end | Descriptor addresses inside source range | Stream starts inside source range |
|---|---:|---:|---:|---:|---:|
| 0 | 0x3C64 | 13,647 (0x354F) | 0x71B3 | 98 | 39 |

Those same bank-0 words also parse as descriptor addresses 0x3C64 and 0x354F. This is an observed dual interpretation of the pointer-table words.

In **physical bank 1**, the entries at indexes 0x48 and 0x49 are ordinary descriptors C/72 and C/73 at 0x295C and 0x2574. They are not a second startup source/count header. The cold-boot 8032 trace records 13,651 reads from bank 0 (four header bytes plus 13,647 payload bytes) and 64 reads from bank 1 for descriptor-table data.

The copied bank-0 payload is reconstructed through IC4's address permutation and verified byte-for-byte in the 8032 test. It is not identified as PCM, and the destination device/codec semantics remain unknown.

## Validation on the reference IC51 image

- 512 pointer-selected descriptor records: 256 per physical bank.
- 512 distinct descriptor addresses across the four named A–D program banks.
- Distinct command-stream starts: 172 in pointer bank 0 and 161 in pointer bank 1.
- No command stream is truncated under either tested flag-0x0A variant.

The exporter does not decode PCM/ADPCM, infer sample rate, signedness, loop points, key zones or physical waveform addresses. Those require the external sound device's memory map/codec or validated real-hardware captures.


## Factory Performance cross-reference

The companion tool \`tools/export_technox_performance_ic51_crossref.py\` joins the 300-frame \`3140.syx\` factory dump (50 Performance records, four Part blocks each) to the IC51 pointer/descriptor catalog:

\`\`\`bash
python3 tools/export_technox_performance_ic51_crossref.py --output /tmp/technox-performance-ic51.json
\`\`\`

The validated join produces 200 Part assignments and 76 unique Bank/Program pairs. The factory set uses A: 20, B: 28, C: 25, D: 3 unique programs. Each Part retains its raw 32-byte SysEx frame and adds its IC51 descriptor address, command-stream pointer and both flag-0x0A stream variants. This remains a control/resource cross-reference, not an audio or PCM decode.

The first Performance, \`ArpPad\`, resolves to C/10, B/93, A/0 and A/0. The descriptor/stream pairs are 0x464D/0x0153, 0x931D/0x0051 and 0x24D4/0x0030 (the final A/0 assignment reuses the same resource).
