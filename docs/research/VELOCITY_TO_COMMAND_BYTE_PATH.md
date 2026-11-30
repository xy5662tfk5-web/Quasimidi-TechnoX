# Velocity-to-command byte path: verified IC4 instruction trace

Status: firmware-level mapping confirmed by the successful Intel macOS CI run for commit `384f7cb17bfcb0ec6878d9e301b089f6fd31c889` (workflow run `45327716234`). The experiment holds Part, program and pitch (note 64) constant and changes only MIDI velocity from 100 to 50. The test-only synthetic ready response remains enabled.

## Differential result

The isolated second Note On emits 549 four-byte SoundHost transactions in both cases. The first five transactions are identical except transaction 4:

| Order | Velocity 100 | Velocity 50 |
|---:|---|---|
| 1 | `00 A9 E4 01` | `00 A9 E4 01` |
| 2 | `02 01 00 00` | `02 01 00 00` |
| 3 | `05 FB D0 03` | `05 FB D0 03` |
| 4 | `0A 00 78 00` | `0A 00 98 02` |
| 5 | `0F 00 00 00` | `0F 00 00 00` |

Transaction 4 is emitted from the firmware path returning at `0x2122`; the 8032 writer sends R5, R2, R3, R4 to `0x8000..0x8003`.

## Instruction-level chain

The bounded 8032 execution trace captures 80 instructions from `0x1FC9` through the pre-execution snapshot at `0x210F`, plus eight XDATA accesses for each velocity.

1. The first fixed-point helper returns to `0x1FC9` with A=`0x10` (velocity 100) or A=`0x59` (velocity 50). The caller copies this value into B and stores it at XDATA `0x00D1` at `PC=0x2005`. The same caller reads `0x00D3=0x13` on both runs. This is a separate intermediate result, not the byte ultimately placed in the fourth packet.
2. The second fixed-point helper returns to `0x2027` with A=`0x0F` (velocity 100) or A=`0x53` (velocity 50). The helper inputs differ only in R2: `0x0F` versus `0x53`; A, B, R3 and R4 at entry are identical. The live return values match the reconstructed `MASS1848Arithmetic` model exactly.
3. The following instructions transform that second return value:
   - `0x2089: C4` — SWAP A (exchange high and low nibbles).
   - `0x208A: 03` — RR A (rotate right once).
   - `0x208B: FC` — MOV R4,A.
   - `0x208C: 54 F8` — ANL A,#0xF8.
   - `0x208E: FB` — MOV R3,A.
4. Consequently, A=`0x0F` becomes `0x78` after SWAP/RR; A=`0x53` becomes `0x9A`. R4 therefore holds `0x78` or `0x9A`, while masking with `0xF8` gives R3=`0x78` or `0x98`.
5. The packet builder at `0x210F) uses RAM[`0x2B`]=`0x0A`, R2=`0x00`, R3, and the low three bits of R4. This produces exactly `0A 00 78 00` and `0A 00 98 02`.

The first differing CPU state is at `0x1FC9`; the first differing XDATA access is the write to `0x00D1` at `0x2005`. The later packet-byte derivation is now explained by the second helper's return and the SWAP/RR/mask sequence above.

## Cross-pitch control: the 0x2122 packet stays fixed at velocity 100

The later real-ROM Note 72 probe holds MIDI velocity at 100 while changing the note from the earlier Note 65 reference. Its first five packets are asserted byte-for-byte:

| Order | Note 72 / velocity 100 | Return PC |
|---:|---|---:|
| 1 | `00 D1 80 01` | `0x0A52` |
| 2 | `02 01 00 00` | `0x0A52` |
| 3 | `05 FB D0 03` | `0x22FB` |
| 4 | `0A 00 78 00` | `0x2122` |
| 5 | `0F 00 00 00` | `0x236E` |

The first packet differs from the Note 65 reference because the resource-derived interpolation input differs. The fourth packet, emitted by the 0x210F builder, remains `0A 00 78 00`, the same value observed for Note 65 at velocity 100. Together with the same-note velocity-100/50 differential above, this separates two tested influences: the first packet changes in the cross-pitch probe, while the fourth packet changes in the same-pitch cross-velocity probe.

The regression now asserts the Note 72 packet prefix, the six resource-handler writes that populate interpolation slots 0x0081–0x0083 and 0x0091–0x0093, and the two-byte zero/nonzero guard at 0x1E53–0x1E54. It also captures the second fixed-point helper return and the complete instruction window through 0x210F. At the same velocity 100, Note 64 and Note 72 both return A=`0x0F` at 0x2027 and reach the packet builder with R3/R4=`0x78/0x78` and RAM[0x2B]=`0x0A`. The test checks the live opcodes at 0x2089, 0x208A, 0x208B, 0x208C and 0x208E in order, so the cross-pitch separation is now asserted inside the firmware path, not inferred only from equal packet bytes. It still does not establish what the external device calls these command fields or prove that the fourth packet directly encodes amplitude.

## Interpretation boundary

This closes the firmware dataflow from the velocity-sensitive `0x1848` result to bytes 2 and 3 of one observed four-byte command. It does **not** establish whether those bytes encode amplitude, envelope, sample position, pitch, or another external-processor parameter. The identity and response protocol of the device at `0x8000..0x8003` remain unknown; the synthetic ready response is not a hardware capture. The 544 later configuration-sweep packets are not reclassified as voice data by this result.

## Next experiment

Repeat the same instruction watch with a second pitch and a second active Part while holding velocity fixed. Assert the intermediate A/R4/R3 values at `0x2089`, `0x208B`, and `0x208E`, then compare which fields change with pitch and Part. Keep this separate from the still-unidentified host-port handshake and sample-memory path.

## Part Velocity Curve field probe — 30 November 2026

A controlled IC4/8032 regression was added and passed in Intel CI run [#1879](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46292918657), commit `41779e274142f6c9eb00ce5a7697009c633c2c9e`. It keeps Part 1, bank/program, note 64 and incoming MIDI velocity 100 fixed, releases the key before each repetition, and changes only the Part SysEx byte at parameter offset `0x11`:

| Part Velocity Curve raw value | XDATA parameter write | A at return `0x2027` | Fourth command |
|---:|---:|---:|---|
| `0x00` | `7C25=00` | `0F` | `0A 00 78 00` |
| `0x07` | `7C25=07` | `0F` | `0A 00 78 00` |
| `0x0E` | `7C25=0E` | `0F` | `0A 00 78 00` |

Each Note On still emitted 549 four-byte SoundHost transactions. The result proves that the parameter byte reaches the firmware-visible `0x7C25` window, but this specific Note On command's captured `0x2027` / fourth-packet values do not change across these three Part settings at velocity 100.

**Interpretation limit:** this is not evidence that the Part velocity-curve setting is ignored. The TechnoX manual describes per-Part velocity curves as a way to create crossfades between Performance layers, so the effect may be applied downstream by the unidentified sound processor rather than by the IC4 command fields measured here. The manual lists the Part field at offset `0x11`, range `0..14` (pages 37–38): https://www.deepsonic.ch/deep/docs_manuals/quasimidi_technox_manual.pdf

## Global Master Velocity Curve: SysEx and voice-command effect confirmed

The owner’s manual documents a separate System parameter at address `00 00 0B`, range `0..7`, for the Master Velocity Curve. It lists the modes `Lin`, `Lin-`, `Lin+`, `Exp-`, `Ex--`, `Exp+`, `Ex++`, and `Fix`. The manual describes `Lin` as unchanged input velocity and `Fix` as identical velocity for every note. Sources: page 28 and the System Address Offset table on page 36 of https://www.bn1studio.co.uk/wp-content/uploads/2022/05/quasimidi-technox-manual-478196.pdf

The test now performs a real ACIA SysEx round-trip through IC4 firmware v1.05:

- System request: `F0 3F 00 22 52 00 00 0B 00 01 F7`.
- Factory readback: raw `0` (`Lin`).
- System write: `F0 3F 00 22 44 00 00 0B 07 F7`.
- Readback after writing raw `7`: `Fix`.
- It then writes the original factory value back and confirms readback `0`.

All incoming bytes were accepted by the emulated MC6850 ACIA with zero overrun, zero mode rejections and no pending scheduled bytes.

### Differential Note On result

A controlled real-firmware test holds Part 1, program, pitch 64 and routing constant, releases the key between notes, and changes only MIDI velocity from 100 to 50. Each Note On emits 549 four-byte SoundHost transactions. The first five per-note command packets are:

| Packet | Master `Lin`, velocity 100 | Master `Lin`, velocity 50 | Master `Fix`, velocity 100 | Master `Fix`, velocity 50 |
|---:|---|---|---|---|
| 1 | `00 A9 E4 01` | `00 A9 E4 01` | `00 A9 E4 01` | `00 A9 E4 01` |
| 2 | `02 01 00 00` | `02 01 00 00` | `02 01 00 00` | `02 01 00 00` |
| 3 | `05 FB D0 03` | `05 FB D0 03` | `05 FB D0 03` | `05 FB D0 03` |
| 4 | `0A 00 78 00` | `0A 00 98 02` | `0A 00 F8 00` | `0A 00 F8 00` |
| 5 | `0F 00 00 00` | `0F 00 00 00` | `0F 00 00 00` | `0F 00 00 00` |

Only packet 4 differs between velocity 100 and 50 in `Lin`. Under `Fix`, all five packets are identical for both input velocities; packet 4 is `0A 00 F8 00` in both cases. This confirms that the global Master Velocity Curve changes the velocity-dependent command prepared by IC4 before it reaches the external sound-host path.

The protocol/meaning of the external device bytes remains unresolved. Therefore packet 4 is documented as a **velocity-dependent command**, not as a proven amplitude or envelope value. This result also does not decode the other six Master Velocity Curve transfer tables (`Lin-`, `Lin+`, `Exp-`, `Ex--`, `Exp+`, `Ex++`).

Regression and Intel AU/VST3/Standalone validation passed in [CI #1910](https://github.com/xy5662tfk5-web/Quasimidi-TechnoX/actions/runs/46300822446), commit `ec7a3113139c7408b39d6161f25e8fc2b769ff5d`. The same assertions are being promoted into the mandatory test in the next code revision.

### Next exact-data task

Sweep all eight documented Master Velocity Curve modes against a fixed set of MIDI velocity anchors and record the corresponding packet-4 bytes. Keep Part Velocity Curve constant during that sweep. Do not infer intermediate values from the curve names or fabricate exponential tables; derive the actual mapping from firmware observations.

## Regression expansion — 30 November 2026

The real-ROM regression now has two complementary collection sweeps. These are **test inputs and assertions**, not yet a published set of measured transfer-table values:

- Master Velocity Curve: raw modes 1..6 are written and read back over SysEx; incoming MIDI velocity anchors 32 and 96 are captured for each mode. The already-pinned Lin and Fix endpoints retain the independent 100 and 50 differential. Every captured Note On is preceded by Note Off. A 544-packet stage is classified as suppressed only when the 0x1848 helper was not called; a 549-packet stage must have entered the note-specific path.
- Part Velocity Curve: raw values 0, 7, and 14 are each tested at incoming velocities 32, 64, and 100. The test captures the 0x2027 accumulator and the first five command packets. It accepts the firmware's 544-packet no-note path only with zero 0x1848 calls; dispatched notes must contain the expected four-byte command framing. When all three anchors dispatch for a given Part curve, packets 1, 2, 3 and 5 are asserted invariant across velocity. The raw-zero/velocity-100 point is checked against the established baseline.
- The Part Curve sweep still uses one fixed Part/program/pitch setup. It does not by itself prove the crossfade behavior between two simultaneously active Performance layers; that remains a separate multi-Part experiment.
- The tests deliberately do not turn the packet's last two bytes into amplitude, envelope or sample parameters. The receiving device and its response protocol remain unresolved.

The expanded Part Curve test was committed on branch research/original-technox-audio-engine as 36cc644afe78f866d16e8e670c4484cd5fc4ef7a; a follow-up correction to log line endings and remove an unverified direct XDATA read was committed as 08ceda6385a57c3c29fc61a59f519c9d7a3eecd6. CI status for these two commits has not yet been confirmed here. The earlier confirmed Intel CI results remain #1879 and #1910 as recorded above.

### Next experiment: two active Performance layers

Use a factory Performance with both relevant Parts active, hold both programs and pitch fixed, and vary only the selected Part's Velocity Curve plus MIDI velocity. Capture each Part's event-dispatch result and its own 0x8000..0x8003 packet window. This is the required control to distinguish per-Part layer crossfade from global Master Velocity transformation. Do not add a DSP-side velocity multiplier until this test identifies which stage owns the crossfade.
