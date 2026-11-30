# Firmware transaction algorithm — IC4 v1.05

Status: reverse-engineering specification, not yet a complete sound-engine implementation.

Evidence: reachable-code disassembly of the IC4 MCS-51 image. Static analysis may miss indirect dispatch, table-driven branches, dynamic page selection, and runtime state. All unknown semantics remain explicitly unknown.

## 1. Scope and naming

The current task is to model the common transaction loader at `0x1494`, the MIDI-event preparation routine at `0x4256`, the initialization path at `0x367B`, and the special-event path at `0x44BA`.

Important distinction:

- `RAM[0x29]` is the XDATA page selector copied to `A0`.
- `RAM[0x2A]` is the byte offset loaded into `R0`.
- `RAM[0x2F]` and `RAM[0x30]` are internal-RAM byte variables.
- Bit-address instructions such as `JB 0x2F` refer to bit-address space and must not be confused with byte `RAM[0x2F]`.

## 2. Common loader input format (`0x1494`)

At entry, the loader performs:

```asm
14BF  MOV 0xA0,0x29
14C2  MOV R0,0x2A
14C4  MOVX A,@R0
14C5  ANL A,#0x7F
14C7  MOV 0x2F,A
14C9  INC R0
14CA  MOVX A,@R0
14CB  MOV 0x30,A
```

Therefore the source is a 12-byte block in XDATA page `RAM[0x29]`, starting at offset `RAM[0x2A]`. The loader reads the following fields:

| Source offset | Destination / effect | Evidence |
|---:|---|---|
| +0 | `RAM[0x2F] = byte & 0x7F` | 14C4–14C7 |
| +1 | `RAM[0x30] = byte` | 14C9–14CB |
| +2 | `RAM[0x31] = ROM[0x1208 + byte]` | 14CE–14D3 |
| +3 | `RAM[0x33] = byte` | 14D5–14D7 |
| +4 | `RAM[0x34] = byte` | 14D9–14DB |
| +5 | `RAM[0x37] = byte` | 14DD–14DF |
| +6 | `RAM[0x36] = byte` | 14E1–14E3 |
| +7 | skipped | 14E5–14E6 |
| +8 | skipped | 14E6–14E7 |
| +9 | bits 0–2 copied into internal bit addresses 0x00–0x02 | 14E8–14F3 |
| +10 | `RAM[0x32] = ROM[0x1208 + byte]` | 14F5–14F8 |
| +11 | `RAM[0x35] = byte` | 14FA–14FC |

This is a structured transaction descriptor, not a simple two-byte command/value pair.

## 3. Loader branch condition

The first branch discriminator is exact:

```asm
151E  MOV A,0x30
1520  JNZ 0x1572
```

- If source byte +1 is zero, execution follows the zero-byte path beginning at 0x1522.
- If source byte +1 is nonzero, execution jumps to 0x1572.

This branch is not equivalent to Note On versus Note Off. The initialization path `0x367B` and special-event path `0x44BA` also use this loader, so the condition classifies transaction behavior, not musical event type by itself.

### Zero-byte path (overview)

At 0x1522, bit 0x06 selects between:
- reading the slot-control byte at XDATA `0x28D8 + RAM[0x28]` and jumping to `0x0E8E`; or
- computing a descriptor-dependent address, clearing bit 7 of the selected XDATA byte, and continuing through the resource/status logic.

### Nonzero-byte path (overview)

At 0x1572:
- if `RAM[0x52] == 0`, call `0x17D4`;
- if bit 0x06 is clear, continue at `0x1599`;
- otherwise, compute the selected address, set bit 7 in its current byte, and write `RAM[0x30]` to the adjacent byte;
- bit 0x04 can cause a retry/loop back to 0x1544.

The full routine subsequently inspects slot state and may reach the external-interface path. Do not assume every loader call immediately reaches the same hardware writes.

## 4. External interface path

When execution reaches `0x16C3`, the firmware selects the page dynamically:

```asm
16C3  MOV 0xA0,0x2D
```

The routine then accesses offsets including:

- `FB`: status/control handshake;
- `FC`: mode nibble derived from `RAM[0x28]`;
- `FE–FF`: computed pointer;
- `61–62`: second computed pointer;
- `F8`: `RAM[0x2F]`;
- `60`: `RAM[0x30]`;
- `FD`: status read/modify/write.

These are offsets on the selected XDATA page, not proof of a particular sound-chip register map. The page value is runtime state in `RAM[0x2D]`.

## 5. Source builder A — MIDI event preparation (`0x4256`)

Inputs saved on entry:

- `R7 -> RAM[0x6E]`: part/record index;
- `R5 -> RAM[0x6F]`: note number on the known MIDI call path;
- `R3 -> RAM[0x70]`: velocity on the known MIDI call path.

The routine writes a 12-byte record at:

`0x2900 + 12 * RAM[0x6E]`

Confirmed writes:
- +0: pitch after applying per-part tuning/transpose and clamping to the firmware's observed range 2…127;
- +1: velocity transformed by `0xABBF`; the mapper returns zero unchanged when input is zero;
- +3: mapped value produced through `0x695A` from the source part record.

The routine also writes/updates auxiliary state outside this 12-byte record, including bitmap pages handled by `0xAC00` and `0xAC88`. Do not fill unknown record bytes with guessed meanings.

It stores the record address as a big-endian XDATA pointer in `0x2B98–0x2B99`, then calls `0x1494` with mode values derived from the part index and the part record's field +0x17. Observed mode forms include:
- `index`;
- `index + 0x10`;
- `index + 0xC0` when source field +0x17 equals 2;
- `index + 0xE0` when source field +0x17 equals 3.

These are mode/slot selectors in the loader path; their final semantic names are not yet established.

## 6. Source builder B — initialization/setup (`0x3603–0x367B`)

The routine prepares a record in the `0x28E8 + 12 * index` region, then sets:
- `RAM[0x28]` from saved input `R7`;
- `RAM[0x29]` from input `R6`;
- `RAM[0x2A]` from input `R7`;

and calls `0x1494`.

This is a distinct source region from the MIDI event record at `0x2900 + 12 * index`. It is used during initialization as well as other setup paths. It must not be classified as Note On.

## 7. Source builder C — special event (`0x44BA`)

The routine stores its inputs `R7` and `R5`, prepares auxiliary state, and writes:
- `0x296C = input R7`;
- `0x296D = mapped input R5` (through `0xABBF`, using `0x7CFE` as the mapping source).

It then invokes `0x1494` with:
- page `0x29`;
- offset `0x6C`;
- mode `0x09` or `0x49`, depending on the event branch.

The second byte at `0x296D` is nonzero for the ordinary mapped cases, but this alone does not imply voice start. The routine also updates `0x2971–0x2975` and `0x2B80`.

## 8. Executable model — conservative pseudocode

```text
load_transaction(page, offset, mode, xdata, state):
    state.mode = mode & 0x0F, with E4..E7 folded into the high mode nibble
    p = page
    o = offset

    d[0]  = xdata[p][o] & 0x7F
    d[1]  = xdata[p][o + 1]
    d[2]  = rom[0x1208 + xdata[p][o + 2]]
    d[3]  = xdata[p][o + 3]
    d[4]  = xdata[p][o + 4]
    d[5]  = xdata[p][o + 5]
    d[6]  = xdata[p][o + 6]
    d[9]  = xdata[p][o + 9]
    d[10] = rom[0x1208 + xdata[p][o + 10]]
    d[11] = xdata[p][o + 11]

    flags.E0..E2 = d[9].bits(0..2)

    slot_base = 0x2068 + 0x80 * state.mode
    slot_base += d[0] only on the branch where firmware bit 0x06 is clear

    if d[1] == 0:
        follow_zero_byte_path(slot_base, flags, state)
    else:
        follow_nonzero_byte_path(slot_base, d[0], d[1], flags, state)

    if firmware state reaches external_interface_dispatch:
        dispatch using page RAM[0x2D] and the observed FB/FC/FE/FF/61/62/F8/60/FD sequence
```

This pseudocode deliberately leaves slot arbitration and hardware completion as state-machine calls. Those routines still need exact control-flow and status-bit modelling before the model can claim hardware equivalence.

## 9. Immediate implementation milestones

1. Implement a pure 12-byte descriptor decoder with explicit page and offset.
2. Implement the zero/nonzero byte branch as a deterministic state machine with injected XDATA and flags.
3. Add trace events for every read/write and branch decision.
4. Add fixtures for the three known source builders: `0x4256`, `0x367B`, `0x44BA`.
5. Only then implement the external page-`0x2D` handshake.
6. Verify against captured hardware traces or further firmware-derived test vectors before labelling any event as Note On/voice start.

## 10. Open questions

- Exact semantics of the `0x1208` lookup table.
- Full meaning of mode values passed in `RAM[0x28]`.
- Exact relationship between `0x0E8E`, `0x1456`, `0x1742`, `0x1009`, and resource arbitration.
- Which status transition at `0x2DFB/0x2DFD` confirms completion or starts a voice.
- Whether the IC4 external interface is directly connected to the synthesis device or an intermediary controller.
- Exact field meanings of unknown bytes in the `0x2900` and `0x28E8` records.

## 11. Confidence policy

Confirmed means directly visible in the disassembly and control/data flow described above. Hypothesis means a semantic interpretation not established by the current evidence. No unknown byte or register should be assigned a musical meaning solely from its value or address.


## 12. Executable reference model added

The dependency-free header `Source/TechnoXFirmwareTransaction.h` now implements:

- a 256-page × 256-byte XDATA image with explicit page presence;
- a 12-byte descriptor decoder;
- injected lookup-table contents for the ROM table at 0x1208 (the table is not fabricated);
- the exact first branch on descriptor byte +1;
- a conservative branch planner for the observed 0x1522–0x1599 paths.

The planner models these observed actions:
- zero second byte + flag 0x06 clear: read `0x28D8 + mode`, then branch to `0x0E8E`;
- zero second byte + flag 0x06 set: clear the selected slot byte's high bit, scan status, then either load replacement bytes and continue at `0x1599`, or retry at `0x1544`;
- nonzero second byte: call `0x17D4` when `RAM[0x52]` is zero; if flag 0x06 is set, set bit 7 at the selected slot byte and write byte +1; flag 0x04 selects the retry edge.

The planner reports intended actions and addresses; it does not perform the firmware's asynchronous resource wait, emulate the external controller, or claim a Note On semantic.

Unit tests are in `tests/test_firmware_transaction.cpp`. They cover descriptor decoding, byte masking, lookup mapping, page/range errors, zero/nonzero branching, slot address calculation, and selected action sequences. A standalone GitHub Actions workflow compiles the test with C++17 and warnings-as-errors.


## 13. Slot scan and resource arbitration — newly traced

### 0x0E8E: select an available slot in the selected mode

Entry is reached from the zero-second-byte path of 0x1494 after reading the mode-control byte at XDATA 0x28D8 + mode.

Observed behavior:

1. Initialize RAM[0x31] = 0xFF, then read the two-byte slot-map pointer previously stored in RAM[0x3C:0x3D].
2. Cache the current map/status byte in RAM[0x3E]. If bit 0x20 is set, skip the initial free-slot test and enter the status-handshake path at 0x0EE6.
3. Otherwise increment the slot candidate counter RAM[0x31]. Candidate zero is checked against the bit mask RAM[0x2F] through indexed helper 0x1408. If the masked bit is clear, return.
4. Candidates are scanned up to 0x1F; each candidate selects a pair of bytes in XDATA page 0x2B, starting at offset 2 * candidate. The pair is compared against RAM[0x2F] and RAM[0x28]. A match identifies the candidate and loads its associated status byte at offset 0x41 + candidate.
5. The selected status byte is masked with 0x1F and used as the dynamic XDATA page (RAM[0x2D] and A0). The firmware then polls offset 0xFB and tests selected bits of the just-read accumulator value (ACC.3 through ACC.7, depending on the branch). These are accumulator-bit tests, not independent persistent flags. The tests control retries, writes to offset 0xFD, and progression into the lower-level slot descriptor processing beginning at 0x0F33.

The scan is bounded by 32 candidates. The code establishes a slot-selection/status protocol, but does not identify the selected slot as a musical voice number without further evidence.

### 0x1456: reserve/prepare selected slot, then dispatch

The routine begins with LCALL 0x1742. If the returned accumulator is 0xFF, it returns immediately. Otherwise the returned value is copied to RAM[0x2D] and used as the selected XDATA page.

It then writes RAM[0x2F] and RAM[0x28] to offsets 0x00 and 0x01 of XDATA page 0x2B; calls 0x1408 with the descriptor mask and selected page to compute a bitmap address; ORs the computed mask into that bitmap byte; increments XDATA counter 0x2B40; stores a per-page pointer derived from page + 0x41 in RAM[0x3C:0x3D]; writes page | 0x60 to the selected page's offset 0x41; and tail-jumps to 0x16C3.

This is evidence for a reservation/allocation step rather than direct voice start: the routine reserves a bitmap bit, updates a counter and page metadata, and only then enters the external-interface transaction.

### 0x1742: resource token / page queue manager

0x1742 reads RAM[0x52] and subtracts one.

- If the result underflows (original value was zero), it calls 0x1780.
- If 0x1780 returns zero, it retries the 0x1742 loop.
- If the result is nonzero, it decrements RAM[0x52], updates the linked page queue using RAM[0x50], RAM[0x51], RAM[0x4E], and RAM[0x4F], then returns the previous queue head in A.

The queue links are stored in internal RAM at 0x7E + page_id. The routine maintains a head/tail-like pair and increments/decrements RAM[0x52]; this is consistent with a page/resource availability queue. The exact semantic label of the resource remains unproven.

### 0x1780, 0x17AC, 0x17D4: page arbitration and retry

These routines select a candidate page from RAM[0x50], load its page into RAM[0x2D]/A0, and inspect status offset 0xFB.

- 0x1780 reads offset 0xFB into A and accepts the current candidate only when ACC.3 is set and ACC.5 and ACC.6 are clear. It then calls 0x1009, delays, calls 0x018D, and returns zero. If the candidate is not ready, it follows the page link at 0x7E + page_id and retries; if it reaches RAM[0x51], it transitions to the alternate candidate path at 0x17AC.
- 0x17AC performs a related check without the ACC.3 requirement: it requires ACC.5 and ACC.6 both clear before calling 0x1009, delaying, calling 0x018D, and returning zero. Otherwise it follows the linked page list; reaching RAM[0x51] returns without acquiring a page.
- 0x17D4 is a third retry path. It selects the same candidate chain and tests bits of the status byte in A. Its exact branch predicate must be read from the individual instruction path; do not treat E3/E5/E6 as persistent global flags or infer the condition from their names. This routine is invoked by the nonzero descriptor path when RAM[0x52] == 0.

The delay is a short software loop (R0=0, NOP, DJNZ); no time unit is inferred.

### 0x1009: discover a usable endpoint on a page

0x1009 selects page RAM[0x2D], derives a high-nibble group from the page ID, and scans offsets 0x80, 0x88, ... 0xF8.

A candidate byte is accepted when (value & 0x7E) == 0x16. The routine then switches to XDATA page 0x80, prepares arguments (R5 = group, R4 = 0, R3 = 1, R2 = 0x80), calls 0x0DB7, restores the original page, and continues scanning.

This is endpoint discovery/initialization on a selected page. The signature is observed in firmware; the endpoint's hardware identity is not established.

### 0x018D and 0x0211: validate and initialize selected page

0x018D rejects any selected page with upper three bits set (page & 0xE0 != 0) by jumping to address zero. For a valid page it selects that XDATA page and calls 0x0211, then updates the linked page queue and increments RAM[0x52].

0x0211 reads status offset 0xFB; if bit 5 of the returned byte (ACC.5) is set it raises internal bit address 0x0A. It calls 0x0DF7 with the selected page, clears offset 0xFB, writes 0x40 to offset 0xFA, then scans endpoint bytes beginning at offset 0x30. It initializes endpoint fields and checks associated flags. This is page/endpoint initialization, not proof of a synth voice register protocol.

### Updated interpretation and limits

The combined path is now clearer:

0x1494 → 0x0E8E → slot scan/status → 0x1456 → 0x1742 → page arbitration → 0x1009/0x018D → 0x16C3

The exact ordering varies by branch: 0x1456 calls 0x1742 before writing reservation metadata and jumping to 0x16C3; 0x0E8E can also return early or enter the status path without reaching 0x1456.

Confirmed:
- candidate slots are scanned and tested using bitmap masks;
- page IDs and linked lists are maintained;
- a selected page's bitmap, counter, metadata, and endpoint table are updated;
- status bits gate retry/acquisition;
- 0x1456 enters the external-interface transaction only after the reservation work.

Not yet confirmed:
- the external controller's chip identity;
- whether a page corresponds to a physical voice, channel, DSP, or transport endpoint;
- which final status transition constitutes successful synthesis-command completion;
- whether the 0x2B page records represent voices, commands, or another resource abstraction.

No function in this chain is labelled Note On or voice-start at this stage.

## 14. External-interface transaction: write sequence and status return (0x15D1, 0x16C3, 0x172F, 0x1740)

This section records the instruction-level evidence recovered by re-downloading the IC4 v1.05 ROM from the research branch, applying the repository's IC4 address descrambler, and regenerating the reachable MCS-51 listing (16,349 decoded instructions). The addresses below are instruction addresses in the descrambled 64 KiB code image.

### 14.1 Entry context and branch into the interface path

The code at 0x16C3 is not an independent subroutine entry. It is reached from the common 0x1494 loader:

- At 0x169E the firmware reads RAM[0x3E] and transfers bit E5 into internal bit flag 0x08.
- At 0x16A4, if E5 is set, execution branches to 0x16C3.
- If E5 is clear, execution calls 0x1742 to acquire a page/resource, clears bit 0x06, and proceeds through the page-selection and transaction setup path.
- The allocator routine 0x1456 also tail-jumps to 0x16C3 after reserving a bitmap bit and updating page metadata.

Thus, the same external-interface setup is reached from more than one loader/resource state. Do not infer a musical event type from the entry alone.

### 14.2 Exact setup and write ordering at 0x16C3–0x172C

The selected page is dynamic: A0 = RAM[0x2D]. All following MOVX @R0,A accesses use this selected page and the low-byte offset in R0.

| PC | Instruction / operation | Effect |
|---|---|---|
| 16C3 | MOV A0, RAM[2D] | Select external XDATA page |
| 16C6–16C8 | R0=FB; A=RAM[3F] | Load control value; ACC.7 is tested |
| 16CA | JNB ACC.7, 16E4 | If bit 7 is clear, skip the read/active-control write |
| 16CD–16CE | Read FB; save old byte in R6 | Preserve previous status/control byte |
| 16CF–16D7 | Build 0x80, optionally OR 0x40 when internal bit-address flag 0x05 is set; write to FB | Active control write is 0x80 or 0xC0 |
| 16D8–16DB | Test bit 3 of the previously read FB | Tests old status, not the just-written value |
| 16DD–16DF | If old FB.3 is set: clear internal bit flag 0x06; set RAM[0x3F]=0x80 | Updates loader state for subsequent branch |
| 16E4–16E5 | Alternative: write 0x00 to FB | Used when the initial ACC.7 test fails |
| 16E6–16EC | Increment R0 to FC; write (RAM[0x28] << 4) & 0xF0 | Mode selector in upper nibble |
| 16ED–16F5 | Add 2 to RAM[0x36:0x37] | Advances the second pointer by two bytes |
| 16F7–16FF | Write RAM[0x3C] and RAM[0x3D] to FE and FF | First pointer/address pair |
| 1700–170C | Derive upper page group from RAM[0x2D]; update internal flag 0x0D; save group in RAM[0x2B] | Page/group metadata |
| 170E–1712 | Set RAM[0x44]=0x70; clear RAM[0x2E] | Prepare helper state |
| 1714–171C | Write RAM[0x36] and RAM[0x37] to offsets 61 and 62 | Second pointer/address pair |
| 171D | Call 0x189D | Builds/loads further transaction data |
| 1720–172C | If internal bit 0x06 is clear, write RAM[0x2F] to F8 and RAM[0x30] to 60 | Two payload bytes are written after helper 0x189D; when bit 0x06 is set these two writes are skipped |

The write order is therefore not simply “payload then trigger”: the firmware first selects the page and writes control/mode and pointer fields, invokes helper 0x189D, and only then conditionally writes the two payload bytes.

0x189D reads mode-indexed configuration bytes beginning at XDATA page 0x28, offset 0x68 + RAM[0x28] (and subsequent offsets), then reads descriptor bytes through the pointer in RAM[0x36:0x37]. It updates internal state and descriptor flags. Its role is a data-preparation helper; the available evidence does not identify a physical sound-chip register map.

### 14.3 Status read/modify/write at 0x172F–0x1741

After the optional payload writes, execution always reaches:

| PC | Instruction | Meaning |
|---|---|---|
| 172D | R0=FD | Select status/handshake offset |
| 172F | MOVX A,@R0 | Read current FD byte |
| 1730–173A | Copy internal bit flags 0x00, 0x01, 0x02 into ACC.0, ACC.1, ACC.2 | Replaces the low three bits with descriptor-derived flags saved earlier by 0x14E8–0x14F3 |
| 173C | CLR ACC.7 | Clear bit 7 in the value to be written back |
| 173E | CLR ACC.6 | Clear bit 6 in the value to be written back |
| 1740 | MOVX @R0,A | Write modified byte back to FD |
| 1741 | RET | Return to caller |

Important 8051 addressing detail: bit addresses 0xE0–0xE7 are bits 0–7 of the accumulator. The operations at 0x1730–0x173E modify the accumulator value read from FD; they are not writes to XDATA addresses 0xE0–0xE7.

This is a read/modify/write acknowledgement or state-normalization step: it preserves FD bits 3–5, replaces bits 0–2 from the descriptor flags, and clears bits 6–7 before writing back. The firmware clearly clears those two high bits in the returned control/status byte. Their hardware names and exact meaning (busy, request, acknowledgement, interrupt, etc.) remain unassigned until corroborated by controller documentation or captured bus traces.

### 14.4 Conditional readback at 0x15D1–0x15D8

This is an earlier branch in the same loader flow, not the continuation immediately after 0x1740:

1. The branch requires internal flag 0x06 to be set.
2. It requires bit E5 of RAM[0x3E] to be set.
3. It selects page RAM[0x3E] & 0x1F.
4. It reads FB; if ACC.3 is set, it skips the readback.
5. Otherwise it reads F8 into R5 and 60 into R6.

This establishes a conditional two-byte readback from the external page. No comparison against expected values occurs at 0x15D1–0x15D8, so this is evidence of data retrieval, not by itself proof of successful command completion.

### 14.5 Reconstructed transaction phases

The evidence supports this conservative sequence:

1. Page selection: A0 <- RAM[2D].
2. Control/status sampling: read FB; branch on its previous bit 3 and internal loader state.
3. Control write: write 0x80 or 0xC0 to FB, or write 0x00 on the alternate branch.
4. Mode and pointer setup: write FC, FE–FF, and 61–62.
5. Data preparation: call 0x189D.
6. Conditional payload transfer: if bit 0x06 is clear, write descriptor bytes to F8 and 60.
7. Status normalization/acknowledgement: read FD, replace low three bits with descriptor flags, clear bits 6 and 7, and write it back.
8. Separate conditional readback path: under the 0x15BF guards, read F8 and 60 only when FB.3 is clear.

The sequence is firmware-confirmed at the instruction level. The semantic interpretation of the external controller's bits and whether the final FD write is the command-acceptance acknowledgement or a general status reset are still hypotheses. No claim is made that this is specifically a synth voice-start command.


## 15. Corrected accumulator-bit interpretation and deeper trace of 0x189D / 0x104F

### 15.1 Critical MCS-51 addressing correction

In the 8051 architecture, direct bit addresses 0xE0–0xE7 are the eight bit-addressable bits of the accumulator SFR A (direct address 0xE0). Therefore:

- JB 0xE5 means test ACC.5 of the current A value.
- JNB 0xE7 means test ACC.7 of the current A value.
- CLR 0xE7 clears ACC.7 in the current accumulator.
- MOV C,0xE5 copies ACC.5 into carry.
- MOV 0xE1,C writes carry into bit-address 0xE1, which is an accumulator bit, not a general RAM flag.

These conditions are data-dependent. They do not denote persistent firmware flags by themselves. Any interpretation of E3–E7 must identify the immediately preceding load/operation that established A.

By contrast, bit addresses 0x00–0x7F map to the bit-addressable internal RAM area 0x20–0x2F. The instructions at 0x14E8–0x14F3 transfer descriptor byte +9 bits 0–2 into internal bit addresses 0x00, 0x01, and 0x02. The later checks JNB 0x00, JNB 0x01, JNB 0x02 in 0x189D therefore refer to persistent internal bit flags.

### 15.2 Confirmed writers of RAM[0x3E] and RAM[0x3F]

The reachable-code cross-reference pass finds these direct writes:

| Address | Destination | Operation |
|---|---|---|
| 0x0E98 | RAM[0x3E] | MOV RAM[3E],A |
| 0x0EE1 | RAM[0x3E] | MOV RAM[3E],A |
| 0x148E | RAM[0x3E] | MOV RAM[3E],A |
| 0x15AC | RAM[0x3E] | MOV RAM[3E],A |
| 0x1699 | RAM[0x3E] | MOV RAM[3E],A |
| 0x16C1 | RAM[0x3E] | MOV RAM[3E],A |
| 0x1498 | RAM[0x3F] | MOV RAM[3F],#0x00 |
| 0x14BD | RAM[0x3F] | MOV RAM[3F],A |
| 0x16DF | RAM[0x3F] | MOV RAM[3F],#0x80 |

This list is from reachable, instruction-aligned code in the current 64 KiB descrambled map. It is a direct-write inventory, not a semantic classification of every value.

RAM[0x3F] is initialized to zero at 0x1498. The conditional path at 0x14B3–0x14BD can set it from a mode-indexed byte at XDATA page 0x20, ORed with 0x80. The interface routine at 0x16C8 tests bit 7 of this value; when the old FB byte has bit 3 set, the code writes 0x80 back into RAM[0x3F] at 0x16DF. Thus RAM[0x3F] is a transaction-control byte whose high bit directly gates the FB control-write branch. Its full semantic name remains unknown.

RAM[0x3E] is a state byte written by the slot/resource paths and the loader. The code at 0x1694–0x1699 clears bit 5 in the value loaded from RAM[0x3E], then stores it back. Later branches test bits of this byte after loading it into A. It is therefore unsafe to describe E5 as a standalone global flag: in these locations it is simply bit 5 of RAM[0x3E]'s current value.

### 15.3 What 0x104F actually does

The reachable instructions show that 0x104F is not the voice-command writer. It is part of page/endpoint discovery and initialization:

1. Load selected page RAM[0x2D] into A0.
2. Derive a page-group value from the high nibble and store it in RAM[0x2B]; internal bit address 0x0D records one mode condition.
3. Read status offset 0xFB.
4. If ACC.5 is clear, read pointer bytes at offsets 0xFE and 0xFF, load DPTR, read/modify/write the pointed byte with mask 0xDF.
5. Scan the page's low-offset control area and clear/initialize entries. The loop is bounded by the firmware's 0x30 guard.
6. Scan endpoint descriptors at offsets 0x80, 0x88, ... 0xF8. A byte is a candidate when (value & 0x7E) == 0x16.
7. On a candidate, switch A0 to page 0x80, prepare group/endpoint arguments, and call 0x0DCE and 0x0DB7; restore the original selected page and continue the scan.
8. At completion, set bits 3 and 4 in status offset 0xFB, write 0xFF to offset 0x70, and return.

The endpoint signature and the page-0x80 helper calls are direct observations. The endpoint's physical identity is still unknown. This routine should be modelled as discovery/initialization, not as proof of a sound-generation command.

### 15.4 Deeper trace of 0x189D

0x189D is called from 0x171D in the interface transaction. Its initial operations build a mode-indexed DPTR in XDATA page 0x28:

- First read: offset 0x68 + RAM[0x28] → RAM[0x41].
- Second read: offset 0x78 + RAM[0x28] → RAM[0x43].
- Third read: offset 0x88 + RAM[0x28] → R3.
- Fourth read: offset 0xA8 + RAM[0x28] → R4.

It then replaces DPTR with the pointer in RAM[0x36:0x37]. Internal bit addresses 0x00–0x02 control three bit-addressable SFR bits:

- if internal bit 0 is set, clear bit address 0xB5;
- if internal bit 1 is set, clear bit address 0xB4;
- if internal bit 2 is set, clear bit address 0xB1.

The routine reads descriptor bytes through the pointer into RAM[0x38], RAM[0x39], RAM[0x3A], and RAM[0x3B], with additional branches that advance the pointer and alter RAM[0x2E]. It also sets the same SFR bits 0xB4, 0xB5, and 0xB1 again at several later points. These are direct writes to bit-addressable SFR space; whether the corresponding P3 pins are being used as GPIO control lines or alternate-function signals requires board-level corroboration.

At 0x19BD, the routine loads DPTR with 0x1BC3 and executes JMP @A+DPTR. This is computed control flow. The current reachability disassembler intentionally stops at indirect jumps, so it cannot yet enumerate the complete mode-dispatch targets or claim that every branch of 0x189D has been decoded. This is now the next focused target: recover the table at 0x1BC3, determine its entry widths and target addresses, then decode each target independently.

### 15.5 Consequences for the emulator

- Represent ACC bits E0–E7 as aliases of the current accumulator, never as persistent global flags.
- Represent bit addresses 0x00–0x02 as persistent internal RAM bits.
- Represent bit addresses 0xB1, 0xB4, and 0xB5 as bit-addressable SFR bits, not ordinary RAM flags.
- Model RAM[0x3E] and RAM[0x3F] as separate state bytes with the writers listed above.
- Keep 0x104F in the page/endpoint initialization subsystem.
- Do not complete the 0x189D model until the computed jump table at 0x1BC3 and its targets are decoded.


## 16. Computed mode dispatch inside 0x189D — table recovered

The computed jump at 0x19BD is now partially resolved from the descrambled ROM bytes.

Control flow immediately before the jump:

- At 0x19A2, A is masked with 0x38.
- If the result equals 0x38, execution takes the separate special path beginning at 0x19A7.
- Otherwise, the value is rotated right once at 0x19BD. For the aligned values 0x00, 0x08, 0x10, 0x18, 0x20, 0x28, and 0x30, this produces offsets 0, 4, 8, 12, 16, 20, and 24.
- DPTR is loaded with 0x1BC3 and `JMP @A+DPTR` dispatches into a table of four-byte entries.

Recovered table:

| Masked input A | Table address | Bytes | Destination |
|---:|---:|---|---:|
| 0x00 | 0x1BC3 | 02 1C 2B 00 | 0x1C2B |
| 0x08 | 0x1BC7 | 02 1C 61 00 | 0x1C61 |
| 0x10 | 0x1BCB | 02 1E DD 00 | 0x1EDD |
| 0x18 | 0x1BCF | 02 22 4C 00 | 0x224C |
| 0x20 | 0x1BD3 | 02 23 01 00 | 0x2301 |
| 0x28 | 0x1BD7 | 02 23 74 00 | 0x2374 |
| 0x30 | 0x1BDB | 02 23 74 00 | 0x2374 |

Each entry begins with an 8051 LJMP (opcode 0x02) followed by a 16-bit destination and a trailing zero byte. The computed jump therefore lands on the LJMP instruction, which transfers control to the corresponding handler. Inputs whose masked value is 0x38 do not use this table; they take the separate 0x19A7 path.

This resolves the dispatch destinations but not the full semantics of each handler. The next reverse-engineering pass must disassemble each target with instruction-aligned control flow, trace its pointer accesses and P3-bit writes, and compare the common data-path operations. The target list is now grounded in the actual ROM bytes rather than inferred from nearby code.


## 17. First instruction-aligned decode of the 0x1BC3 handlers

The seven table destinations were decoded independently from the descrambled IC4 bytes. This section records control/data-flow facts only; handler names are descriptive working labels, not claimed hardware semantics.

### 17.1 0x1C2B — descriptor gate and dispatch

At entry, bit address 0x0A selects an alternate path. On the ordinary path, the routine derives DPTR = RAM[0x36:0x37] + 3, applies the descriptor bit flags 0x00–0x02 to SFR bits 0xB5/0xB4/0xB1, reads one XDATA byte, restores those SFR bits, and tests bit 3 of the byte.

- If bit 3 is clear, it advances the pointer, saves it to RAM[0x36:0x37], and jumps to 0x19C2.
- If bit 3 is set, it jumps to 0x224C.

The branch is therefore based on a byte read through the descriptor pointer; it is not a persistent global status flag.

### 17.2 0x1C61 — descriptor-field transfer and table-driven transformation

The handler saves RAM[0x36:0x37] as DPTR, applies the three descriptor-controlled SFR strobes, then reads a run of bytes through MOVX A,@DPTR into A/R2/R3/R4/R7/R6/R5. It saves the advanced pointer back to RAM[0x36:0x37].

It then uses R1 = RAM[0x2E] as an indirect XDATA destination and writes the fields into a record/buffer. The record layout is not a simple byte-for-byte copy: the fourth field is conditionally merged with existing low three bits, one field is masked with 0x7F, and later fields are copied separately. The path consults XDATA 0x2067 and ROM tables beginning at 0x11F0, 0x1288, and 0x1308, then reaches a shared continuation at 0x1EDD through the branch at 0x1E37.

The table-derived values and the complete loop/exit conditions remain to be modelled. In particular, do not infer musical parameter names from the table indices.

### 17.3 0x1EDD — record construction and external-window output

This handler begins by clearing RAM[0x3E], copies the descriptor pointer into DPTR, applies the three descriptor-controlled SFR strobes, and reads a sequence of descriptor bytes into R2/R3/R5/R6/F0/R4/R7. It writes a record through MOVX @R1,A, with R1 initially loaded from RAM[0x2E]. Several fields are transformed using current state (including RAM[0x30], RAM[0x3F], RAM[0x40], RAM[0x41], RAM[0x43], and RAM[0x3E]) and ROM lookup tables at 0x1288 and 0x1308. The code also calls helpers 0x2381 and 0x1848.

A confirmed external write sequence occurs at 0x20CC–0x210B. It uses MOV DPTR,#0x8000 and MOVX writes to four consecutive XDATA addresses, 0x8000–0x8003:

- Optional block, emitted only when internal bit address 0x0A is set: byte 0 = RAM[0x2B] - 2; bytes 1–3 are read from the record area relative to RAM[0x2E] (the third is masked to three bits, with a conditional ACC.7 adjustment).
- Second block: [RAM[0x2B], R5, R6, R7].
- Third block: [RAM[0x2B] - 1, R2, R3, R4].

The second and third blocks are emitted on the ordinary path regardless of the optional-block condition. The code then jumps to 0x19C2. If the alternate branch at 0x2092 is taken, it instead prepares R2=0 and calls 0x0DB7 with A0=0x80 before restoring A0 from RAM[0x2D].

This is the strongest current evidence that the table-dispatched descriptor machinery feeds a separate external XDATA device/window. The firmware proves writes to 0x8000–0x8003; it does not identify the receiving IC or the semantic meaning of the four bytes. Existing MAME no-op mappings for this range are emulator mapping evidence, not proof that the physical hardware ignores the writes.

### 17.4 0x224C — page-0x80 endpoint operation

This handler can divert immediately to 0x1BE2 when internal bit address 0x08 is set. Otherwise it reads three bytes from the descriptor pointer, stores one field in the record area at RAM[0x2E], applies the descriptor SFR strobes, and prepares the page-0x80 endpoint operation.

It selects A0=0x80, derives a group value from RAM[0x2B], and under the relevant mode conditions writes a short control/argument block through MOVX @R0. It then calls 0x0DB7, restores A0 from RAM[0x2D], and jumps to 0x19C2. The call and page selection establish an endpoint operation, but do not establish the endpoint's physical identity.

### 17.5 0x2301 — record initialization plus endpoint dispatch

When internal bit address 0x0A is clear, the handler walks the record area in eight-byte steps and fills selected entries with 0x38; otherwise it sets RAM[0x2E] to 0xF8. It then reads descriptor bytes through RAM[0x36:0x37], stores fields beginning at offset 0xF9 of the indirect XDATA area, and merges the low three bits of an existing field with the descriptor's low three bits.

The routine calls 0x2128 and 0x21B7, conditionally sets ACC.7 based on internal bit 0x0D, derives an endpoint/group argument from RAM[0x2B], selects A0=0x80, calls 0x0DB7, restores A0 from RAM[0x2D], and jumps to 0x19CD. This is a second distinct page-0x80 endpoint path; the exact payload semantics are not yet known.

### 17.6 0x2374 — pointer advance

This short handler increments the 16-bit pointer in RAM[0x36:0x37] by one, including carry into the high byte, then jumps to 0x19C2. It is a descriptor-iteration helper, not an independent peripheral-write sequence.

### 17.7 0x19A7 — special descriptor-record path

The special branch for masked mode value 0x38 writes the current accumulator byte to XDATA through R1 = RAM[0x2E], increments DPTR, saves DPTR back to RAM[0x36:0x37], advances RAM[0x2E] by eight, increments RAM[0x2B], and decrements RAM[0x2C]. If the loop counter remains nonzero it jumps back to 0x1986; otherwise it returns.

This path advances a repeated eight-byte record/descriptor sequence. It is not one of the seven four-byte LJMP table entries.

### 17.8 Current interpretation boundary

The handler family now contains three visibly different operation classes:

1. Descriptor reads and transformed record construction in the indirect XDATA area addressed from RAM[0x2E].
2. Explicit external-window writes to XDATA 0x8000–0x8003 in the 0x1EDD path.
3. Page-0x80 endpoint/control operations through A0=0x80 and helper 0x0DB7 in the 0x224C and 0x2301 paths.

The next required step is to trace the caller-provided values of RAM[0x2E], RAM[0x2B], RAM[0x2C], RAM[0x36:0x37], and internal bits 0x08/0x0A/0x0D across real entry paths. Then compare these writes against the board-level bus wiring or captured hardware traffic. Until that is done, 0x8000–0x8003 is an identified external XDATA write window, not a named sound-chip register bank.


## 18. Shared four-byte external write helper and eight-byte record iteration

### 18.1 0x0DB7 writes the same 0x8000–0x8003 window

The helper at 0x0DB7 is short and instruction-aligned:

```asm
0DB7  MOV R0,#0x00
0DB9  MOV A,R5
0DBA  MOVX @R0,A
0DBB  MOV A,R2
0DBC  INC R0
0DBD  MOVX @R0,A
0DBE  MOV A,R3
0DBF  INC R0
0DC0  MOVX @R0,A
0DC1  MOV A,R4
0DC2  CLR 0xE6
0DC4  INC R0
0DC5  MOVX @R0,A
0DC6  CLR 0x0C
0DC8  JNB 0xE7,0x0DCD
0DCB  SETB 0x0C
0DCD  RET
```

Callers select A0=0x80 before entering this helper. Since R0 starts at zero, the four MOVX writes target XDATA 0x8000, 0x8001, 0x8002, and 0x8003 in order. The packet is:

- 0x8000 = R5
- 0x8001 = R2
- 0x8002 = R3
- 0x8003 = R4 with ACC.6 cleared immediately before the write

After the write, internal bit address 0x0C is cleared and then set only if ACC.7 of the modified R4 value is set. This is a software copy of the outgoing fourth byte's bit 7. The companion helper 0x0DCE uses it as protocol phase state; it is not established as a hardware acknowledgement.

This independently confirms that the 0x8000–0x8003 range used directly by 0x1EDD is also the four-byte write window used by the page-0x80 helper. The repeated four-byte width is strong evidence of a shared external protocol, but not enough to name the receiving IC or decode the packet fields.

### 18.2 0x1BEF and 0x1BE2 — two distinct special branches

The bit-0x0A alternate edge from 0x1C2B reaches 0x1BEF. That routine reads four bytes through the descriptor pointer, advances and saves the pointer, then writes a four-byte record through R1=RAM[0x2E]:

`[0x38, R2, R3, R4]`

It then jumps to 0x19C2. This is a fixed-type record construction branch, distinct from the ordinary 0x1C2B test of descriptor byte +3 bit 3.

The bit-0x08 edge from 0x224C reaches 0x1BE2. That path advances RAM[0x36:0x37] by four and jumps to 0x19C2; it skips the four-byte descriptor item rather than dispatching it through the ordinary endpoint path.

### 18.3 0x19C2 is the common eight-byte record-stride loop

The common continuation at 0x19C2 performs:

1. RAM[0x2E] += 8;
2. RAM[0x2B] += 1;
3. DJNZ RAM[0x2C], 0x1986;
4. RET when the loop counter reaches zero.

This establishes an eight-byte stride in the indirect record/buffer area and a parallel incrementing index in RAM[0x2B]. The descriptor pointer RAM[0x36:0x37] is advanced separately by each handler (for example +1, +3, or +4); it is not automatically advanced by 0x19C2.

### 18.4 Updated hardware-interface boundary

Two code paths now independently emit four-byte writes to the same external XDATA window:

- 0x1EDD uses direct DPTR writes to 0x8000–0x8003, emitting two ordinary blocks and one conditional block.
- 0x0DB7 uses A0=0x80 plus R0=0..3 to write [R5, R2, R3, R4 & 0xBF].

The 0x224C and 0x2301 handlers prepare arguments and call 0x0DB7. This unifies the previously separate observations into one external four-byte transport window. The device identity, command/address interpretation, timing, and acknowledgement semantics remain open.


## 19. Decoding the 0x1EDD packet fields and loop context

### 19.1 Descriptor input fields at 0x1EDD entry

The handler reads five consecutive bytes from the descriptor pointer (after the three P3 strobes have been applied):

- first byte -> R2
- second byte -> R5
- third byte -> R6
- fourth byte -> F0
- fifth byte -> R4

The descriptor pointer is then saved back to RAM[0x36:0x37]. The fifth input byte is subsequently transformed together with F0; these incoming register assignments should not be confused with the final packet fields, because R3/R4/R5/R6/R7 are modified later.

### 19.2 Final field preparation before the writes

The instruction sequence around 0x2085–0x20C4 performs these operations:

1. Copies direct IRAM byte 0x04 into R2 (address 0x04 is register-bank-0 R4; this is an absolute direct address, not a claim about the currently selected register bank), then derives R4 from F0 using SWAP A followed by RR A. R3 is the high portion of this transformed value: R3 = R4 & 0xF8.
2. Reads the byte at XDATA address RAM[0x2E] through R1. If bit 2 of that byte is clear, it takes the alternate path at 0x210F. If bit 2 is set, R2 is transformed by SWAP/RL and mask 0x1F, and R4 is masked to its low three bits.
3. If RAM[0x3E] is nonzero, it becomes R5; R6 is derived from R3 using RLC and mask 0xFC; R7 is derived from R4 using RLC; R3 and R4 are then cleared. If RAM[0x3E] is zero, R5/R6/R7 are all cleared.
4. Internal bit 0x0D controls whether internal bit 0x0C is set and whether ACC.7 is set in the outgoing R4/R7 fields. ACC.7 here is a transient bit of the accumulator value being prepared, not a persistent flag.

The alternate branch at 0x210F instead sets R2=0, masks R4 to three bits, conditionally sets its ACC.7 bit based on internal bit 0x0D, selects A0=0x80, and calls 0x0DB7.

### 19.3 Exact three-packet sequence at 0x8000–0x8003

When internal bit 0x0A is set, the handler emits an additional packet:

- 0x8000 = RAM[0x2B] - 2
- 0x8001 = XDATA[RAM[0x2E] - 0x0F] from the currently selected A0 page
- 0x8002 = XDATA[RAM[0x2E] - 0x0E] from the currently selected A0 page
- 0x8003 = (XDATA[RAM[0x2E] - 0x0D] & 0x07), with ACC.7 conditionally set when internal bit 0x0C is set

The source offsets follow from: A=RAM[0x2E], CLR C, SUBB A,#0x10, INC A, then R0 is used for three consecutive MOVX reads. This is a read from the selected page, not from absolute XDATA page zero unless the caller selected that page.

The handler then always emits the second packet:

- 0x8000 = RAM[0x2B]
- 0x8001 = R5
- 0x8002 = R6
- 0x8003 = R7

And the third packet:

- 0x8000 = RAM[0x2B] - 1
- 0x8001 = R2
- 0x8002 = R3
- 0x8003 = R4

The second and third packets are written as direct DPTR MOVX stores to four consecutive addresses. This exact mapping supersedes the earlier abbreviated description that did not state the source offsets of the optional packet.

### 19.4 Caller initialization and iteration variables

At the visible setup path beginning at 0x1700, the firmware derives RAM[0x2B] from the high nibble of RAM[0x2D], clears RAM[0x2E], sets RAM[0x44]=0x70, and reads the initial descriptor-pointer bytes from the selected XDATA page at offsets 0x61 and 0x60 into RAM[0x36:0x37]. It then calls 0x189D, which performs the descriptor/mode dispatch.

Thus, in this entry path:

- RAM[0x2D] is the selected XDATA page/bank selector.
- RAM[0x2B] starts as (RAM[0x2D] & 0x0F) shifted into the high nibble, and increments once per eight-byte record.
- RAM[0x2E] is the output-record offset and starts at zero.
- RAM[0x36:0x37] is the descriptor-stream pointer loaded from page offsets 0x61/0x60.
- RAM[0x2C] is the remaining-record loop counter; its exact initializer is outside this 0x1700 setup slice and must be traced at the caller above it.

The 0x19C2 continuation advances RAM[0x2E] by eight and increments RAM[0x2B], then decrements RAM[0x2C]. The descriptor pointer is advanced separately by each handler according to the number of bytes consumed.

### 19.5 Remaining uncertainty

This gives a byte-accurate software-level packet layout and the immediate source fields. It still does not identify whether the external receiver interprets the first byte as a voice/channel/address, whether the remaining bytes are data/flags, or whether the write window is memory-mapped to a dedicated IC, FPGA/CPLD, or glue logic. That requires the board schematic/chip-pin trace or captured bus activity.


## 20. Descriptor-loop cardinality and sentinel handling

### 20.1 The pass is explicitly bounded to sixteen records

The instruction-aligned setup at 0x196B–0x197B establishes:

- A = RAM[0x2B] & 0x0F
- SWAP A; RR A; ORL A,#0x80
- RAM[0x2E] = 0x80 | ((RAM[0x2B] & 0x0F) << 3)
- RAM[0x2C] = 0x10
- RAM[0x36:0x37] = the current descriptor pointer from DPTR

The common continuation at 0x19C2 advances RAM[0x2E] by eight, increments RAM[0x2B], and executes DJNZ RAM[0x2C],0x1986. Therefore this pass has a hard count of sixteen iterations, with one eight-byte record stride per completed iteration. This is a firmware constant, not an estimate based on a table's apparent size.

The loop body begins at 0x1986 by restoring DPTR from RAM[0x36:0x37], then reads the next descriptor/control byte. The handler-specific path advances RAM[0x36:0x37] by the number of descriptor bytes it consumes; the common loop does not impose a fixed descriptor-byte stride.

### 20.2 End markers and special 0x38 records

At 0x199C the fetched byte is compared with 0xFF. The sentinel takes the separate 0x19E1 path rather than entering the 0x1BC3 dispatch table.

For non-0xFF values, the firmware masks A with 0x38 and compares it to 0x38:

- A masked value of 0x38 takes the special 0x19A7 record path.
- Other values are rotated right once and used as the computed offset into the LJMP table at 0x1BC3.

This makes 0xFF and the 0x38 class structurally distinct control values: 0xFF is an end/sentinel branch, while 0x38 is a valid special record class that is written into the record area and advances the eight-byte output slot.

### 20.3 Interpretation of the loop counter

RAM[0x2C] is initialized to exactly 16 at 0x1975 and decremented once at 0x19C2 after each completed record. The routine can also exit early through the 0xFF sentinel path. Consequently, the normal maximum is sixteen record slots, but a sentinel can terminate processing before all sixteen have been visited.

The current code establishes record count and stride, but does not yet prove that all sixteen slots correspond one-to-one with physical voices. That mapping still depends on the meaning of the group/index byte RAM[0x2B] and the receiver's interpretation of the emitted packets.


## 21. Selected page and the sixteen output-slot addresses

The caller-side path at 0x1614–0x1618 sets RAM[0x2D] = RAM[0x3E] & 0x1F. At 0x16C3 the firmware writes RAM[0x2D] to SFR A0, selecting the XDATA page used by subsequent MOVX @R0/@R1 accesses.

At 0x1700, the group/index initialization is exactly:

- A = RAM[0x2D]
- SWAP A
- clear internal bit 0x0D; set it if original A.0 (RAM[0x2D].0) was set
- ANL A,#0xF0
- RAM[0x2B] = A

Therefore RAM[0x2B] is not the high nibble of RAM[0x2D]. It is the low nibble of RAM[0x2D], shifted into the high nibble: RAM[0x2B] = (RAM[0x2D] & 0x0F) << 4.

The slot-base calculation at 0x196B–0x1973 then gives:

RAM[0x2E] = 0x80 | ((RAM[0x2B] & 0x0F) << 3)

Because RAM[0x2B] begins with a zero low nibble and increments once per record, the sixteen consecutive output record offsets are:

0x80, 0x88, 0x90, 0x98, 0xA0, 0xA8, 0xB0, 0xB8,
0xC0, 0xC8, 0xD0, 0xD8, 0xE0, 0xE8, 0xF0, 0xF8.

Each slot is eight bytes wide. This is an exact address-space result from the arithmetic and loop, not a guess about the semantic identity of the slots. The selected XDATA page is RAM[0x2D], so the effective record locations are page RAM[0x2D], offsets 0x80 through 0xF8.

This also clarifies why the four-byte packet's first byte changes as RAM[0x2B], RAM[0x2B]-1, or RAM[0x2B]-2: it is a group/index value derived from the selected page's low nibble and advanced with the slot iteration. Whether the external receiver calls this a voice number, channel, part, or address remains unproven.


## 22. 0x0DB7 is a shared packet-output primitive, not a descriptor-only routine

A fresh reachable-code cross-reference from the reset and interrupt entries found twelve direct call sites to 0x0DB7:

0x02C0, 0x0A4F, 0x0B53, 0x0D07, 0x0E1A, 0x0E67, 0x1045, 0x110A, 0x26C9, 0x26DE, 0x2767, and 0x277E.

This changes the interpretation of the helper: 0x0DB7 is a shared four-byte packet-output primitive used by multiple firmware subsystems. The descriptor handlers at 0x224C/0x2301 are only two of its callers. The exact four stores remain [R5, R2, R3, R4 & 0xBF], followed by the internal bit-0x0C update derived from ACC.7.

### 22.1 A confirmed sixteen-packet initialization loop at 0x02A9–0x02C6

This caller constructs a simple packet and emits it sixteen times:

- It derives R5 = (RAM[0x2D] & 0x0F) << 4.
- It chooses R4 = 0x00 or 0x80 according to bit 0 of RAM[0x2D].
- It clears R2 and R3.
- It sets R6 = 0x0F and selects A0=0x80.
- It calls 0x0DB7, increments R5, and executes DJNZ R6 back to the call.

Because DJNZ tests after decrement, the body executes sixteen times, with R5 taking the consecutive values base+0 through base+15. Each iteration writes [R5, 0, 0, R4] to XDATA 0x8000–0x8003. It restores A0 from RAM[0x2D] after the loop.

This independently corroborates a sixteen-entry indexed external command space. It also matches the same group-base arithmetic used by the descriptor pass, but it does not prove that the entries are sixteen audio voices; they may be channels, slots, endpoints, or another indexed hardware resource.

### 22.2 Endpoint-discovery caller at 0x1045

The endpoint-discovery path prepares:

- R5 = RAM[0x2B]
- R2 = 0x80
- R3 = 0x01
- R4 = 0x00, with ACC.7 conditionally set from internal bit 0x0D

It selects A0=0x80, calls 0x0DB7, then restores A0=RAM[0x2D]. This is a different packet class from the bulk zeroing loop and confirms that the helper's four fields are caller-defined arguments, not a fixed descriptor format.

### 22.3 Other callers show distinct packet sources

The remaining callers include:
- 0x0E67, which prepares a mostly zero packet and conditionally changes the high bit of the fourth field.
- 0x0E1A and 0x110A, which prepare control values after calls to 0x0DCE.
- 0x0A4F, 0x0B53, and 0x0D07, which assemble fields from XDATA records and state before calling the helper.
- 0x26C9/0x26DE and 0x2767/0x277E, which load packet fields from code-memory tables and emit pairs of packets; the latter pair complements the table bytes before transmission.

The call-site survey is limited to the 16,349 instruction-aligned instructions reachable by the current static disassembler from reset/interrupt roots. Computed-jump destinations and indirect control flow may reveal additional callers after full control-flow recovery.


## 23. Companion helper 0x0DCE exposes the packet handshake/phase mechanism

The helper at 0x0DCE does not simply send another packet. It compares ACC.7 of incoming R4 with internal bit address 0x0C:

- If R4.7=0 while bit 0x0C=1, it clears bit 0x0C and writes 0x40 to XDATA offset 3.
- If R4.7=1 while bit 0x0C=0, it sets bit 0x0C and writes 0xC0 to XDATA offset 3.
- If the two states already agree, it skips this control write.

When the phase differs, the helper writes offset 3 and then performs one pre-packet read from offset 2. It then always writes the caller's R5 to offset 0, followed by reads of offsets 1, 2, and 3 into R2, R3, and R4. There is no read from offset 4 in this instruction sequence, and R5 is not read back: it remains the caller-supplied value.

The companion sequence therefore uses the fourth packet byte's bit 7 as a phase/state selector. 0x0DB7 writes the packet with bit 6 cleared and mirrors bit 7 into internal bit 0x0C; 0x0DCE conditionally changes the offset-3 control value between 0x40 and 0xC0 when the requested phase differs, performs the pre-packet offset-2 read, and then refreshes R2/R3/R4 from offsets 1/2/3.

This is substantially stronger evidence for a stateful external protocol than a bare four-byte memory write. It establishes a toggle/phase-controlled sequence with a control strobe at offset 3 and a pre-packet read from offset 2. It does not prove whether that read is an acknowledgement or identify the receiving device as a sound generator, register bridge, or another controller.

The direct reachable call sites to 0x0DCE are 0x0E08, 0x10F0, 0x26FD, 0x271C, 0x279D, and 0x27BF. The exact complete caller set should be regenerated after the next CFG pass; this list is not treated as exhaustive.


## 24. The 0x26AA–0x27xx path is a 256-index, six-byte-per-index write/readback test

The code around 0x26AA provides the clearest explanation yet for the 0x8000 protocol. It selects A0=0x80, calls 0x0E21 to establish the control state, sets DPTR=0 (code-memory source), and initializes R5=0 as the external index.

### 24.1 Normal-pattern write pass

For each R5 value, the routine reads six consecutive bytes from code memory with MOVC and emits two packets through 0x0DB7:

- phase 0 packet: [R5, code[DPTR+0], code[DPTR+1], code[DPTR+2] & 0x07]
- phase 1 packet: [R5, code[DPTR+3], code[DPTR+4], 0x80 | (code[DPTR+5] & 0x07)]

DPTR advances by six bytes per R5 index. R5 is decremented after each pair, starting at 0x00 and wrapping through 0xFF, 0xFE, ... 0x01. DJNZ therefore visits all 256 possible index values exactly once. The source span is 256 * 6 = 1536 bytes (code addresses 0x0000–0x05FF).

### 24.2 Normal-pattern readback verification

The next pass resets DPTR=0 and reads the same two phases through 0x0DCE for each R5 index. Returned R2/R3/R4 values are compared against the corresponding three code-memory bytes; the third byte is compared only in its low three bits because the high bit is used as the phase selector. On a phase transition, 0x0DCE also performs its pre-packet read at offset 2; it does not read offset 4.

Each mismatch branches to a JNZ instruction that jumps to itself, permanently trapping the firmware at that check. The routine therefore treats a readback mismatch as a fatal test failure, not as a retry/poll loop.

### 24.3 Complement-pattern write and readback

The following pass repeats the same 256-index / six-byte pattern with every source byte complemented before transmission. It then performs the matching readback comparison against the complemented code-memory bytes.

For the first six source bytes, the normal pattern is:
[02, EB, 32, FF, FF, FF]

The complement pattern is:
[FD, 14, CD, 00, 00, 00]

The low three bits of each third byte are the data portion; bit 7 distinguishes the two phases. The routine's repeated structure applies this to the full 1536-byte span, not just the first six bytes.

### 24.4 What this establishes

The firmware implements an indexed external data path with:

- 256 distinct index values in R5;
- six data bytes per index, transferred as two three-byte phases;
- phase selection carried in bit 7 of the third byte;
- a control/strobe interaction at XDATA offset 3 using 0x40/0xC0;
- write of the index at offset 0 and readback of offsets 1–3 through 0x0DCE (with a pre-packet offset-2 read on phase transitions);
- full write/readback tests using both normal and complemented patterns.

This is strong evidence for a 256 x 6-byte external storage/register space or a hardware interface that emulates one. It is not yet proof that the space is audio-parameter RAM: the code is executing a diagnostic pattern test, and the actual receiver IC and its role still require board-level evidence.


## 25. The 256 x 6-byte test is called during system initialization

The direct call-site scan found one reachable call to the test routine at 0x26A2: address 0x374E executes LCALL 0x26A2.

The caller at 0x3700 is part of the system initialization sequence: it initializes MIDI/serial-related state, performs setup calls, conditionally updates interrupt-control state, calls 0x26A2, then continues with initialization routines at 0x00F8, 0xB56C, 0x5EF9, 0xB5A9, and 0x6433.

At 0x26A2 the routine:
- pushes the current interrupt-enable SFR (0xA8);
- writes zero to SFR 0xA8, disabling interrupts during the test;
- calls 0x0E3A to prepare the external interface;
- selects A0=0x80 and performs the normal-pattern write/readback pass;
- performs the complemented-pattern write/readback pass;
- restores the saved interrupt-enable SFR with POP 0xA8 and returns.

This context strongly classifies the 256 x 6-byte operation as a boot/system-initialization hardware test, rather than a normal per-note or per-voice update. It validates an external indexed memory/register interface before the rest of initialization proceeds. The exact physical device remains unidentified.


## 26. A second 0x8000 transaction path performs indexed read/modify/write

The path at 0x0B3F–0x0BCD branches on bit 2 of the current record-control byte XDATA[RAM[0x2E]]:

- If bit 2 is clear, it emits a normal four-byte packet through 0x0DB7 with R5=RAM[0x2B] and the caller-prepared R2/R3/R4 values.
- If bit 2 is set, it enters 0x0B5C and performs a direct read/modify/write transaction against the 0x8000 window.

The 0x0B5C path is:

1. Select A0=0x80.
2. Compare internal bit 0x0D (requested phase) with bit 0x0C (remembered phase). If they differ, update bit 0x0C, write 0x40 or 0xC0 to XDATA offset 3, and read offset 2. The returned value is not retained by this routine.
3. Write RAM[0x2B]-1 to XDATA offset 0, then read offsets 2 and 3.
4. Form the two's-complement of the existing offset-2 / low-three-bits-of-offset-3 value, add the caller's R3/R4 value, and constrain the result. This is an arithmetic read/modify step, not a blind packet copy.
5. Write RAM[0x2B] to offset 0, then write a newly encoded value to offset 1, transformed R3 to offset 2, and transformed R4 to offset 3. R4.7 is conditionally set from internal bit 0x0D; ACC.6 is cleared before the final write.
6. Restore A0=RAM[0x2D].

This establishes a second, stateful transaction style on the same external window: the firmware can select one index, read existing data, compute a delta, and write a transformed value under the next index. The use of RAM[0x2B]-1 for the read phase and RAM[0x2B] for the write phase is explicit in the instruction stream.

The relationship between this indexed delta update and the 256 x 6-byte boot diagnostic is now a key target. Both use the same XDATA offsets 0–3 and phase-control bits; the pre-packet read at offset 2 is the only extra read in the 0x0DCE phase-change path. The semantic meaning of the indexed values (voice, Part, parameter, or another hardware resource) remains unassigned until this path is connected to its callers and the 0x7Cxx record fields.


## 27. The eight-byte slot records feed a three-byte update/interpolation path

The scanner path around 0x0849–0x0899 derives an eight-byte slot base in RAM[0x2E] from an index in RAM[0x2B]. It checks slot status fields and dispatches work according to flags in the record. One confirmed branch at 0x08A9 reads slot offset +4; if ACC.7 is set, it calls 0x0C59.

At entry to 0x0C59, R1 still points to slot offset +4. The routine then:

1. Reads the current slot's three-byte value from offsets +1, +2, and +3 into R5, R6, and R7 (R7 is masked to three bits).
2. Reads a second three-byte value from offsets +9, +10, and +11 into RAM[0x3A], RAM[0x3B], and RAM[0x3C]. These are the corresponding +1..+3 fields of the next eight-byte slot.
3. Subtracts the current triple from the next triple with borrow propagation, producing a three-byte delta.
4. Reads a scale/control byte at slot offset +12 and uses MUL AB operations to scale the delta. Internal bit 0x03 selects a sign/negation path.
5. Adds the scaled delta to the current triple, updates the slot's +1..+3 fields, and conditionally clears bit 7 of slot offset +4 based on a flag at offset +13.
6. Selects A0=0x80, sets R5=RAM[0x2B], prepares R2/R3/R4 from the updated triple (with the low three bits of R4 kept separate from the other flags), and calls 0x0DB7 to emit the indexed packet. It then restores A0=RAM[0x2D].

This is consistent with a fixed-point interpolation/slew operation between adjacent eight-byte records, but the exact semantic label of the scale byte and the record pair is not yet proven. The key confirmed relationship is that the packet emitted to the external interface is derived from the current slot's three-byte state, the next slot's three-byte state, and a scale/control byte at +12.

This gives a concrete path from the 16-slot record buffer to the external 0x8000 packet writer. The next step is to trace who populates slot offsets +1..+4 and +9..+13, then compare those writes with the 24-byte records at 0x7C15 + 0x18*index and with MIDI note/controller events.


## 28. Current neutral field map for the eight-byte slot array

The currently observed accesses support this provisional layout for each slot at base S = RAM[0x2E] + 8*n. These are access roles, not semantic parameter names:

| Offset | Confirmed use |
|---|---|
| +0 | Status/class byte; scanner tests masks 0x38 and 0x10 |
| +1 | First byte of the three-byte value sent to the external packet interface |
| +2 | Second byte of that value |
| +3 | Third byte; low three bits are data, while high bits participate in flags/phase handling |
| +4 | Control/flag byte; bit 7 gates the 0x0C59 update path |
| +5, +6 | Not yet assigned from the current trace |
| +7 | Compared with a value read from page 0x20 and passed through helper 0x1848 |
| +8 | Next slot base (because the stride is eight bytes) |
| +9..+11 | Next slot's +1..+3 triple, used as the second endpoint of the delta calculation |
| +12 | Scale/control byte used by the MUL AB path |
| +13 | Additional flag/compare byte used when deciding whether to clear bit 7 at current slot +4 |

The +9..+13 references are cross-slot reads: they belong to the next eight-byte slot, not to extra fields inside the current slot. This is why the 0x0C59 routine can compute a transition between adjacent slots.

The slot array is therefore a separate structure from the 24-byte records at 0x7C15 + 0x18*index. Their relationship is still unproven; do not merge these two layouts in the emulator data model yet.


## 29. Slot service routine 0x0A57 connects the scanner to the packet path

The reachable cross-references show 0x0A57 is entered from two places:

- 0x087B, after the slot scanner finds status class 0x10 in the current slot's status byte;
- 0x0DB1, after a helper has written a new value to slot offset +1, set internal bit 0x09, and prepared the slot for servicing.

At entry, 0x0A57 reads slot +1 into F0 and slot +4 into R4. If +4 is nonzero, it reads a comparison value from XDATA page 0x20 at offset 0x40 + RAM[0x30], then compares that with slot +7. A mismatch calls helper 0x1848 and sets internal bit 0x09.

The routine then examines slot +3 and +2, branches on their flag bits, and either:
- prepares R2/R3/R4 and jumps to the indexed update path at 0x0B3F;
- updates slot-derived values through helper 0x1848;
- or loads a three-byte value and jumps to the shared continuation at 0x0BD1.

The 0x0B3F path can emit a packet through 0x0DB7 or take the direct read/modify/write path at 0x0B5C. Thus 0x0A57 is a confirmed service/transform stage for the eight-byte slot array, and the slot scanner reaches the external packet interface through it.

The exact meaning of the XDATA 0x20:0x40+RAM[0x30] comparison and the slot flags remains open. It is not yet safe to call these fields pitch, envelope, note, or voice status.


## 30. MIDI Note On reaches the four Performance Parts and the external packet path

The instruction path from the MIDI channel-voice parser is now connected to the descriptor/packet machinery.

### 30.1 Parsed MIDI event fields

At 0x57A8 the parser saves:
- original status byte from R7 into RAM[0x60];
- note number from R5 into RAM[0x61];
- velocity from R3 into RAM[0x62];
- channel nibble into RAM[0x63].

It then normalizes RAM[0x60] to the status high nibble (0x09 for Note On, 0x08 for Note Off).

For Note On with nonzero velocity, the path at 0x57EA increments the active-note counter at XDATA 0x3039 and jumps to the event-dispatch routine at 0x593D. Note On with zero velocity follows the release/Note-Off handling path.

### 30.2 Four Performance-Part dispatch flags

At 0x593D the firmware reads XDATA 0x7BD5 and sets a mask across internal bits 0x2F–0x32. The exact mapping observed in the branch tree is:

- 0x7BD5 = 1: set bits 0x2F and 0x30.
- 0x7BD5 = 2: set bits 0x2F, 0x30, and 0x31.
- 0x7BD5 = 3: set bits 0x2F, 0x30, 0x31, and 0x32.
- Other values in the tested branch path: set only bit 0x2F.

For each set bit, 0x593D calls 0x5671 with R7 set to 0x0C, 0x0D, 0x0E, or 0x0F respectively; R5 receives the normalized status nibble, R3 receives the note number, and RAM[0x67] receives velocity. These are zero-based Part indices 12–15, corresponding to Parts 13–16 in one-based manual terminology.

This is a direct code-level link between the four Performance Part blocks and the event dispatcher. The value at 0x7BD5 controls a cumulative enable mask, but its user-facing parameter name is not assigned here.

### 30.3 Note On dispatch to 0x4256

Within 0x5671, the Note On status path (R5=0x09) preserves the Part index, note, and velocity. Under the routine's state gates, it calls 0x4256 with:

- R7 = Part index (0x0C–0x0F)
- R5 = note number
- R3 = velocity

This is the input contract of 0x4256 confirmed from both its caller and its own register saves at entry.

### 30.4 0x4256 to descriptor loader to external device

The 0x4256 routine calculates the per-Part 24-byte record address using 0x7C15 + 0x18 * PartIndex, updates associated working records, and prepares descriptor pointers in RAM[0x29:0x2A] from XDATA 0x2B98. It then calls 0x1494 at multiple points (including 0x4403, 0x442C, 0x4455, 0x4467, and 0x44A6).

The 0x1494 loader consumes those descriptor pointers and reaches the 0x189D / 0x1BC3 dispatch machinery. The decoded handlers construct the external four-byte transactions described in sections 17–24, including the writes through 0x0DB7 and the direct 0x8000–0x8003 path.

This establishes a concrete software route from MIDI Note On to the external hardware interface through the Part record and descriptor system. It does not yet establish the receiving IC's identity or prove which packet fields correspond to pitch, sample address, envelope, or other synthesis parameters.


## 31. 0x4256 builds a per-Part 12-byte descriptor and invokes five descriptor modes

At entry, 0x4256 saves:
- R7 (zero-based Part index) -> RAM[0x6E]
- R5 (note number) -> RAM[0x6F]
- R3 (velocity) -> RAM[0x70]

It computes 12 * PartIndex and stores the resulting XDATA source pointer in 0x2B98/0x2B99 as:

- high byte = 0x29
- low byte = 12 * PartIndex

Therefore RAM[0x29:0x2A] later receives a pointer into page 0x29 at offset 12 * PartIndex, i.e. the per-Part 12-byte intermediate record at XDATA 0x2900 + 12*PartIndex. This is the source record consumed by 0x1494; it is distinct from the 24-byte Part state record at 0x7C15 + 24*PartIndex.

After preparing the intermediate record and its related state, 0x4256 reloads the pointer from 0x2B98/0x2B99 and calls 0x1494 under several mode values:

1. RAM[0x28] = PartIndex + 0x10; call at 0x4403.
2. RAM[0x28] = PartIndex + 0xC0; conditional call at 0x442C.
3. RAM[0x28] = PartIndex + 0xE0; conditional call at 0x4455.
4. RAM[0x28] = PartIndex; call at 0x4467.
5. A final fixed descriptor call with RAM[0x28]=0x09, RAM[0x29]=0x29, RAM[0x2A]=0x6C; call at 0x44A6.

These are five distinct descriptor/mode passes for one note/Part event. The mode byte selects the descriptor interpretation in the 0x1494/0x189D machinery; the page-0x29 record pointer supplies the event-specific source fields.

This narrows the next task to decoding the 12-byte record's individual offsets and the mode-specific descriptor tables selected by RAM[0x28]. Only after that can we name the outgoing 0x8000 packet fields as note, pitch, sample, envelope, or other synthesis parameters.


## 32. First two bytes of the per-Part 12-byte event record are rewritten for each note

The instruction-aligned 0x4256 trace shows two writes into the dynamic record at XDATA 0x2900 + 12*PartIndex:

- At 0x42CD–0x42DD, the code recomputes DPTR = 0x2900 + 12*PartIndex and writes R7 to record offset +0. R7 is the result of the preceding note/Part arithmetic and range checks.
- At 0x42F5–0x4305, it recomputes DPTR = 0x2901 + 12*PartIndex and writes the R7 result returned by lookup helper 0xABBF. The lookup input was read from 0x7C26 + 24*PartIndex (offset +0x11 in the 24-byte Part record).

The routine also extracts the high nibble of velocity (RAM[0x70] SWAP/AND 0x0F) and writes it to XDATA 0x2B77 + PartIndex at 0x4326–0x4338, provided the Part-record gate at 0x7C17 + 24*PartIndex is nonzero.

Therefore the 12-byte page-0x29 record is not wholly regenerated by 0x4256 on every Note On. At minimum, offsets +0 and +1 are refreshed from note/Part-derived values, while the remaining descriptor bytes are retained from prior Part/performance setup or other writers. The 0x1494 loader then consumes the full 12-byte record.

This is the first concrete field-level link between the 24-byte Part record and the 12-byte event descriptor: the Part record's offset +0x11 value is passed through 0xABBF to produce event-record byte +1; the event's note/Part arithmetic produces byte +0; and velocity contributes a separate per-Part nibble at 0x2B77 + PartIndex.


## 33. The 0xABBF lookup reads a monotonic response-table region in IC4 ROM

The helper at 0xABBF is called by 0x4256 after reading the Part-record byte at 0x7C26 + 24*PartIndex. It returns a mapped byte in R7, which 0x4256 writes to event-record offset +1.

The helper's table base is code address 0xA8BF. It computes a bank offset using R5-1 multiplied by 0x80, adds that to 0xA8BF, and then performs MOVC A,@A+DPTR using a mode-dependent A index. The helper has special branches for boundary selector values; the general table path uses the 0x80-byte bank stride.

The ROM region 0xA8BF–0xABBE is exactly 0x300 bytes: six 0x80-byte blocks. All values are in the range 1–0x7F, and each block is monotonically nondecreasing with a distinct response shape (one near-linear, others stepped or curved). This is consistent with a family of response/velocity curves. The Owner's Manual supplies the user-facing label Velocity Curve; the helper's two fixed lookup indices and mapping of all 15 manual values still need to be fully explained.

The safe conclusion is:
- 0x7C26 + 24*PartIndex supplies a per-Part lookup selector.
- 0xABBF maps that selector through a ROM-resident monotonic response table.
- The mapped result becomes byte +1 of the per-Part 12-byte event descriptor.
- This mapped byte then participates in the 0x1494 descriptor processing that ultimately feeds the external packet path.

The official Owner's Manual identifies Part offset 0x11 as Velocity Curve, range 0–14. The firmware evidence now independently confirms that this byte is passed through the ROM response-table mapper. The exact internal mapping from all 15 documented curve values to the six observed ROM blocks and the helper's fixed indices remains to be resolved.


## 34. The Part-record lookup selector at offset +0x11 defaults to zero

The initializer at 0xB665 computes each 24-byte Part record base as 0x7C15 + 0x18*PartIndex. Near the end of its initialization sequence it explicitly writes zero to base + 0x11 (instruction sequence at 0xB73D–0xB747).

For the same record, 0x4256 reads base + 0x11 (address 0x7C26 + 0x18*PartIndex) into R5 before calling 0xABBF. Since the default selector is zero, the helper's initial R7=0xEF survives its zero-input early return, and 0x4256 writes 0xEF to event-record byte +1.

This confirms the default behavior of the lookup field:
- Part-record offset +0x11 = 0 by default.
- 0xABBF maps selector zero to the sentinel/default value 0xEF.
- Nonzero selector values take the ROM-table mapping path or special-case branches.

The six monotonic 128-byte ROM blocks at 0xA8BF–0xABBE are therefore optional mappings selected by a Part-record field, while zero selects the default 0xEF value. The user-facing name is manual-confirmed as Velocity Curve (Part parameter offset 0x11, range 0–14). The helper's exact internal mapping for all 15 values remains open.


## 35. Manual Part parameters now explain several 0x4256 branches

The official Part map in MANUAL_CONFIRMED_PROTOCOL.md identifies these offsets in each 24-byte record:

- +0x02 = Track Mode (0 muted, 1 poly, 2 mono, 3 lead)
- +0x04 = Panorama
- +0x07 = Transpose
- +0x11 = Velocity Curve (0–14)

The 0x4256 note path reads these exact fields at their corresponding XDATA addresses:

### Track Mode (+0x02, address 0x7C17 + 0x18*PartIndex)

- At 0x4310–0x4323, a zero Track Mode skips the velocity-derived per-Part update at 0x2B77 + PartIndex.
- At 0x4417, Track Mode is compared with 2; equality enables the descriptor pass RAM[0x28] = PartIndex + 0xC0 and calls 0x1494.
- At 0x444A, Track Mode is compared with 3; equality enables the descriptor pass RAM[0x28] = PartIndex + 0xE0 and calls 0x1494.

Thus the manual's Mono and Lead Track Modes select additional descriptor modes in the firmware. Poly mode uses the common passes but does not take these two extra mode branches. Muted mode is gated earlier.

### Transpose (+0x07, address 0x7C1C + 0x18*PartIndex)

This field is read early in 0x4256 and participates in the note/Part arithmetic whose result is written to event-record byte +0. This is a direct code path from the manual's Transpose parameter into the per-note descriptor.

### Velocity Curve (+0x11, address 0x7C26 + 0x18*PartIndex)

This field is passed to 0xABBF, which maps it through the ROM response-table region described in sections 33–34. The mapped byte is written to event-record byte +1.

### Panorama (+0x04, address 0x7C19 + 0x18*PartIndex)

This field is read later in 0x4256 and gates a subsequent branch. Its exact zero/nonzero behavior is visible, but the full mapping of the manual's 0–20 panorama values to the descriptor modes is not yet decoded.

These matches are strong cross-validation: the firmware's computed addresses align exactly with the manual's 24-byte Part parameter offsets. The next pass can now use the manual labels as grounded names for these four fields while leaving the other event-record bytes and hardware packet semantics undecoded.


## 36. Computed 0xABBF output map for all documented Velocity Curve selectors

Simulating the instruction sequence at 0xABBF with the Part-record selector in R5 and A gives the following return values in R7. For table cases, the listed ROM address is the exact MOVC source after the 0x80-byte bank-stride calculation.

| Velocity Curve | MOVC source | Returned R7 |
|---:|---:|---:|
| 0 | — (early return) | 0xEF |
| 1 | 0xA9AE | 0x7F |
| 2 | 0xAA2E | 0x5F |
| 3 | 0xAAAE | 0x4C |
| 4 | 0xAB2E | 0x79 |
| 5 | 0xABAE | 0x7D |
| 6 | 0xAC2E | 0xE1 |
| 7 | special branch / shared return | 0x07 |
| 8 | — (masked selector becomes zero) | 0x91 |
| 9 | 0xA950 | 0x01 |
| 10 | 0xA9D0 | 0x07 |
| 11 | 0xAA50 | 0x03 |
| 12 | 0xAAD0 | 0x23 |
| 13 | 0xAB50 | 0x36 |
| 14 | 0xABD0 | 0x53 |

Important boundary observation: selectors 6 and 14 read from 0xAC2E and 0xABD0, respectively, which lie beyond the six 0x80-byte blocks 0xA8BF–0xABBE and inside the surrounding code-address region. MOVC is allowed to read those bytes, so the returned values are literal ROM results; whether those two values are intentional table entries or code/data overlap remains to be checked against all call contexts.

The map is now exact at the byte level for this helper, but it is not yet a complete model of the user-visible Velocity Curve behavior. In particular, the event descriptor byte +1 is only one stage in the downstream descriptor transformation.


## 19. 0x0DB7 is a shared transport primitive, not a voice-specific routine

A cross-reference pass over the reachable code finds 16 direct LCALL sites to 0x0DB7. They do not all belong to the 0x1BC3 descriptor family. This changes the interpretation boundary: 0x0DB7 is a reusable four-byte external-port writer used by several firmware subsystems.

### 19.1 Call-site groups

**Computed descriptor / page-0x80 family:**

- 0x1E8A — reached from the 0x1EDD descriptor handler after record-field calculations.
- 0x211F — alternate 0x1EDD branch; explicitly sets R2=0 and R5=RAM[0x2B], masks R4 to its low three bits, then calls the helper.
- 0x22F8 — endpoint/descriptor branch associated with 0x224C.
- 0x236B — endpoint/descriptor branch associated with 0x2301.

These four call sites are directly connected to the computed descriptor dispatch examined in sections 17–18.

**Other firmware paths using the same primitive:**

- 0x02C0 — looped startup/configuration sequence; R2 and R3 are zeroed, R4 is selected as 0x00 or 0x80, R5 is derived from the high nibble of A, and R6 controls a 15-iteration loop.
- 0x0B53, 0x0D07, 0x0A4F, 0x1045, 0x110A — additional page-0x80 operations in other routines.
- 0x0E1A and 0x0E67 — two calls in a related helper sequence; one prepares R3 with bit 6 set and may add 0x80 to R4, while the later call sends a cleared/zeroed set of fields.
- 0x26C9 and 0x26DE — paired table-driven four-byte writes from code-space data, with R1/R5 loop controls.
- 0x2767 and 0x277E — another paired table-driven sequence; its table bytes are complemented before the helper call.

The static cross-reference establishes reuse of the same port writer. It does not yet establish whether all call-site groups address the same physical device function or whether the receiving logic interprets packet types differently.

### 19.2 Correct packet-level model

The helper's observable operation is:

1. Caller sets P2 (SFR 0xA0) to 0x80.
2. Helper sets R0=0.
3. Writes R5, R2, R3, then R4 with ACC.6 cleared to XDATA 0x8000, 0x8001, 0x8002, and 0x8003.
4. Clears internal bit 0x0C, then sets it iff the post-mask ACC.7 value is one.
5. Returns; most callers restore P2 from RAM[0x2D].

This is a four-byte port transaction with a side-band internal state update. Bit 0x0C is a firmware-visible state bit associated with the final transmitted byte; its physical meaning (acknowledgement, pending state, or another protocol condition) remains unverified.

### 19.3 ROM lookup evidence used by the descriptor path

The 0x1EDD path uses two confirmed code-space lookup tables:

- 0x1288: a 128-byte monotonic, nonlinear lookup table, beginning 00 08 08 ... and ending ... F3 F7 FB FF. The handler indexes it after deriving an index from a descriptor field and current record state.
- 0x1308: a 128-byte stepped lookup table beginning 00 08 18 30 38 40 ... and increasing in plateaus through D8. The handler uses it in the conditional field transformation around 0x1F81–0x1F86.

These are numeric mapping tables, not strings or obvious command identifiers. Their precise musical meaning is not established.

### 19.4 Shared arithmetic / memory helpers

- 0x2381 computes a code/data-record address using a 0x30-byte stride and the base pointer in RAM[0x39:0x38], adds an offset derived from RAM[0x2F], then reads one byte with MOVX A,@DPTR. It is an indexed record lookup helper.
- 0x1848 performs a multi-step arithmetic transform using MUL AB, rotate, complement/two's-complement corrections, and RAM[0xF0]/R2. It is used to transform values in the descriptor path; its exact fixed-point scale and signedness should be validated with controlled input/output vectors before assigning a semantic name.
- 0x23C7 is called near the end of the 0x1EDD processing path. It reads the record byte at RAM[0x2E], tests bits 0 and 6, and may use the lookup tables at 0x11E0 and 0x11E8 to scale R2 using values from RAM[0x41] and RAM[0x43]. This is another record-dependent scaling helper, not an external-port writer.

### 19.5 Consequence for sound-engine reconstruction

Do not equate every call to 0x0DB7 with Note On, voice allocation, or a sound-chip register write. The helper is a transport primitive. The next task is to classify each caller by its higher-level purpose and correlate the four transmitted bytes with the separate 0x7Cxx indexed-record subsystem, MIDI event handlers, and hardware evidence. The undocumented 0x7C00–0x7FFF window remains a stronger candidate for the runtime voice/peripheral state than the 0x8000–0x8003 port alone, but its physical device and register semantics are still not proven.


## 37. Firmware defaults for the 24-byte Part record

The initializer at 0xB665 uses base S = 0x7C15 + 0x18*PartIndex and writes the following defaults (offsets are relative to S). These values are cross-checked against the official Part parameter map:

| Offset | Manual parameter | Firmware initialization |
|---:|---|---:|
| +0 | Bank number | writes 0 only when initializer argument R5 is 0 |
| +1 | Sound number | writes 0 only when initializer argument R5 is 0 |
| +2 | Track Mode | 0x01 (Poly) |
| +3 | Level | not written by this initializer |
| +4 | Panorama | 0x08 |
| +5 | FX1 Send | 0x3F |
| +6 | FX2 Send | 0x00 for PartIndex 9; otherwise 0x3F |
| +7 | Transpose | 0x18 |
| +8 | Fine Tune | 0x40 |
| +9 | Cutoff | 0x40 |
| +10 | Resonance | 0x40 |
| +11 | EG Attack | 0x40 |
| +12 | EG Decay | 0x40 |
| +13 | EG Release | 0x40 |
| +14 | Vibrato Rate | 0x40 |
| +15 | Vibrato Depth | 0x40 |
| +16 | Vibrato Delay | 0x40 |
| +17 | Velocity Curve | 0x00 |
| +18 | Hold Pedal | 0x01 |
| +19 | Modulation Depth | 0x4C |
| +20 | Pitch Sensitivity | 0x1A |
| +21 | Volume Modulation Sensitivity | 0x40 |
| +22 | Tone Modulation Sensitivity | 0x13 |
| +23 | Portamento Time | 0x00 |

The initializer does not write offset +3, so its default Level value must be supplied by another initialization or data-loading path. The conditional zeroing of +0/+1 also depends on the caller's R5 argument; it is not unconditional for every call.

The FX2 Send exception is tied to zero-based PartIndex 9 (one-based Part 10). This matches the instrument's dedicated drum-Part position, but the firmware alone does not prove why FX2 Send is forced to zero there.


## 38. Descriptor bytes +2 and +10 drive a slot update through 0x0D0E and 0x0D80

The routine at 0x0D0E is a separate slot-service path used by callers at 0x3F45, 0x4880, 0x4B34, and 0x6AA2. It first maps RAM[0x29] and RAM[0x2A] through the ROM table at 0x1208, then selects the page in RAM[0x50] and checks the page's offset-FC mode nibble against RAM[0x28].

It scans page offsets 0x70–0x7F for a candidate entry, derives the slot index into RAM[0x2B], and computes slot base RAM[0x2E] = 0x80 + 8*index. The slot is serviced only when its status tests pass:
- (slot[+0] & 0x38) is not 0x38;
- (slot[+0] & 0x38) equals 0x10;
- (slot[+0] & 0x7A) equals 0x12.

A matching slot is passed to 0x0D80.

### 38.1 0x0D80 computes slot +1 from slot +5 and the mapped descriptor pair

The 0x0D80 helper reads slot offset +5. If it is zero, it writes zero to slot offset +1. Otherwise it uses the mapped RAM[0x29] and RAM[0x2A] values in two MUL AB operations, producing a nonzero scaled/combined result in B (SFR 0xF0). It writes that result to slot offset +1, sets internal bit 0x09, calls the slot service routine 0x0A57, clears bit 0x09, and returns.

This proves a data path from the 12-byte Part event record into the eight-byte slot array:

- event-record +2 -> RAM[0x29] -> ROM table 0x1208 -> 0x0D80 arithmetic;
- event-record +10 -> RAM[0x2A] -> ROM table 0x1208 -> 0x0D80 arithmetic;
- slot +5 -> multiplier/input to the same arithmetic;
- computed result -> slot +1 -> 0x0A57 -> 0x0DB7 / 0x8000 packet path.

The exact user-facing names of event-record +2, event-record +10, and slot +5 are still not assigned. The important result is that they are not inert bytes: they jointly calculate a slot value that is subsequently serviced and can reach the external hardware interface.


## 39. Boot/Part initialization iterates all 16 Part descriptors in page 0x29

The code at 0x3E80 resets shared event state, then loops RAM[0x62] from 0 through 0x0F. For each index it calls 0x3ECE. This is a 16-Part initialization pass, distinct from the four Performance-Part Note On dispatch mask.

For each PartIndex, 0x3ECE:
- clears per-Part state bytes in XDATA regions 0x2040+, 0x2020+, 0x2FF9+, 0x303B+, and 0x2FB7+;
- sets RAM[0x28] = PartIndex;
- reads XDATA 0x2902 + 12*PartIndex into RAM[0x29];
- sets RAM[0x2A] = 0x40 and calls 0x02D1;
- writes 0x7F to XDATA 0x290A + 12*PartIndex and to RAM[0x2A];
- calls 0x0D0E to service the Part's slot state.

This confirms that the 12-byte page-0x29 records are initialized/serviced for all 16 Parts. The +2 field is read as a per-Part descriptor selector; +10 is explicitly initialized to 0x7F in this path. The helper 0x0D0E then maps these values and uses them to update the eight-byte slot array.

The four indices 0x0C–0x0F in the Note On dispatcher are therefore the four Performance Parts being triggered in that path, while the underlying Part descriptor/slot infrastructure is initialized across all 16 Parts.


## 46. Corrected MCS-51 decode and confirmed MIDI Note On → Part record path

### 46.1 Disassembler instruction-length correction

The instruction-length table in tools/disassemble_technox_8051.py previously treated every opcode from 0x94 through 0x9F as two bytes. That was incorrect for 0x96–0x9F:

- 0x94: SUBB A,#immediate — 2 bytes.
- 0x95: SUBB A,direct — 2 bytes.
- 0x96–0x97: SUBB A,@R0 / @R1 — 1 byte.
- 0x98–0x9F: SUBB A,R0…R7 — 1 byte.

The length table has been corrected. Unit tests now cover all opcodes 0x96–0x9F and decode examples 0x96 and 0x9F explicitly. This matters because the old lengths could shift instruction boundaries and corrupt later call/branch cross-references.

The specific 0x1EDD and 0x0DB7 windows were re-read with corrected instruction lengths. The expanded reachability pass, seeded with the computed-dispatch destinations, now covers 17,546 instruction addresses and confirms 16 direct call sites to 0x0DB7:
0x02C0, 0x0A4F, 0x0B53, 0x0D07, 0x0E1A, 0x0E67, 0x1045, 0x110A, 0x1E8A, 0x211F, 0x22F8, 0x236B, 0x26C9, 0x26DE, 0x2767, and 0x277E.

### 46.2 MIDI event byte fields are now connected to the Part dispatcher

At 0x57A8, the parser receives the MIDI status byte in R7, data byte 1 in R5, and data byte 2 in R3. It stores:

- RAM[0x60] = status high nibble (message type).
- RAM[0x63] = status low nibble (MIDI channel).
- RAM[0x61] = data byte 1.
- RAM[0x62] = data byte 2.

The Part-routing block at 0x597E–0x59BA dispatches selected Performance Parts 13–16 using zero-based Part indices 0x0C–0x0F. For each selected Part it sets R7 to the Part index, passes the message-type nibble in R5, passes data byte 1 in R3, copies data byte 2 to RAM[0x67], and calls 0x5671. The alternate route at 0x59FB passes the MIDI channel from RAM[0x63] as the Part/channel index.

### 46.3 Note On arguments passed to 0x4256 are confirmed

At 0x5671, the dispatcher saves:

- RAM[0x64] = Part index (incoming R7).
- RAM[0x66] = data byte 1 (incoming R3).
- RAM[0x67] remains data byte 2 from the Part router.

It branches on the message-type nibble in R5. For Note On (status high nibble 0x09), the path reaches 0x56BB or 0x56C5. Both call sites load:

- R7 = RAM[0x64] — Part index.
- R5 = RAM[0x66] — MIDI note number.
- R3 = RAM[0x67] — MIDI velocity.

They then call 0x4256. At entry, 0x4256 saves these as RAM[0x6E] (Part index), RAM[0x6F] (note), and RAM[0x70] (velocity). This is direct firmware evidence of the Note On argument contract; it is no longer just an inference from the routine's later calculations.

### 46.4 The 24-byte 0x7C15 Part record is the live runtime parameter source

For Part index P, the record base is S = 0x7C15 + 0x18*P. The Note On path reads offsets that match the manual's Part parameter map:

| Record address | Relative offset | Manual parameter | Observed Note On use |
|---|---:|---|---|
| 0x7C17 + 0x18*P | +2 | Track Mode | Selects the follow-on descriptor page: P, P+0xC0, or P+0xE0 |
| 0x7C1C + 0x18*P | +7 | Transpose | Read during note/pitch calculation |
| 0x7C19 + 0x18*P | +4 | Panorama | Read and tested against 0x10; exact branch meaning still open |
| 0x7C26 + 0x18*P | +17 | Velocity Curve | Passed with velocity to 0xABBF for table-based remapping |

The Track Mode branch is particularly clear: mode value 2 selects RAM[0x28] = P+0xC0 before calling 0x1494; mode value 3 selects P+0xE0; other values select P. These values correspond to the manual's Mono and Lead modes, while Poly/default follows the base page. The precise internal meaning of the +0xC0 and +0xE0 descriptor pages remains to be decoded.

The velocity-curve path loads the incoming velocity into R7, reads Part offset +17 into R5, and calls 0xABBF. That helper uses the table at 0xA8BF to remap the velocity before the resulting value is written into the Part's intermediate runtime state. This connects the manual's Velocity Curve parameter to an actual firmware lookup path.

The routine also calls 0xAC00 with the Part index and note, connecting Note On to the active-key bitmap maintained in XDATA pages 0x35/0x36. It then selects descriptor pages and calls 0x1494, the descriptor loader already traced in earlier sections. This establishes a concrete path from parsed MIDI Note On, through the live Part parameter record, into descriptor loading and subsequent hardware-facing preparation.

### 46.5 Current conclusion and next target

The 0x7C15 + 24*P table is not merely an arbitrary 16-entry structure: its offsets line up with the manual's documented Part parameters, and the Note On routine reads several of those exact offsets for transpose, velocity-curve mapping, and track-mode selection. The manual and firmware now corroborate one another on this runtime Part-state structure.

The next pass should follow the three descriptor-page variants (P, P+0xC0, P+0xE0) through 0x1494 and the downstream record/transport paths, then correlate the resulting descriptor bytes with the 0x8000–0x8003 transport and the separate 0x7Cxx peripheral state. The receiving hardware and final sample/voice-generation algorithm remain unidentified.


## 40. 0x02D1 converts descriptor inputs into a per-Part 16-bit XDATA value

The 0x02D1 routine, called during 16-Part initialization from 0x3ECE, performs a second descriptor-derived calculation:

1. It reads XDATA 0x2054 + RAM[0x28] (one byte per Part).
2. If that byte is zero, it writes zero to the Part's two-byte output.
3. Otherwise it takes the source byte's low nibble, shifts it into the high nibble (SWAP A / AND 0xF0), and uses that as a scale factor.
4. It combines RAM[0x29] and RAM[0x2A] through rotate/subtract and MUL AB operations.
5. Internal bit 0x03 selects one of two four-byte constant records in IC4 code:
   - bit 0x03 clear: 0x00C8–0x00CB = 00 00 07 9C
   - bit 0x03 set: 0x0098–0x009B = 00 00 0E 5E
6. It performs the fixed-point multiply/add and writes the resulting 16-bit value to XDATA 0x2000 + 3*RAM[0x28], offsets +0 and +1. Offset +2 is not written by this routine.

During 0x3ECE initialization, RAM[0x28] is the Part index, RAM[0x29] comes from event-record offset +2, and RAM[0x2A] is initialized to 0x40 before the call. Thus the per-Part descriptor selector and a fixed 0x40 input feed this conversion.

This establishes a second descriptor-to-Part-state path alongside the 0x0D80 slot update:
- 0x0D80 derives slot offset +1 and reaches 0x0A57 / 0x0DB7.
- 0x02D1 derives a 16-bit word at 0x2000 + 3*PartIndex.

The meaning of the 0x2054 scale byte, the two constant records, and the 0x2000 word is still unknown. Treat it as a per-Part fixed-point parameter output, not yet as a named pitch, frequency, envelope, or volume register.


## 47. 0x1494 descriptor selector flags and per-Part slot page

### 47.1 RAM[0x28] is a packed Part selector, not a plain bank number

At 0x1494 the firmware first copies bits from RAM[0x28] into internal state:

| Input bit in RAM[0x28] | Destination |
|---|---|
| bit 4 | internal bit 0x0E |
| bit 5 | internal bit 0x04 |
| bit 6 | internal bit 0x05 |
| bit 7 | internal bit 0x06 |

It then masks RAM[0x28] with 0x0F, leaving the zero-based Part index. Therefore the values prepared by the Note On routine have this exact flag interpretation:

- P: Part P, no high selector flags.
- P+0x10: Part P with internal bit 0x0E set.
- P+0xC0: Part P with internal bits 0x05 and 0x06 set.
- P+0xE0: Part P with internal bits 0x04, 0x05, and 0x06 set.

This confirms that the +0xC0 and +0xE0 values in the Note On routine are packed mode/operation flags layered onto the Part index, not separate physical banks.

### 47.2 Descriptor layout loaded by 0x1494

The descriptor pointer is supplied in RAM[0x29:0x2A]. The loader reads its 12-byte record and extracts:

| Descriptor byte | Result |
|---:|---|
| +0 | RAM[0x2F] = byte & 0x7F |
| +1 | RAM[0x30] |
| +2 | mapped through ROM table 0x1208 → RAM[0x31] |
| +3 | RAM[0x33] |
| +4 | RAM[0x34] |
| +5 | RAM[0x37] |
| +6 | RAM[0x36] |
| +7 | skipped by this extraction pass |
| +8 | skipped by this extraction pass |
| +9 | low three bits copied to internal bit addresses 0x00–0x02 |
| +10 | mapped through ROM table 0x1208 → RAM[0x32] |
| +11 | RAM[0x35] |

The loader also derives the Part index from RAM[0x28] and computes a per-Part external slot-page base:

`0x2068 + 0x80 * PartIndex`

If internal bit 0x06 is clear, RAM[0x2F] is added to this base to select an entry within the page. If bit 0x06 is set, the base is used without that offset at this stage. The loader then follows different slot/entry paths depending on RAM[0x30] (descriptor byte +1) and the selector flags.

### 47.3 Zero and nonzero descriptor-byte-1 paths

- If RAM[0x30] is zero and internal bit 0x06 is clear, the code reads a value from 0x28D8+PartIndex into RAM[0x45] and jumps to 0x0E8E.
- If RAM[0x30] is zero and bit 0x06 is set, it clears bit 7 in the selected slot byte and scans the per-Part slot page for an entry whose status bit permits reuse. The scan updates RAM[0x2F] and the selected slot pointer.
- If RAM[0x30] is nonzero, the loader may call 0x17D4 when RAM[0x52] is zero. Under bit 0x06 it sets bit 7 in the selected slot byte, writes RAM[0x30] to the following byte, and may repeat the update when internal bit 0x04 is set. Otherwise it continues through 0x1599.

These paths establish a per-Part 0x80-byte slot/entry page and a busy/valid high-bit convention in its entries. They do not yet identify the downstream hardware or prove that each slot is one physical audio voice.

### 47.4 0x1408 selects a byte lane and bit mask in the 0x2Axx area

The helper at 0x1408 computes a small dispatch index from R5 and R6, then uses a code-space jump table at 0x1416 to return one of eight bit masks (01, 02, 04, 08, 10, 20, 40, 80) in R5 and a DPTR low address derived from R5. The resulting pointer is in the 0x2Axx external-RAM page. The caller at 0x0E8E uses this helper while inspecting or updating the slot/entry map.

This is another indication that the descriptor loader maintains structured bit/slot state in external RAM, rather than writing a simple linear set of sound-chip registers.

### 47.5 Next data-flow question

The Note On routine sets RAM[0x29:0x2A] from the pointer stored at 0x2B98/0x2B99. That pointer is calculated as 0x2900 + 12*PartIndex. The Note On routine visibly writes the first two bytes of this 12-byte intermediate record, while 0x1494 consumes all 12 bytes. The next pass must inventory every writer to 0x2900 + 12*PartIndex and reconstruct the remaining ten bytes, including whether they come from sound definitions, preloaded Part state, or another descriptor table. This is the immediate bridge between the MIDI Note On path and the descriptor-driven slot allocator.


## 41. 0x02D1 is a reusable per-Part fixed-point converter, not only an initializer

A direct-call cross-reference finds three reachable callers of 0x02D1:

- 0x3F18: 16-Part initialization path. RAM[0x28]=PartIndex; RAM[0x29] is read from event-record +2; RAM[0x2A]=0x40.
- 0x4849: Part update path. RAM[0x28]=RAM[0x6C]; RAM[0x29]=0; RAM[0x2A] is derived from RAM[0x6E] by a rotate-through-carry and +0x40.
- 0x4C8B: dynamic controller/update path. RAM[0x28]=RAM[0x6C]; RAM[0x29] is a 0/1 direction flag; RAM[0x2A]=RAM[0x70], a value normalized around 0x40 in the preceding code.

All three callers use the same 0x02D1 conversion and write the same two-byte location 0x2000 + 3*PartIndex. This makes 0x02D1 a shared per-Part fixed-point conversion/update primitive. The 0x4C70 caller's centering around 0x40 and explicit direction flag indicate a bipolar control value, but the exact MIDI controller or synthesis parameter has not yet been identified.

The scale input at 0x2054 + PartIndex is read by 0x02D1; no direct writer to that address has been found in the current reachable-code scan. Indirect XDATA writes and any external/shared-memory initialization remain to be checked before concluding where that scale byte originates.


## 48. Additional 12-byte descriptor writers and the high-level 0x0A57 output path

### 48.1 0x3603 builds a larger part descriptor record

The routine at 0x3603 is called five times from the initialization sequence at 0x37A6–0x3805. It computes the same record base used by Note On:

`Base = 0x2900 + 0x0C * PartIndex`

It then calls 0x418E with R5=0x02 and R3=0x38 before writing fields into the 12-byte record. The writes are:

| Record offset | Value |
|---:|---|
| +0 | incoming R5 |
| +1 | 0x64 |
| +2 | 0x64 |
| +3 | incoming R3 |
| +4 | 0x00 |
| +5…+9 | not written by this routine |
| +10 | 0x7F |
| +11 | incoming R3 |

It sets RAM[0x28] to the Part index, RAM[0x29:0x2A] to the record pointer, and calls 0x1494. Thus 0x3603 is a second proven producer of the same descriptor-record format; unlike the Note On path, it initializes most of the constant fields.

The five callers provide these Part/R5/R3 combinations: (0,0x3B,0xF0), (1,0x30,0x0F), (0,0x3B,0x00), (1,0x30,0x00), and (0,0x7F,0xFF). Their higher-level meaning still needs to be tied to the caller's initialization state.

### 48.2 Other routines update descriptor bytes +2 and +10

Several independent routines calculate the descriptor addresses from the same 12-byte stride:

- 0x3F10–0x3F45 reads or writes offsets +2 and +10, then calls 0x0D0E.
- 0x4803 has a branch that uses 0x02D1 to construct a selector, and another branch that writes the per-Part +2 and +10 fields before calling 0x0D0E.
- 0x4B0A–0x4B34 updates the same +2 and +10 pair and calls 0x0D0E.
- 0x6A79–0x6AA5 writes the +2 field, reads +10, and calls 0x0D0E.

The +2 and +10 bytes are not arbitrary payload bytes: 0x0D0E maps both through the ROM table at 0x1208 before processing them. This is consistent with the extraction performed by 0x1494, which also maps descriptor bytes +2 and +10 through 0x1208.

### 48.3 0x0D0E resolves a descriptor selector against the selected endpoint

The helper first transforms RAM[0x29] and RAM[0x2A] independently through code-space table 0x1208. It then selects the XDATA page in RAM[0x50], examines the page's FC status/mode field, and scans endpoint records in the page-0x80 region. It accepts a candidate with the expected descriptor signature and calls 0x0D80 to prepare the endpoint record.

The 0x0D80 path derives a value from the endpoint record, stores it into the endpoint's +1 field, sets internal bit 0x09, calls 0x0A57, then clears bit 0x09. This connects the 12-byte Part descriptor and its mapped +2/+10 selectors to the higher-level output routine.

### 48.4 0x0A57 converts endpoint record fields into external-port traffic

The routine at 0x0A57 reads fields relative to RAM[0x2E], including offsets +1, +2, +3, +4, and +7. It combines these with XDATA values in the 0x20xx range and calls arithmetic helper 0x1848 for transformed values. It then has two output branches:

- The ordinary branch prepares R5/R2/R3/R4 and calls 0x0DB7, which writes four bytes to 0x8000–0x8003.
- The alternate branch directly selects P2=0x80, writes a control byte to offset 3, performs a read at offset 4, and then writes a four-byte sequence to offsets 0–3. It updates internal bits 0x0C and 0x0D as part of this sequence.

The alternate branch's read at 0x8004 is confirmed, but the returned value is overwritten before any conditional test; its status/acknowledgement meaning is therefore not established.

This is now a concrete multi-stage path: Part descriptor fields at 0x2900+12*P → 0x1494 slot/descriptor processing → 0x0D0E endpoint selection and selector mapping → 0x0A57 field transformation → 0x8000–0x8003 external-port output. The port is therefore involved in actual descriptor-driven runtime operations, not merely an isolated initialization routine. The physical IC and the semantics of each transmitted byte remain unverified.

### 48.5 Immediate next target

The next pass should decode the endpoint record produced by 0x0D80, follow the full 0x0A57 arithmetic path for representative descriptor values, and identify which of the 12-byte descriptor fields are changed by 0x3F10, 0x4803, 0x4B0A, and 0x6A79. This should reveal whether the mapped +2/+10 pair selects a parameter family, endpoint register group, or another operation class.


## 49. Velocity Curve lookup bank recovered at 0xA8BF

The 0xABBF helper is called from the Note On path with R7 = incoming velocity and R5 = the Part's offset +17 Velocity Curve value. When R5 is zero, the helper returns without remapping. For a nonzero curve index, it computes:

`tableBase = 0xA8BF + 0x80 * (R5 - 1)`

and reads `tableBase + velocity` with MOVC. This makes the Part Velocity Curve byte a direct selector for a 128-entry velocity-response table.

Six contiguous monotonic 128-byte tables are present before the helper code begins at 0xABBF:

| Curve selector | Table base | Output range | Shape observed |
|---:|---:|---:|---|
| 1 | 0xA8BF | 0x20–0x60 | Narrower centered range |
| 2 | 0xA93F | 0x01–0x7F | Strong threshold / steep upper response |
| 3 | 0xA9BF | 0x01–0x7F | Smooth nonlinear rise |
| 4 | 0xAA3F | 0x01–0x7F | Stronger nonlinear rise |
| 5 | 0xAABF | 0x01–0x7F | Broad near-linear rise |
| 6 | 0xAB3F | 0x01–0x7F | Broad near-linear rise with a different low-end slope |

All six tables are monotonic nondecreasing across the 128 MIDI velocity inputs. The first curve is intentionally different because it never reaches the full 0x7F range; the other five span the full 7-bit range. These are confirmed firmware velocity remapping curves, not inferred from sound.

This closes one parameter loop end-to-end:

- Part record offset +17 selects the curve.
- MIDI Note On supplies the raw velocity.
- 0x4256 passes velocity and curve selector to 0xABBF.
- 0xABBF maps velocity through the selected 128-byte table.
- The remapped value is written into the Part's intermediate descriptor/runtime record before 0x1494 continues.

The manual documents Velocity Curve values 0–14, so these six contiguous arrays account only for selectors 1–6. The computed address for selectors 7–14 advances into the code region beginning at 0xABBF; the firmware still performs MOVC there, but those bytes are not six additional clean monotonic tables. Section 36 records the raw selector/output behavior observed in a separate simulation; it must be validated with the exact R1/R7 state at every caller before assigning labels to selectors 7–14. Do not describe the six arrays as the complete manual range. The six tables' musical labels (for example, soft, hard, fixed, or linear) are not assigned yet.


## 42. The 24-entry Part-parameter dispatcher maps directly to the manual's 24 fields

The dispatcher at 0x6B2D receives the Part index in R7 and the parameter offset/index in R5. It rejects indices >= 0x18, computes A = 3*R5, sets DPTR=0x6B3F, and executes JMP @A+DPTR. The table contains 24 three-byte LJMP entries, one for each byte offset in the 24-byte Part record.

| Part offset/index | Manual parameter | Handler |
|---:|---|---:|
| 0 | Bank number | 0x6B87 |
| 1 | Sound number | 0x6BA6 |
| 2 | Track Mode | 0x6BD0 |
| 3 | Level | 0x6BD6 |
| 4 | Panorama | 0x6BDC |
| 5 | FX1 Send | 0x6BE5 |
| 6 | FX2 Send | 0x6BE5 |
| 7 | Transpose | 0x6BEB |
| 8 | Fine Tune | 0x6BF1 |
| 9 | Cutoff | 0x6BF7 |
| 10 | Resonance | 0x6C1B |
| 11 | EG Attack | 0x6C44 |
| 12 | EG Decay | 0x6C68 |
| 13 | EG Release | 0x6C8C |
| 14 | Vibrato Rate | 0x6CB0 |
| 15 | Vibrato Depth | 0x6CD4 |
| 16 | Vibrato Delay | 0x6CF8 |
| 17 | Velocity Curve | 0x6E49 |
| 18 | Hold Pedal | 0x6D1C |
| 19 | Modulation Depth | 0x6D49 |
| 20 | Pitch Sensitivity | 0x6D81 |
| 21 | Volume Modulation Sensitivity | 0x6DDB |
| 22 | Tone Modulation Sensitivity | 0x6DFF |
| 23 | Portamento Time | 0x6E23 |

This is a direct structural match between the 24-byte Part record and the firmware's parameter-update dispatch. FX1 and FX2 Send share the same handler at 0x6BE5; the handler distinguishes the two by the parameter index.

### 42.1 Pitch Sensitivity handler 0x6D81 writes the scale byte read by 0x02D1

Handler 0x6D81 reads Part offset +20 from 0x7C15 + 0x18*PartIndex + 0x14 and stores the raw value at XDATA 0x3062. It then converts the manual's centered range around 0x18 (24):

- If value >= 0x18, it writes value - 0x18 to XDATA 0x2054 + PartIndex.
- If value < 0x18, it writes 0x18 - value to XDATA 0x2054 + PartIndex.
- At the neutral value 0x18, the resulting scale byte is zero.

This closes the previously open writer path for 0x2054 + PartIndex. The 0x02D1 routine reads this derived magnitude and uses its low nibble as a fixed-point scale factor. Therefore 0x2054 is a per-Part Pitch Sensitivity magnitude, not an unexplained external value.

The 0x02D1 routine then applies that sensitivity to a signed/bipolar input and writes a 16-bit result at 0x2000 + 3*PartIndex. The evidence now strongly identifies this as the firmware's per-Part pitch-control scaling path. The exact external consumer and the meaning of the third byte at +2 remain to be traced.


## 50. Endpoint record calculation, signed scaling, and packet-field roles

### 50.1 0x0D80 writes endpoint-record byte +1 from the mapped descriptor selectors

The 0x0D80 helper receives the mapped selector values in RAM[0x29] and RAM[0x2A], plus the 12-byte Part descriptor's byte +5. It reads endpoint-record byte +5 through R1 = RAM[0x2E] + 5.

- If endpoint byte +5 is zero, the computed value in B/F0 is zero.
- Otherwise it multiplies the endpoint byte +5 by RAM[0x29] after a one-bit rotate, then multiplies the intermediate result by RAM[0x2A] after another one-bit rotate.
- If the result is zero while both mapped selectors are nonzero, it substitutes 1.

It writes the resulting byte to endpoint-record offset +1, sets internal bit 0x09, calls 0x0A57, then clears bit 0x09. This makes endpoint-record +1 a derived value rather than a direct copy of one descriptor byte.

### 50.2 0x1848 is a signed two-stage fixed-point scaling kernel

The four reachable call sites are 0x0A83, 0x0ADF, 0x1FC6, and 0x2024. The routine:

- handles signed operands using ACC.7 and internal bit 0x03;
- uses two MUL AB stages, with RL A / ORL A,#1 before each multiply;
- exchanges A and B to use the high product byte in the next stage;
- adds R2 as a final offset;
- checks PSW.OV and saturates to 0x7F or 0x81 on signed overflow;
- repeats a correction path when the intermediate result remains negative.

At the 0x0A83 call site, the inputs are especially clear: A is read from XDATA address 0x2040 + RAM[0x30], B is endpoint-record byte +4, and R2 is endpoint-record byte +1. The other three call sites use table-derived and intermediate values from the 0x1EDD descriptor path.

The routine is therefore a signed fixed-point multiply/scale operation with saturation. The exact rounding and scale equation should be validated with a complete 8051 instruction-level test harness before it is replaced by a simplified arithmetic formula.

### 50.3 The four-byte port packet carries a group field and transformed payload

Across the descriptor paths, the first byte written to 0x8000 is repeatedly RAM[0x2B], RAM[0x2B]-1, or RAM[0x2B]-2. RAM[0x2B] is the group/index counter advanced by the common 0x19C2 record loop. This strongly supports interpreting packet byte 0 as a group/endpoint selector rather than a note number or velocity.

The remaining three bytes are assembled from descriptor/endpoint fields and arithmetic results. The fourth byte is special: 0x0DB7 clears bit 6 before writing it, then uses bit 7 to update internal bit 0x0C. The alternate 0x0A57 branch toggles a 0x40/0xC0 control value at 0x8003 and performs a read at 0x8004 before writing the packet body. This is evidence of a control/strobe convention in the port protocol, although the exact electrical handshake and receiving IC are not identified.

### 50.4 Reconstructed path so far

The firmware-supported chain is now:

1. MIDI parser and Part router produce Part index, note, and velocity.
2. 0x4256 reads the live 24-byte Part record, remaps velocity, updates active-key state, and selects the descriptor page.
3. 0x1494 extracts the 12-byte descriptor and manages the Part's 0x80-byte slot page.
4. 0x0D0E maps descriptor selectors and resolves an endpoint.
5. 0x0D80 derives endpoint-record byte +1.
6. 0x0A57 combines endpoint fields, XDATA 0x20xx values, lookup tables, and signed fixed-point scaling.
7. 0x0DB7 or the alternate direct-output branch writes the four-byte transaction to 0x8000–0x8003.

This is the first end-to-end firmware path from a real MIDI Note On to the external four-byte interface. It still does not identify the physical receiver or prove the exact synthesis algorithm; those require hardware/bus evidence and validation of the remaining descriptor fields.


## 51. Computed-dispatch handlers at 0x1BC3 and the record-loop sentinel at 0x19A7

The seven four-byte entries at 0x1BC3–0x1BDB dispatch to 0x1C2B, 0x1C61, 0x1EDD, 0x224C, 0x2301, and 0x2374 (the last target is repeated). The following findings are based on instruction boundaries from the repository's MCS-51 length table; unknown opcode semantics are not guessed.

### 51.1 Shared setup and pin-control pattern

Handlers 0x1C2B, 0x1C61, 0x1EDD, 0x224C, and 0x2301 all consume the descriptor pointer in RAM[0x36:0x37]. Several copy it into DPTR, test internal bit addresses 0x00–0x02, and conditionally clear P3 bits 0xB5, 0xB4, and 0xB1 before performing MOVX reads. They then set those three P3 bits again after the read sequence. This is a repeated bus/control-line envelope around external-memory access. The pins' exact electrical function is not identified; the code alone does not prove a chip-select or latch protocol.

### 51.2 0x1C2B — short descriptor probe / route

- If internal bit 0x0A is set, it jumps to 0x1BEF.
- Otherwise it forms DPTR = RAM[0x36:0x37] + 3.
- It conditionally clears the three P3 bits according to internal flags 0x00–0x02, reads one XDATA byte, then restores all three P3 bits.
- It tests bit 3 of the just-read accumulator. If clear, it advances DPTR once, stores the resulting pointer back to RAM[0x36:0x37], and jumps to the common continuation at 0x19C2. If set, it transfers to 0x224C.

This handler is a compact descriptor-field test and pointer advance. It does not itself emit a four-byte packet.

### 51.3 0x1C61 — multi-byte descriptor transform and endpoint update

This handler reads a sequence of bytes through DPTR into B/F0 and R2–R7, preserving the advanced pointer in RAM[0x36:0x37]. It writes fields through MOVX @R1 using a destination base derived from RAM[0x2E]. One destination byte is merged: when the relevant ACC.3 condition is clear, the old destination's low three bits are retained while the new value supplies the upper bits; otherwise the loaded value is used directly. It masks one field with 0x7F and stores several adjacent values.

The subsequent arithmetic uses the lookup data at 0x11F0/0x11FC, DIV AB, MUL AB, and shifts/rotates to form a multi-byte intermediate quantity. Later code combines it with RAM[0x2F], RAM[0x34], and an indexed structure reached through the pointer at internal RAM 0x9E/0x9F. It then calls helper 0x09B9 on one path or 0x0DB7 after preparing values on another; a second path writes result bytes into the record at RAM[0x2E]+ offsets and calls 0x0DB7 with page 0x80 selected. The exact numeric units of these fields remain unknown.

### 51.4 0x1EDD — extended descriptor calculation and slot/endpoint state

This handler first clears RAM[0x3E], then reads descriptor bytes through DPTR into R2–R7 and F0, advancing and saving the pointer. A zero second byte returns through 0x1EC5 after restoring P3 control bits and advancing the descriptor pointer by seven. Otherwise it writes several fields through the record pointer in RAM[0x2E], including a packed field derived from R5 and RAM[0x42].

It then computes transformed values using the code table at 0x1288 and, on another path, 0x1308. The arithmetic includes signed/bit-conditioned multiplication and calls 0x2381, 0x1848, and 0x23C7. It stores intermediate results into the record at RAM[0x2E] and consults RAM[0x3F], RAM[0x40], RAM[0x41], and RAM[0x43] while selecting the output branch. One branch jumps back to the common continuation at 0x19C2; another reaches 0x0DB7 with page 0x80 selected. These accesses show that this handler participates in descriptor-to-endpoint preparation, but do not independently establish the receiving IC or the meaning of every computed field.

### 51.5 0x224C — conditional endpoint packet path

If internal bit 0x08 is set, the handler jumps to 0x1BE2. Otherwise it reads three descriptor bytes through DPTR, saves the advanced pointer, and writes the first byte through the record pointer in RAM[0x2E]. The third byte is masked to three bits and may have ACC.7 set according to internal bit 0x0D. If internal bit 0xE0 (ACC.0 at the point tested) is set, it also writes a value and calls 0x2128 to adjust the record's selector fields.

It selects XDATA page 0x80 and prepares R5 from RAM[0x2B]. Depending on internal bit 0x0A and the low nibble of RAM[0x2B], it may initialize a four-byte record at offsets 0–3. A further group of conditions involving internal flags 0x01–0x03, the upper bits of R3, RAM[0x40], and ACC.3 determines whether internal bit 0xE4 is set or cleared before calling 0x0DB7. The earlier test at 0x228C is JB ACC.0: it tests bit 0 of the byte most recently loaded into A from F0, not an independent internal flag. It then restores A0 from RAM[0x2D] and jumps to 0x19C2. The exact semantic labels of the packet fields remain open.

### 51.6 0x2301 and 0x2374 — record normalization and pointer progression

0x2301 optionally resets RAM[0x2E] to 0xF8 or initializes 0x38 markers in the record slots, then advances the descriptor pointer by one byte and reads two values. It writes those values and a masked third field through the record pointer, calls 0x2128 and 0x21B7 to normalize selector/range fields, prepares the group value in R5, calls 0x0DB7 with page 0x80 selected, restores A0 from RAM[0x2D], and jumps to 0x19CD.

0x2374 is deliberately small: it increments the 16-bit descriptor pointer RAM[0x36:0x37] by one and jumps to 0x19C2. Since two table entries target it, this is a pointer-advance/skip handler rather than a separate payload transformation.

### 51.7 0x19A7 — per-record marker and loop control

The special 0x38 computed-dispatch case enters 0x19A7 with A=0x38. It writes that marker to XDATA at the current record offset RAM[0x2E], increments DPTR and saves it back to RAM[0x36:0x37], advances RAM[0x2E] by eight, increments RAM[0x2B], decrements RAM[0x2C], and loops to 0x1986 while RAM[0x2C] is nonzero; otherwise it returns. This is a record-loop marker/stride operation. The byte 0x38 should not be labelled as a hardware command without additional evidence.

### 51.8 Current interpretation

The computed-dispatch family is not a single uniform "voice start" routine. It contains at least: a descriptor probe (0x1C2B), a larger numeric/record transformation (0x1C61), an extended descriptor calculation (0x1EDD), an endpoint packet preparation path (0x224C), a record normalization/output path (0x2301), and a one-byte pointer advance (0x2374). Several paths converge on 0x0DB7, whose four-byte page-0x80 output behavior is already documented in Section 50. The physical receiver and exact packet-field meanings remain unconfirmed.


## 52. Common record walker, sentinel handling, and selector normalization

### 52.1 0x1986–0x19C2 is the descriptor-record walker

The walker uses DPTR as the current descriptor cursor, RAM[0x2E] as the current destination-record offset, RAM[0x2B] as a group/record counter, and RAM[0x2C] as the remaining-iteration count.

At 0x1986 it conditionally clears P3 bits 0xB5/0xB4/0xB1 according to internal flags 0x00–0x02, reads one XDATA byte, and restores those P3 bits. The byte is classified as follows:

- 0xFF: branch to 0x19E1, which waits while internal bit 0x0A remains set, writes the 0xFF marker at the current destination offset, then continues at 0x19CD.
- Any other value: mask with 0x38. If the result is 0x38, enter 0x19A7.
- Otherwise rotate right once, load DPTR=0x1BC3, and execute the computed jump through the seven-entry dispatch table.

The 0x19A7 branch writes the 0x38 marker and advances the source cursor and destination record by their observed strides. The ordinary continuation at 0x19C2 advances RAM[0x2E] by eight, increments RAM[0x2B], and decrements RAM[0x2C]; if more records remain it loops to 0x1980. At loop completion, unless internal bit 0x06 or 0x0A suppresses it, the code writes 0xFF to the destination offset held in RAM[0x44]. It then checks the offset against 0x80; an offset at or above 0x80 reaches the reset-vector jump at 0x19DD, while a lower offset returns. The value 0xFF is therefore a record terminator/marker in this path, not a MIDI velocity or voice command.

### 52.2 0x1BE2 and 0x1BEF are additional record variants

0x1BE2 advances the 16-bit descriptor cursor RAM[0x36:0x37] by four bytes and returns through 0x19C2. 0x1BEF instead copies the current cursor into DPTR, advances once, performs the same P3 control-line envelope, reads three bytes into R2–R4, saves the advanced cursor, and writes a four-byte destination record at RAM[0x2E]: marker 0x38 followed by those three values. It then returns to the common 0x19C2 record-loop continuation. This is a compact record-copy/marker variant.

### 52.3 0x2128 normalizes a record selector using XDATA 0x2066 and RAM[0x33]

The helper reads the current record's byte at RAM[0x2E]+1, saves its low three bits, and reads XDATA 0x2066. It derives a bounded low-three-bit adjustment from the value in RAM[0x33] and the selector's current value, with separate paths depending on internal bit 0xE3 (ACC.3 of the currently tested value) and whether RAM[0x33]'s high nibble equals 0x80. It masks the low selector bits in internal byte RAM[0x02] and writes the adjusted selector back to record offset +1. The helper does not change the upper five bits of that record byte.

### 52.4 0x21B7 is the corresponding normalizer using RAM[0x35]

This helper uses the same record byte +1 and XDATA 0x2066, but derives its range adjustment from RAM[0x35] rather than RAM[0x33]. It splits RAM[0x35] into low- and high-nibble contributions, clamps each difference against the value at 0x2066, and then applies the same low-three-bit bounded adjustment. If the high nibble is 0x80, the original selector byte is retained; otherwise the adjusted low selector bits are written back to record offset +1.

The shared structure of 0x2128 and 0x21B7 supports describing them as selector/range normalization helpers. The exact external meaning of the selector and of XDATA 0x2066 remains unassigned.

### 52.5 Consequence for the dispatch-family model

The computed handlers operate inside a loop that builds a sequence of eight-byte destination records and terminates it with 0xFF or a 0x38 marker, depending on the source descriptor byte. This is a stronger description than treating each handler as an independent hardware command. The 0x0DB7 calls observed in selected handlers are downstream output steps from records prepared by this walker; the record markers and loop counters themselves are not evidence of note-on/off semantics.


## 53. Arithmetic subhelpers reached by the descriptor handlers

### 53.1 0x09B9 — change-detected signed parameter update

The helper is called by the 0x1C61 path after intermediate fields have been prepared in the record at RAM[0x2E]. It addresses record offsets +0x0E and +0x0F, compares those stored bytes with input R4 and R5 using subtraction, and returns immediately when both values already match. When they differ, it writes R4/R5 into those two record bytes.

The remaining path forms a signed multi-byte intermediate from record offsets +1, +2, and +3 and the input pair R4/R5. It uses MUL AB, carry propagation, and internal bit 0x03 to select signed correction. The resulting multi-byte value is combined with the record's existing fields. On the output path it selects A0=0x80 and calls 0x0DB7; one branch returns without sending when the stored pair did not change. This supports classifying 0x09B9 as a change-detected parameter calculation/update helper, not a MIDI event parser. The numeric units of the pair and resulting packet remain unknown.

### 53.2 0x2381 — indexed read from a 48-byte-stride external table

The helper saves F0, multiplies the incoming accumulator value by 0x30, adds the 16-bit base pointer RAM[0x39:0x38], and then adds an offset derived from RAM[0x2F]. It performs the same conditional P3 control-line envelope used by the descriptor handlers, reads one XDATA byte through DPTR, restores the P3 lines, and returns. The address expression is therefore:

`RAM[0x39:0x38] + 0x30 * input_index + derived_offset(RAM[0x2F])`

The 0x30 stride is directly visible; the table's semantic record type is not yet known. In 0x1EDD, this helper supplies one of the lookup values used in the subsequent signed fixed-point calculation.

### 53.3 0x23C7 — conditional per-record scale factor

This helper inspects the current record's first byte at RAM[0x2E] and masks it with 0x41. If neither bit is present, it returns without changing R2. When both bits are set, it initializes a scale accumulator and may map RAM[0x41] and RAM[0x43] through code tables at 0x11E0 and 0x11E8, multiplying the resulting factors into R2. When the record's masked value is not 0x41, internal bit 0x06 selects whether the helper calls 0x1890 using RAM[0x41] or RAM[0x43], returning the mapped value in R2.

The routine therefore applies an optional record-dependent scale/mapping factor to R2. The source fields and lookup tables are confirmed; their user-facing parameter names are not. In the 0x1EDD path it is called after intermediate arithmetic and before the result is committed to the output record.


## 54. Consolidated eight-byte endpoint-slot map and proven data provenance

This section consolidates the slot-array evidence from the scanner (0x0849–0x0899), interpolation helper (0x0C59), descriptor resolver (0x0D0E), endpoint updater (0x0D80), and packet service routine (0x0A57). Let S be the base address of one slot; in the 0x0D0E endpoint scan, S = 0x80 + 8*slot_index on the selected XDATA page.

| Offset | Current evidence | Proven producer / consumer | Confidence boundary |
|---:|---|---|---|
| +0 | Status/class byte; scanner checks `(S[0] & 0x38) != 0x38`, `(S[0] & 0x38) == 0x10`, and `(S[0] & 0x7A) == 0x12` | 0x0D0E scans and qualifies candidate slots; 0x0A57 reads current slot fields | Status role confirmed; semantic label unknown |
| +1 | First byte of the three-byte value used by the packet service | 0x0D80 writes it from the mapped descriptor pair and S[+5]; 0x0C59 may update it during interpolation; 0x0A57 consumes it | Dataflow confirmed; unit/parameter name unknown |
| +2 | Second byte of the three-byte value | 0x0C59 reads/updates it; 0x0A57 consumes it | Value role confirmed; semantic label unknown |
| +3 | Third byte; only low three bits are treated as value bits in the packet path, with upper bits participating in flags/phase handling | 0x0C59 reads/updates it; 0x0A57 consumes it; 0x0DB7 clears ACC.6 on its final packet byte | Packed-data role confirmed; bit meanings not fully assigned |
| +4 | Control byte; bit 7 gates the 0x0C59 interpolation/update path | Scanner tests it; 0x0A57 reads it; 0x0C59 may clear bit 7 using the next slot's +13 flag | Control role confirmed; semantic label unknown |
| +5 | Input to the 0x0D80 multiply/scale calculation that produces S[+1] | 0x0D80 reads it; mapped event-record +2/+10 values are the other calculation inputs | Arithmetic role confirmed; producer and unit not yet identified |
| +6 | No stable semantic use established in the traced paths | Not assigned | Unknown |
| +7 | Compared against XDATA page 0x20 at offset `0x40 + RAM[0x30]` by 0x0A57; mismatch invokes 0x1848 and sets internal bit 0x09 | 0x0A57 consumer | Comparison/cache role confirmed; meaning unknown |

### 54.1 Cross-slot interpolation fields (do not confuse with fields in the same slot)

The 0x0C59 helper starts from the current slot's +4 control byte. It reads the current value triple at S[+1..+3] and the next slot's corresponding triple at S[+9..+11] (because the slot stride is eight). It reads the next slot's +12 as the interpolation scale/control input and next slot's +13 as a condition used when clearing bit 7 in the current S[+4]. Therefore +9..+13 are not extra fields of the current eight-byte slot: they are offsets +1..+5 of the next slot, followed by the next slot's +5/+6? More precisely, with T=S+8, T[+1..+3]=S[+9..+11], T[+4]=S[+12], and T[+5]=S[+13]. The firmware's interpolation helper thus uses the next slot's +4 and +5 as scale/flag inputs.

### 54.2 Descriptor-to-slot producer chain

The established chain is:

1. Per-Part 12-byte event descriptor at `0x2900 + 12*PartIndex` supplies bytes +2 and +10.
2. 0x1494 extracts/maps those two bytes through ROM table 0x1208.
3. 0x0D0E resolves the mapped pair against endpoint candidates on the selected page and chooses a slot at `0x80 + 8*slot_index`.
4. 0x0D80 reads that slot's +5 and combines it with the two mapped descriptor values using MUL AB; the result is written to slot +1.
5. 0x0A57 services the slot and transforms its +1/+2/+3 fields into external-port traffic through 0x0DB7 or the alternate direct page-0x80 transaction.

This chain is sufficient to say that the eight-byte slot array is an endpoint/runtime value structure and that its +1 field is descriptor-derived. It is not sufficient to name +1/+2/+3 as pitch, sample address, envelope, or another synthesis parameter. The next highest-value target is to trace writers of slot +5 and +2/+3, then resolve the XDATA 0x20 comparison used by +7.


## 55. Consolidated partial layout of the 12-byte per-Part event descriptor

The 12-byte record at XDATA `0x2900 + 12*PartIndex` is distinct from both the 24-byte Part edit record at `0x7C15 + 24*PartIndex` and the eight-byte endpoint slot. Combining the Note On writer (0x4256), initialization path (0x3603), descriptor resolver (0x0D0E), and setup/update callers gives this evidence-based partial map:

| Offset | Proven observations | Current interpretation |
|---:|---|---|
| +0 | Rewritten by 0x4256 from note/Part arithmetic; also written by 0x3603 from its R5 argument | Event-dependent descriptor field; exact units unknown |
| +1 | Rewritten by 0x4256 from 0xABBF using Part Velocity Curve and incoming velocity | Velocity-response mapped value in Note On path |
| +2 | Read by 0x1494 and 0x0D0E; mapped through ROM table 0x1208; updated by 0x3F10, 0x4803, 0x4B0A, 0x6A79 | Descriptor selector, not yet a named synthesis parameter |
| +3 | Written by 0x3603 from its R3 argument; other writers/consumers not fully classified | Setup-dependent field; semantics open |
| +4 | Explicitly zeroed by 0x3603 | Control/descriptor field; semantics open |
| +5…+9 | Not written by 0x3603; no complete producer map established | Unknown / retained state |
| +10 | Initialized to 0x7F by 0x3ECE and 0x3603; read alongside +2 and mapped by 0x1208; updated by several setup routines | Paired descriptor selector / sentinel-capable field |
| +11 | Written by 0x3603 from its R3 argument; no complete Note On rewrite established | Setup-dependent field; semantics open |

### 55.1 What this narrows down

- Offsets +2 and +10 form a pair used by the endpoint resolver. They are not simply raw oscillator or envelope values: each is passed through the same ROM mapping table before slot selection.
- Offset +1 has a confirmed velocity-response role in the Note On path. The earlier generic label "first endpoint value" must not be confused with this descriptor byte.
- The default 0x7F at +10 is a real initialization value. It may act as a sentinel or maximum selector; the precise meaning depends on the 0x1208 mapping and resolver comparisons.
- The current evidence does not justify assigning note, pitch, sample address, filter, or envelope semantics to the unresolved fields.

### 55.2 Immediate next trace

The highest-value unresolved path is now the producer/consumer chain for descriptor offsets +5…+9 and +11, followed by the exact 0x1208 mapping and endpoint-match predicates in 0x0D0E. In parallel, the endpoint slot's +5 producer must be traced independently; it is a different structure and must not be conflated with descriptor offset +5.


## 56. ROM selector conversion table at 0x1208 recovered

The 128-byte table at code address `0x1208–0x1287` has now been read directly from the descrambled IC4 ROM. It is a monotonic 7-bit input conversion table with endpoints `0x00 → 0x00` and `0x7F → 0x7F`. It is not a simple identity map: low values are quantized and the upper range progressively expands.

Representative entries:

| Input | Output | Input | Output |
|---:|---:|---:|---:|
| 0x00 | 0x00 | 0x20 | 0x0A |
| 0x01 | 0x01 | 0x30 | 0x13 |
| 0x04 | 0x01 | 0x40 | 0x1F |
| 0x08 | 0x02 | 0x60 | 0x4B |
| 0x10 | 0x05 | 0x70 | 0x65 |
| 0x20 | 0x0A | 0x7F | 0x7F |

Correction to the shorthand description in section 48: this table is a **7-bit nonlinear value conversion**, not proof by itself that +2/+10 are a named parameter family or physical register selector. The firmware applies the same conversion to both fields before endpoint matching, but their semantic names remain unresolved.

The complete 128-entry mapping is stored in the ROM-derived analysis; table boundaries and endpoint values were verified against the 131072-byte ROM image after the documented address/data descramble. No physical sound-chip identity is inferred from this table.

### 56.1 Next trace

Trace the values entering RAM[0x29] and RAM[0x2A] at every call site of 0x0D0E, then compare their converted values against the endpoint candidate bytes inspected by the scan loop. This will establish whether the pair represents a selector tuple, a range, or a parameter address. Do not infer that from the curve shape alone.


## 57. Call-site evidence: the 0x7F endpoint bound is deliberately initialized

The call-site inspection confirms that the two inputs consumed by 0x0D0E are prepared differently depending on the operation:

- In the Part initialization path at 0x3ECE, the firmware loads the Part's descriptor byte from `XDATA[0x2902 + 12*PartIndex]`, initializes the paired byte at `XDATA[0x290A + 12*PartIndex]` to `0x7F`, mirrors that value into RAM[0x2A], and calls 0x0D0E.
- In the update path around 0x3F10, the routine prepares RAM[0x29] and RAM[0x2A], invokes 0x02D1 as an intermediate selector calculation, then sets the paired descriptor field at `XDATA[0x290A + 12*PartIndex]` and RAM[0x2A] to `0x7F` before calling 0x0D0E.
- Other update paths at 0x4B0A and 0x6A79 write the Part descriptor's +2/+10 pair and call 0x0D0E. The call at 0x4880 services the already-prepared pair.

Because the ROM table maps `0x7F → 0x7F`, this initialization value survives conversion unchanged. That is consistent with a maximum/boundary value used during slot resolution, but the code does not yet prove whether it means "all values", "upper endpoint", "unrestricted", or a literal selector.

The strongest grounded interpretation is therefore: descriptor +2 supplies a Part-specific mapped selector, while +10 is initialized to the top of the 7-bit conversion range and can later be updated by runtime routines. This is more precise than calling both bytes generic parameter IDs, but their final semantic labels remain open.

### 57.1 Next high-value target

Decode 0x02D1 and compare its output with the values written by 0x3F10/0x4B0A/0x6A79. Then follow the 0x0D0E scan's exact comparison operands against candidate slot metadata. This is the shortest route to a defensible selector/slot matching rule.


## 58. 0x02D1 is a per-Part fixed-point conversion routine, not the endpoint matcher

A direct instruction-level trace of 0x02D1 corrects an important possible ambiguity: this helper is not itself the slot-scanning routine. It performs a per-Part numeric conversion and writes a two-byte result into XDATA at `0x2000 + 2*PartIndex`.

### 58.1 Input and calibration lookup

- It addresses XDATA `0x2054 + PartIndex` and reads a per-Part calibration/scale byte.
- The high nibble of that byte is retained as a multiplier/scale term.
- It reads RAM[0x29] and RAM[0x2A] as a paired 16-bit input and performs shifts, carry handling, and a conditional magnitude/sign normalization.
- Internal bit 0x03 selects one of two code-space lookup bases, `0x00C8` or `0x0098`.
- Four consecutive MOVC reads obtain a four-byte lookup tuple. The routine then uses MUL AB and multi-byte additions/subtractions to combine that tuple with the input and the per-Part scale.

This is fixed-point/table-driven arithmetic. The exact physical unit and parameter represented by the resulting number are not established by the routine alone.

### 58.2 Output contract

At the end, 0x02D1 computes the destination as `0x2000 + 2*RAM[0x28]`, writes the high result byte first and the low result byte second, and returns. Thus each Part has a two-byte derived value in the 0x2000 region.

This is a separate data product from the 12-byte event descriptor at 0x2900 and the eight-byte endpoint slots at page offsets 0x80 onward. It must not be described as a direct write to the external 0x8000–0x8003 port.

### 58.3 Consequence for the endpoint investigation

The 0x3F10 path invokes 0x02D1 before it reloads the Part descriptor's +2 field, sets +10 to 0x7F, and calls 0x0D0E. Therefore 0x02D1 prepares a per-Part derived value in XDATA 0x2000, while 0x0D0E separately resolves/services the endpoint slot. The two calls are adjacent in one setup path, but they perform different jobs.

The next step is to identify the readers of each two-byte cell in XDATA 0x2000 and establish whether the value participates in the later 0x0A57 arithmetic or in a different runtime path.


### 58.4 Additional call sites confirm this is shared Part setup arithmetic

The ROM contains four direct calls to 0x02D1: 0x3F18, 0x4849, 0x4C8B, and 0x62C5.

The callers prepare different input pairs before invoking the same helper:

- 0x3F18: Part index is copied into RAM[0x28], RAM[0x29] receives the Part's current selector value, and RAM[0x2A] is initialized to 0x40.
- 0x4849: RAM[0x28] receives the Part index, RAM[0x29] is cleared, and RAM[0x2A] is formed from a state bit plus 0x40.
- 0x4C8B: RAM[0x29] is derived from a masked runtime value and RAM[0x2A] receives the corresponding second input.
- 0x62C5: RAM[0x28] receives the Part index, RAM[0x29] is cleared, and RAM[0x2A] is set to 0x40.

This caller diversity confirms that 0x02D1 is a reusable per-Part conversion helper, not a one-off initialization step. Its two-byte output at `0x2000 + 2*PartIndex` is an intermediate numeric result. We still need to find the consumers of that cell before assigning it a synthesis-parameter name.


## 59. Consumer audit of the 0x2000 per-Part result and endpoint matcher

### 59.1 0x2000 + 2*PartIndex: producer confirmed, direct consumer not yet found

A full scan of direct `MOV DPTR,#0x20xx` instruction operands in the descrambled 64-KiB code image finds one direct reference to base `0x2000`: the store routine at 0x0392. It writes the two-byte result produced by 0x02D1 to `0x2000 + 2*RAM[0x28]`.

Other direct references in the 0x2050–0x2068 range are separate state cells (including the Part calibration byte at 0x2054 and mode/state bytes at 0x2064–0x2068). No direct immediate-address read of the per-Part result array was found in this pass.

This is an important negative result, not proof that the array is unused: indirect DPTR construction, register-indirect XDATA access, or a descriptor-driven access can evade a literal-address scan. The next pass must trace the dynamic address-generation patterns rather than assume a consumer.

### 59.2 Exact selector preprocessing in 0x0D0E

The entry sequence is unambiguous:

1. Load code-space table base 0x1208.
2. Convert RAM[0x29] with MOVC and store the converted value back to RAM[0x29].
3. Convert RAM[0x2A] with the same table and store it back to RAM[0x2A].
4. If RAM[0x50] is 0xFF, return immediately.
5. Otherwise copy RAM[0x50] into RAM[0x2D] and the page register A0, then enter the endpoint scan.

Thus the two selector inputs are destructively normalized before matching, and RAM[0x50] supplies the selected XDATA page. This confirms the table is part of the endpoint lookup path, but does not by itself establish the semantic meaning of the selector pair.

### 59.3 Candidate record filtering

The scan walks the endpoint-record area using the firmware's eight-byte record stride. Candidate records are not accepted merely because a slot exists: the code reads successive record bytes and applies masked signature tests before calling 0x0D80. The decisive control-flow fact is that 0x0D80 is reached only after all three tests pass; failed candidates advance the scan loop.

The current pass establishes the existence and ordering of those signature gates, but does not yet assign human-readable meanings to the masked fields. We will preserve them as raw signature predicates until the slot producer/initializer is decoded and the compared offsets are matched to their write sites.

### 59.4 Revised priority

The 0x2000 result array is not yet a proven audio-parameter store. The higher-value immediate target is now the endpoint record lifecycle: find who creates/initializes the eight-byte records, map every field write against the three 0x0D0E tests, then connect the accepted record to the 0x0A57 / 0x0DB7 output path.


## 60. Endpoint-record lifecycle: second pass

### 60.1 Confirmed readers and record stride

The 0x0D0E matcher uses RAM[0x2E] as the current record pointer and reads record bytes through the XDATA-indirect `MOVX A,@R1` path. The scan advances the candidate pointer in eight-byte steps. It applies masked tests to record bytes at offsets +0, +1, and +2 before calling 0x0D80. The match is therefore a structured record lookup, not a linear search over arbitrary parameter bytes.

The downstream routine 0x0A57 independently reads the same record through offsets +1, +2, +3, +4, and +7. In particular:
- +1 is tested for zero and retained as a working value.
- +4 is tested for zero and can supply a value combined with XDATA 0x2040+RAM[0x30].
- +7 is compared against R3 before the record is accepted for the ordinary path.
- +2 and +3 participate in the branch/control and arithmetic preparation.
This is direct evidence that the eight-byte record carries multiple typed fields consumed by the output preparation path. Their semantic names are still unknown.

### 60.2 0x0D80 updates the matched record

After a candidate passes the three signature predicates, 0x0D80 derives a value from RAM[0x29]/RAM[0x2A] and the matched record pointer. It writes the resulting byte to record offset +1, sets internal bit 0x09, calls 0x0A57, clears bit 0x09, and returns. This confirms offset +1 is a mutable field in the matched endpoint record, not just a static signature byte.

### 60.3 Two related scan/output paths

The code contains a second scan path beginning around 0x0F52. It also walks the page-0x80 record region with an eight-byte stride, filters candidates using masked signature values, and can call 0x0DB7 to emit a four-byte output packet. The discovery helper at 0x1009 scans the same page in eight-byte steps and recognizes records with the signature predicate `(value & 0x7E) == 0x16`, then submits the selected channel through 0x0DB7.

The same eight-byte record geometry is therefore used by both endpoint matching and endpoint discovery/output. The precise relationship between the 0x0D0E selector match and the 0x1009 signature-discovery path remains to be proven.

### 60.4 Current confidence boundary

Confirmed: eight-byte XDATA records; scan in the page-0x80 region; signature filtering; record offsets +1/+2/+3/+4/+7 read by 0x0A57; +1 rewritten by 0x0D80; accepted records feed the 0x0A57 -> 0x0DB7 preparation/output chain.

Not yet confirmed: the real hardware register meanings of the eight fields, whether the record is a hardware voice/channel descriptor or a transport/endpoint descriptor, and whether the 0x8000 packet directly controls the sound generator.


## 61. Endpoint record origin: firmware writes versus device-side state

### 61.1 Important negative finding

The endpoint scan area is selected by setting the external XDATA page register A0/P2 to 0x80. A scan of all immediate `MOV P2,#0x80` sites and the surrounding code shows that the firmware's ordinary endpoint routines read records from this page and submit four-byte commands through 0x0DB7. No eight-byte record initializer or bulk writer for the scanned endpoint-record array has been identified.

The confirmed direct packet writer 0x0DB7 writes only four consecutive bytes at XDATA 0x8000–0x8003. It does not populate the eight-byte candidate records used by 0x0D0E/0x0A57. Therefore, it would be incorrect to describe those eight-byte records as ordinary software-created Part descriptors.

### 61.2 Multiple packet producers

The four-byte output routine 0x0DB7 has callers in several independent subsystems, including early startup, endpoint lookup, descriptor processing, and record normalization. The call sites include 0x02C0, 0x0A4F, 0x0B53, 0x0D07, 0x0E1A, 0x0E67, 0x1045, 0x110A, 0x1E8A, 0x211F, 0x22F8, 0x236B, 0x26C9, 0x26DE, 0x2767, and 0x277E.

This breadth indicates that 0x8000–0x8003 is a shared command/output mailbox, not a dedicated single-purpose voice-parameter register block. The command's meaning depends on the producer and the four bytes supplied.

### 61.3 Table-driven command sequences

The code around 0x26A0 reads multiple four-byte tuples from code-space tables and submits them through 0x0DB7. It also contains comparison/verification passes against table-derived values. This is consistent with initialization or configuration command sequences for the external device interface, but the exact target and command semantics remain unverified.

### 61.4 Consequence for the reverse-engineering strategy

The eight-byte records on page 0x80 are best treated as device/interface-visible endpoint state until proven otherwise. The next decisive step is to decode the table-driven packet families around 0x26A0 and correlate their command bytes with the record signature predicates. This is more promising than searching for a nonexistent RAM-side initializer.


## 62. Reclassification of 0x26A0: table-driven external-interface self-test

### 62.1 The ROM source is address 0x0000, not a sound-preset table

The routine at 0x26A0 explicitly sets DPTR=0x0000 and uses `MOVC A,@A+DPTR` to read code-space bytes sequentially. The first bytes are the 8051 reset/interrupt vectors (`02 EB 32`, `FF...`, `02 27 F7`, `...`), followed by fixed numeric lookup data. These are not a named patch bank or a sequence of musical parameter presets.

### 62.2 Write-then-compare structure

The routine disables interrupts, calls 0x0E3A, selects external page 0x80, then repeatedly constructs four-byte packets from successive ROM bytes and sends them through 0x0DB7. The loop then performs a second pass using 0x0DCE and compares returned/read values against the same ROM byte stream. A mismatch takes a non-returning failure path; successful comparisons advance through the test sequence.

The companion helpers 0x0E3A and 0x0E21 inspect state on page 0x20, switch to page 0x80, and issue additional 0x0DB7 packets while polling internal handshake bits. The routine therefore has the structure of an external-interface / memory-path diagnostic, not normal musical voice initialization.

### 62.3 Correction to Section 61

The table-driven sequence at 0x26A0 must not be used as evidence for sound-engine command meanings. It is a diagnostic pattern sourced from the firmware image itself. The 0x8000–0x8003 mailbox remains a shared four-byte output interface, but the command semantics must be recovered from non-diagnostic callers and from the external-page state transitions.

### 62.4 Next high-value target

Prioritize the non-diagnostic producers around 0x1E8A, 0x211F, 0x22F8, 0x236B, 0x26C9/0x26DE, and the note/event path around 0x4256. Correlate their packet bytes with the 8-byte endpoint record fields and the status/pointer registers on page 0x80. This avoids spending time interpreting a self-test as the synthesizer protocol.


## 63. Non-diagnostic packet producers: first comparative pass

### 63.1 Scope and method

The ROM was re-read from the checked-in IC4 image after applying the documented address/data descramble. This pass compares the non-diagnostic packet call sites at 0x1E8A, 0x211F, 0x22F8, and 0x236B by inspecting their immediate setup and continuation, rather than assigning command meanings from the call address alone.

### 63.2 0x1E8A: record-walk output branch

The code immediately before 0x1E8A manipulates the current record pointer RAM[0x2E], performs XDATA-indirect reads/writes, and consults record data and flags. At 0x1E8A it calls 0x0DB7, restores/selects the page from RAM[0x2D], then continues the record walk at 0x19C2. The call is therefore embedded in a record-processing loop, not in the 0x26A0 diagnostic. The exact four packet bytes still require tracing the live register values at the call boundary.

### 63.3 0x211F: descriptor/selector processing branch

The preceding block at 0x20E8–0x211E writes a four-byte sequence to XDATA 0x8000–0x8003 using RAM[0x2B] and registers R5/R6/R7, then performs another packet submission at 0x211F after testing a selector derived from the current record and XDATA 0x2066. Following the call, the routine normalizes a low-three-bit selector and uses descriptor state including RAM[0x33]. This ties the packet to descriptor/record processing, but does not yet prove that the packet is a note-on or oscillator command.

### 63.4 0x22F8: conditional state-transition packet

The code leading to 0x22F8 tests RAM[0x2B] low-nibble values, internal state bits 0x00/0x01/0x02/0x0C, and a selector in RAM[0x40]. Only selected branches reach the 0x0DB7 call. The routine then checks internal bit 0x0A and compares record data while advancing through an eight-byte record structure. This is a conditional state/record transition packet, not a generic unconditional voice update.

### 63.5 0x236B: page-0x80 record scan/output

Immediately before 0x236B, the code prepares a value from RAM[0x2B] with its low nibble forced to 0x0F, selects page 0x80, and calls 0x0DB7. It then switches back to the page selected by RAM[0x2D] and continues the record walk. This call is directly associated with the endpoint-record scan/output mechanism.

### 63.6 Result and next decisive test

These four callers are not one uniform packet family: 0x1E8A and 0x236B are in record-walk paths; 0x211F is coupled to descriptor-selector normalization; 0x22F8 is gated by multiple internal state predicates. The shared 0x0DB7 mailbox therefore carries context-dependent operations. No packet has yet been assigned a sound-chip register meaning.

Next, recover the exact live R5/R2/R3/R4 values at each call boundary and compare them with the corresponding page-0x80 record bytes and the post-call status transitions. In parallel, trace 0x4256 from its entry through its Part-record lookup to identify which packet-producing branch is reached for an actual MIDI Note On.


## 64. MIDI event to Part-processing routine 0x4256

### 64.1 Confirmed call chain

The descrambled ROM contains direct LCALL 0x4256 sites at 0x56BB, 0x56C5, 0x5AC0, 0xAD6E, and 0xADBF. The two calls at 0x56BB/0x56C5 occur in the MIDI event-processing region around 0x5670–0x573A. Immediately before each call, the caller loads R7 from RAM[0x64], R5 from RAM[0x66], and R3 from RAM[0x67]. This is the strongest currently confirmed route from the parsed event state into the Part-processing routine.

The surrounding parser maintains event/channel fields in RAM[0x60]–RAM[0x67], checks event classes and channel-related state, and has separate branches for event handling. The exact semantic mapping of RAM[0x64], RAM[0x66], and RAM[0x67] should remain tied to the parser's writes rather than assumed from register convention alone; the observed call ABI is R7=RAM[0x64], R5=RAM[0x66], R3=RAM[0x67].

### 64.2 What 0x4256 does at entry

At 0x4256 the routine saves R7/R5/R3 into RAM[0x6E]/RAM[0x6F]/RAM[0x70]. It computes a 12-byte per-index workspace address in XDATA 0x2900 + 0x0C*RAM[0x6E], stores the incoming R5/R3 values in its first two bytes, then consults the 24-byte Part/runtime record at 0x7C00 + 0x18*PartIndex. It applies range checks and reads several fields at offsets including +0x1C, +0x26, +0x17, +0x19, and +0x1D. The value at +0x26 is passed through 0xABBF, the established velocity-curve mapper, before being written into the 12-byte workspace.

The routine also checks runtime state at XDATA 0x3700+PartIndex and 0x2F00+PartIndex, including a threshold comparison against 0x40. Depending on those conditions, it calls 0x695A, manipulates per-Part bitmaps through 0xAC00/0xAC88, loads descriptor selectors from the 0x2B98 area, and calls 0x1494. The descriptor-loader calls use distinct offsets (including Part-relative offsets 0x10, 0xC0, and 0xE0 in different branches), followed by a common final load path.

### 64.3 Important interpretation boundary

This establishes that 0x4256 is a Part-aware event-to-runtime-state preparation routine. It consumes a Part index plus two event values, consults velocity-curve and runtime-state data, updates the 12-byte intermediate descriptor/workspace, and invokes the dynamic descriptor loader. It does not directly call 0x0DB7 in the inspected body, and therefore it is not itself the final four-byte hardware packet writer. The downstream descriptor/record routines must be followed to determine when and how a note event reaches page 0x80 / mailbox 0x8000–0x8003.

### 64.4 Immediate next target

Trace writes to RAM[0x64], RAM[0x66], and RAM[0x67] in the parser before 0x56BB/0x56C5, then follow the 0x1494 branch selected by each event type. In parallel, identify which 0x4256 caller is the true incoming MIDI Note On path versus internal/timer or outgoing-event paths; the other direct call sites at 0x5AC0, 0xAD6E, and 0xADBF must not be conflated with the MIDI parser solely because they share the callee.


## 65. Classifying the 0x4256 entry paths and event ABI

### 65.1 Confirmed parser-side call sites

The parser block at 0x5670 begins by saving incoming R7 to RAM[0x64] and R3 to RAM[0x66]. It derives a dispatch class from R5 (the accumulator value is transformed by adding 0xF7 and compared against a small set of branch values), then selects one of several event paths. In the two branches at 0x56BB and 0x56C5, it reloads R7=RAM[0x64], R5=RAM[0x66], R3=RAM[0x67] and calls 0x4256. These are parser-originated calls, not diagnostic calls.

The parser also has separate branches around 0x56A0–0x56D0 that call 0x9968 or 0x51B6, indicating that not every parsed event enters 0x4256. The branch at 0x56BB/0x56C5 is conditional on parser dispatch state and should be treated as a specific event class rather than all MIDI messages.

### 65.2 Queue-side call at 0x5AC0

At 0x5AC0 the code reads event bytes from the 0x30E6/0x2B9F staging area, loads a value from 0x30E8 as a continuation/queue condition, and calls 0x4256. This sits immediately before the queue/transmit handling code around 0x5AE3, which also reads the 0x30E6 event staging byte and sends bytes through the ACIA helper 0xA7B3. It is therefore an event-queue path, but its relationship to the parser-originated calls at 0x56BB/0x56C5 must be resolved before calling it a second Note On route.

### 65.3 Remaining callers

The other direct callers, 0xAD6E and 0xADBF, occur in two repeated loops that select XDATA page 0x36, read/update bit state, save registers, and invoke 0x4256 with a computed index and fixed/derived arguments. Their surrounding structure is periodic or table-driven state processing, not the linear MIDI parser. They are likely internal event/Part refresh paths; no note-on semantic is assigned without tracing the producer data and the loop's trigger.

### 65.4 Revised event-path conclusion

The safest current model is:

- 0x56BB/0x56C5: parser-originated, class-specific Part update path into 0x4256.
- 0x5AC0: queued event-staging path into 0x4256, with adjacent MIDI transmit/queue logic.
- 0xAD6E/0xADBF: repeated page-0x36 state-driven calls into 0x4256.

The routine 0x4256 remains a Part/runtime-state preparation routine, not a proven final audio command writer. Its output feeds the 0x1494 descriptor loader and subsequent record-processing paths. The next decisive work is to resolve the event-class comparisons at 0x5670, follow the actual writes that populate RAM[0x67], and map the exact 0x1494 branch taken for the parser-originated call.


## 66. Parser dispatch guards around the 0x4256 route

### 66.1 Entry register contract and dispatch key

At the entry of the routine beginning at 0x5670, the firmware saves incoming R7 to direct RAM 0x64 and incoming R3 to direct RAM 0x66. The dispatch then tests the incoming R5 value by arithmetic comparisons: it first tests the value corresponding to R5=0x09 (ADD A,#0xF7 followed by JZ), then tests R5=0x02 (ADD A,#0xFE followed by JZ), and continues through additional decrement/branch cases. This is an event-class dispatcher; the input R5 is not simply the MIDI status byte already decoded by the separate channel-voice parser at 0x57A8.

The R5=0x09 branch initializes RAM[0x67] to zero. It then checks XDATA 0x30E4, compares XDATA 0x30E6 with saved R7/RAM[0x64], and on the matching path calls 0x9968 with R7=RAM[0x66], R5=RAM[0x67], and R3=RAM[0x67]. It subsequently tests XDATA 0x30E7. If 0x30E7 is nonzero, control leaves this path for 0x57A7; if it is zero, the routine reloads R7=RAM[0x64], R5=RAM[0x66], R3=RAM[0x67] and invokes 0x4256.

### 66.2 RAM[0x67] is not a universally fixed event field

Within the visible dispatcher path, RAM[0x67] is explicitly initialized to zero for the R5=0x09 class. Other branches use RAM[0x67] as an input to indexed arithmetic (for example, the path around 0x5770 shifts/masks RAM[0x66] and adds RAM[0x67] before forming an indexed XDATA access). This establishes RAM[0x67] as a branch-dependent auxiliary value, not a globally stable velocity or note field. Its producer for all entry classes remains to be traced.

### 66.3 Keep MIDI Note On/Off classification separate

The channel-voice parser at 0x57A8 independently extracts the status high nibble into RAM[0x60], channel nibble into RAM[0x63], data byte 1 into RAM[0x61], and data byte 2 into RAM[0x62]. It explicitly branches on status class 0x09 for Note On and class 0x08 for Note Off; Note On with data byte 2 equal to zero is redirected to the Note Off handling path. Those branches update active-note counter RAM[0x3039] and can call 0x4100.

No direct control-flow proof currently connects the R5=0x09 dispatcher branch at 0x5670 to the Note On branch at 0x57E8, nor proves that the 0x4256 call is itself Note On. Therefore the current evidence supports a distinct event-class dispatcher feeding Part preparation, while Note On/Off are separately identified in 0x57A8. The two paths must not be conflated until their caller and queue hand-off are traced.

### 66.4 Next trace target

Resolve the caller of the 0x5670 dispatcher and the producer of its R5/R7/R3 arguments; trace the staging bytes at XDATA 0x30E4–0x30E8; then follow the 0x4256 branch through 0x1494 and determine whether its state changes reach the endpoint scan/0x0DB7 output path. This is the shortest route to a defensible Note On-to-hardware-command chain.


## 67. XDATA 0x30E4–0x30E8 are mirrored Part-state fields, not raw MIDI bytes

### 67.1 Record-to-staging transfer at 0x9333–0x9400

The routine entered through the dispatch at 0x9333 selects a field from the 24-byte Part record at XDATA 0x7C10–0x7C14 and mirrors it into the 0x30E0–0x30E8 staging area. The field at 0x7C10 is shifted right by two and masked to six bits, then stored in 0x30E4; its low two bits are separately stored in 0x30E1. The 0x7C11 and 0x7C12 bytes are copied to 0x30E0 and 0x30DF. The 0x7C13 byte is split into compact fields stored at 0x30E5, 0x30E2, 0x30EA, 0x30EB, and 0x30EC. The 0x7C14 byte is similarly split into 0x30E6, 0x30E7, and 0x30E8, with a loop over 0x0C Part/index values invoking 0x4029.

### 67.2 Reverse transfer at 0x9409–0x9477

A complementary routine reads 0x30E4 and the adjacent staging fields, recombines the packed bit fields, and writes the reconstructed bytes back to 0x7C10–0x7C14. In particular, it rebuilds 0x7C13 from 0x30E5/0x30E2/0x30EA/0x30EB/0x30EC and rebuilds 0x7C14 from 0x30E7/0x30E6/0x30E8/0x30E9. This establishes the 0x30E* block as a packed mirror/edit staging representation of Part-record fields, not a simple raw MIDI event buffer.

### 67.3 Consequence for the 0x5670 dispatcher

The checks of 0x30E4, 0x30E6, and 0x30E7 inside the 0x5670 dispatcher therefore operate on this mirrored Part-state representation. In the R5=0x09 branch, the dispatcher compares 0x30E6 with saved R7 and tests 0x30E7 after calling 0x9968; these are state/selector guards, not sufficient evidence of MIDI Note On/Off. The earlier interpretation that 0x30E4–0x30E8 might be a generic event staging packet is superseded by the record-mirroring evidence.

### 67.4 IRQ context

The interrupt handler at 0x3DF0 also reads 0x30E5 and 0x30E4 while processing a separate interrupt-side state path. It checks 0x30E5 against 1 and can update XDATA 0x2B8D; the surrounding interrupt dispatch also routes received serial bytes into queue producers 0xA831/0xA7DE. This reinforces that the 0x30E* fields participate in shared firmware state, but does not by itself prove they contain MIDI data.

### 67.5 Revised conclusion

The 0x5670 dispatcher must be interpreted as a Part-state/event dispatcher whose guards consult the packed mirror of record 0x7C10–0x7C14. It is not yet proven to be called directly from the MIDI Note On/Off parser. The MIDI channel-voice parser at 0x57A8 remains the separately established Note On/Off path. The next trace should identify the dispatch mechanism/caller for 0x5670 and follow the Part-record changes into 0x4256/0x1494 and the downstream endpoint transaction machinery.


## 68. Correct entry point and Note On/Off fan-out into 0x5671

### 68.1 Address correction

The byte at 0x5670 is RET (0x22); the dispatcher body begins at 0x5671. There are no direct LCALL/LJMP references to 0x5670. Five direct LCALLs target 0x5671, at 0x598A, 0x5999, 0x59A8, 0x59B7, and 0x5A04. The earlier shorthand “dispatcher 0x5670” should therefore be read as the code block beginning at 0x5671, not a callable entry at 0x5670.

### 68.2 Proven upstream MIDI Note On/Off relationship

The callers at 0x598A–0x59B7 are inside the routine beginning at 0x5940. That routine is reached from the channel-voice parser at 0x57A8 through the Note On/Note Off handling flow. It fans out four per-Part invocations using R7 values 0x0C, 0x0D, 0x0E, and 0x0F, while passing the saved event bytes from RAM[0x60], RAM[0x61], and RAM[0x62] into the 0x5671 dispatcher. A fifth call at 0x5A04 passes R7=RAM[0x63] and the same event-byte tuple. Thus 0x5671 is indeed reached from the MIDI channel-voice event-processing path, but it is a per-Part fan-out/eligibility stage rather than the status-byte decoder itself.

### 68.3 Exact dispatcher arguments

The repeated caller sequence loads R7 with 0x0C..0x0F (or RAM[0x63] in the final path), R5 from RAM[0x61], and R3 from RAM[0x62], then calls 0x5671. RAM[0x60] (status class) is tested in the surrounding parser logic; RAM[0x61] and RAM[0x62] are the two MIDI data bytes; RAM[0x63] is the extracted MIDI channel nibble. This clarifies the event ABI: the dispatcher receives an index/selector in R7, MIDI data byte 1 in R5, and MIDI data byte 2 in R3. It does not receive the raw status byte in R5.

### 68.4 Note On versus Note Off scope

The caller block is shared by the channel-voice parser's Note On and Note Off processing, so calls into 0x5671 are not exclusive to Note On. The parser separately treats Note On velocity zero as Note Off. The exact internal sub-branch in 0x5671 depends on the event data and Part-state tests; no single 0x4256 call should be labeled “Note On” without retaining that upstream status context.

### 68.5 Revised chain

The supported chain is now: MIDI channel-voice parser 0x57A8 (status/data extraction and Note On/Off classification) -> event handling/fan-out routine around 0x5940 -> per-Part calls to dispatcher 0x5671 -> conditional Part-state processing, including 0x4256 and other helpers. The XDATA 0x30E4–0x30E8 fields are packed mirrors of Part-record bytes, consulted by dispatcher guards; they are not the raw MIDI packet.


## 69. Separate external-bus writes inside Part event preparation

### 69.1 0x4256 does not directly call mailbox writer 0x0DB7

A direct-call scan of the descrambled ROM confirms no LCALL 0x0DB7 inside 0x4256. Its body instead calls, among other helpers, 0xABBF, 0xAC00, 0xAC88, 0x695A, 0x418E, and 0x1494. The mailbox writer 0x0DB7 has a separate set of callers, including 0x0A57 (through 0x0D80), 0x0D07, 0x0E1A, 0x0E67, 0x1045, 0x110A, and table/transfer routines around 0x26C9–0x277E. Therefore the path from MIDI event handling to the 0x8000 mailbox is not yet demonstrated as a direct continuation of 0x4256.

### 69.2 0xAC00 is an external-memory bus write sequence

The code at 0xAC00 uses MOV P2,#0x35 / MOV P2,#0x36 (encoded 75 A0 35/36) and MOVX @R0,A / MOVX A,@R0 (encoded F2 / E2) to transfer a sequence of eight bit values through the external bus. It iterates bit positions 0–7, sets the corresponding bit in a byte, writes that byte at the selected external address, then switches the P2 page and reads/modifies the device-side value before continuing. This is materially different from writing four bytes to XDATA 0x8000–0x8003.

### 69.3 0x4256 calls the external-bus helpers in Part context

At 0x4337, 0x4256 passes R6/R5-derived values to 0xAC00 after writing a selector/value into XDATA 0x2Bxx. Later, at 0x43E5, it prepares a value and calls 0xAC88. The same routine then conditionally loads descriptor pointers and calls 0x1494 at 0x4400, 0x442C, 0x4455, and 0x44A6. Thus 0x4256 combines Part-record interpretation, external-bus transactions, and descriptor loading; it is not merely a mailbox packet builder.

### 69.4 Current architectural distinction

Two hardware-facing paths are now evidenced separately:

- External bus: 0x4256 -> 0xAC00 / 0xAC88, using P2 page selection and MOVX @R0 operations.
- Mailbox transaction: callers prepare R5/R2/R3/R4 and call 0x0DB7, which writes XDATA 0x8000–0x8003 and updates internal handshake bits.

The exact external device identity and semantic meaning of the P2 pages remain unconfirmed. Likewise, a complete causal route from a MIDI Note On/Off event through Part processing to a particular 0x0DB7 caller remains to be reconstructed; do not assume the two paths are equivalent.


## 70. External-bus address arithmetic and bit-lane selection

### 70.1 Shared external address calculation

Both 0xAC00 and 0xAC88 begin by calculating an 8-bit external offset from R7 and R5. The instruction sequence multiplies R7 by 0x10 and saves the low result in R0, then divides R5 by 8 (`MOV B,#8; DIV AB`), adds the quotient to R0, and retains the remainder in B. The resulting offset is therefore `R0 = (16*R7 + floor(R5/8)) mod 256`, while `B = R5 mod 8`. The selected external page is then P2=0x35 or P2=0x36. This is a banked external-memory access pattern, not an access to XDATA 0x8000.

### 70.2 0xAC00: explicit 8-way bit-position dispatch

At 0xAC00, after the shared address calculation, the firmware loads A with 0x0E, multiplies by the retained remainder in B, loads DPTR=0xAC17, and executes `JMP @A+DPTR`. The 14-byte-stride dispatch selects one of eight short code sequences. Each sequence reads the byte at the computed R0 offset with P2=0x35, sets the corresponding accumulator bit, and writes it back; it then selects P2=0x36, reads the corresponding byte, clears that bit, and writes it back. The repeated code explicitly uses ACC bit 0 through bit 7. Thus the remainder `R5 mod 8` selects the bit lane, while the quotient contributes to the byte offset.

### 70.3 0xAC88: related but not identical update operation

0xAC88 repeats the same R7*16 plus R5/8 address calculation and selects P2=0x35. It then computes a 17-byte-stride dispatch from R3 (`A=0x11; MUL AB`) into the code table beginning at 0xACA1. The selected block updates the corresponding ACC bit at the P2=0x35 location and conditionally updates the P2=0x36 location using a bit test against B. The code blocks are structurally distinct from the 14-byte table in 0xAC00; do not describe 0xAC88 as a simple duplicate or assume its R3 argument has the same meaning as R5's remainder. The exact semantic interpretation of R3 and the external device's register map remain open.

### 70.4 Caller constraints and current conclusion

The only direct call to 0xAC00 found in the descrambled ROM is at 0x433D; the only direct call to 0xAC88 is at 0x43E8. Both are within 0x4256, which supplies R7/R5/R3 from its Part/event-processing context. The bank values 0x35 and 0x36, the computed byte offset, and the bit-lane dispatch are confirmed from instruction semantics. The physical device identity and the meaning of the two banks are not established by this code alone.


## 71. Part-field translation helper 0x695A and its separation from bus writes

### 71.1 0x695A is a Part-field mapper, not a hardware transaction

The routine at 0x695A reads the Part record byte at offset +0x19 from `0x7C00 + 24*R7`. It classifies the value into several ranges, consults lookup table 0x72DA (and, in a secondary path, 0x72EA), and writes the mapped result into the Part descriptor at `0x2900 + 12*R7`, offset +3. The helper therefore translates a stored Part-record field into a compact descriptor field; it does not perform MOVX bus access or call the 0x0DB7 mailbox writer.

### 71.2 Use inside 0x4256

0x4256 calls 0x695A at 0x43D0 after loading the current Part index and event/Part context into registers. This call is adjacent to the later 0xAC88 external-bus operation, but the two operations are distinct: 0x695A updates the in-memory descriptor using a ROM lookup, whereas 0xAC88 performs the banked P2/MOVX bit update. The caller's ordering shows descriptor/Part preparation around the bus operation, not that the lookup result itself is a bus payload.

### 71.3 Independent callers corroborate helper role

Other direct callers include 0x5345 and 0x6BE1. The 0x5345 path also supplies a Part index and zeroed auxiliary registers before calling 0x695A. This supports interpreting 0x695A as a reusable Part-field translation helper, rather than a special-case MIDI or endpoint routine. The exact user-facing parameter represented by record offset +0x19 remains unidentified.


## 72. Clarifying the Part lookup tables and correcting helper boundaries

### 72.1 0x72DA and 0x72EA belong to adjacent routines, not one helper

A byte-accurate boundary check shows 0x695A ends with RET at 0x69DA. The next routine begins at 0x69DB and contains the accesses to table 0x72EA. Therefore 0x695A uses lookup table 0x72DA; the separate helper at 0x69DB uses 0x72EA. The earlier Section 71 wording that grouped both tables under 0x695A is corrected here.

### 72.2 0x72DA is a nonlinear translation table

The table beginning at 0x72DA contains a compact sequence of mapped values, including a descending set near its beginning and a later range of small control values followed by a rising value range. The 0x695A routine selects table entries after classifying the Part record's byte at offset +0x19. The output is stored at descriptor offset +3. This confirms a nonlinear parameter conversion, but the exact front-panel parameter name is not identified from firmware bytes alone.

### 72.3 Part initialization establishes a baseline, not a sound-chip register map

The initializer around 0xB650 writes defaults into the 24-byte Part records at 0x7C00 + 24*index. The visible initialization includes fixed values in offsets +0x04 through +0x17, with conditional initialization of +0x06, while the later runtime mapper reads +0x19 (a byte beyond the 24-byte record's nominal +0x17 extent). This is a warning that the record stride/overlap and the exact record base must be followed carefully: do not label +0x19 as a field of the same 24-byte record without resolving whether the runtime pointer uses a different base or extended record layout.

### 72.4 Hardware-bank interpretation remains bounded

P2=0x35 and P2=0x36 are confirmed external address-page selections used by MOVX @R0 operations. The code demonstrates bit-set/bit-clear behavior selected by computed code branches. It does not reveal the physical chip identity or a named register map. The safe emulator model at this stage is an abstract pair of 256-byte banked bit-addressable spaces with exact access ordering preserved, pending board-level mapping evidence.


## 73. Внешние страницы P2=0x35/0x36: инициализация, битовые операции и обслуживание

### 73.1 Это две страницы внешней XDATA RAM, а не доказанные регистровые банки чипа

Повторный полный поиск по descrambled ROM подтверждает пять непосредственных установок P2=0x35 (0xABEE, 0xAC0D, 0xAC95, 0xAD37, 0xAD7D) и двадцать установок P2=0x36 (включая 0xABF7, 0xAC1B...0xAC7D, 0xACA5...0xAD1C, 0xAD4C, 0xAD94, 0xADCE).

В 0xABEE выполняется:
- P2=0x35, R0=0, A=0; MOVX @R0,A, затем DJNZ R0 с возвратом на запись.
- R0 проходит полный 8-битный диапазон, включая переход 0x00 -> 0xFF -> 0x00; таким образом обнуляется 256 байт страницы.
- Затем та же операция повторяется при P2=0x36.

Следовательно, наиболее точная интерпретация — две 256-байтовые страницы внешней XDATA RAM, выбираемые старшим адресным байтом P2 при MOVX @R0. Они не являются bit-addressable memory в смысле внутренней RAM 8051: прошивка сама читает байт, меняет отдельный бит и записывает байт обратно. Физическое размещение RAM/логики на плате и назначение страниц всё ещё не установлены.

### 73.2 0xAC00: установка бита в странице 0x35 и сброс соответствующего бита в 0x36

Вычисление адреса:
- R0 = (16 * R7 + floor(R5 / 8)) mod 256.
- B = R5 mod 8; вычисленный переход выбирает одну из восьми ветвей.
- В странице 0x35 выбранный бит устанавливается; в странице 0x36 бит с тем же номером сбрасывается.

### 73.3 0xAC88: отдельная операция с селектором R3

R0 вычисляется тем же способом из R7 и R5. Затем R3 * 0x11 выбирает одну из ветвей длиной 17 байт. Ветви всегда меняют выбранный бит страницы 0x35; изменение страницы 0x36 условно и зависит от проверки B.6 (bit address 0xF6), а не от ACC.6 и не от P3.6. Поэтому R3 нельзя отождествлять с остатком R5 или с номером бита без дополнительного доказательства.

В 0x4256 перед 0xAC88 значение из XDATA по адресу 0x2FA2 + R6 считывается в RAM[0x71] и затем передаётся в R3. Это подтверждает зависимость селектора AC88 от индексированного массива в области 0x2Fxx, но пока не раскрывает смысл элемента массива и природу индекса R6.

### 73.4 Периодическое обслуживание страниц и связь с Part

Область 0xAD2A–0xAD8D проверяет состояние страницы 0x35; 0xAD8E–0xADD0 — страницы 0x36. Обе процедуры используют адреса, производные от R7, сканируют/проверяют биты внешней страницы и при определённых условиях вызывают 0x4256. После обработки выполняется повторная проверка соответствующего бита.

Это важное подтверждение двустороннего цикла: 0x4256 формирует изменения страниц через 0xAC00/0xAC88, а периодические процедуры ADxx наблюдают эти страницы и возвращаются в Part-aware обработчик. Но точная семантика флагов и причинно-следственная связь каждого отдельного MIDI-события с конкретным байтом страницы пока не доказаны.

### 73.5 Границы доказанного

- Подтверждено: страницы 0x35/0x36 имеют по 256 байт и обнуляются при инициализации.
- Подтверждено: AC00 и AC88 выполняют read-modify-write отдельных битов на этих страницах.
- Подтверждено: процедуры ADxx сканируют обе страницы и вызывают Part-aware обработчик 0x4256.
- Не установлено: физический тип/адрес микросхемы, внешнее назначение каждой страницы, точная роль R6 и содержимое массива 0x2FA2+R6.
- Не установлено: является ли каждый обслуживаемый флаг запросом голоса, завершением, освобождением или иным состоянием; такие названия нельзя вводить в эмулятор до трассировки всех producers/consumers.


## 74. Карта соседних XDATA-полей 0x2FA0–0x2FB6 и ограничение индекса R6

### 74.1 Подтверждённые обращения

Повторный просмотр всех прямых загрузок DPTR и индексных обращений в ROM выявил следующие группы:

- 0x2FA0: прямые чтения/записи в 0x5A0E, 0x5A68, 0xBCF5, 0xBD11, 0xBD35, 0xC164, 0xC184, 0xC1DB, 0xC1FB. В 0x5A0E значение сравнивается с 2; в 0x5A68 загружается в R7 перед вызовом 0xC28C.
- 0x2FA1: участвует в последовательностях 0x5A50 и 0xBCF0, а также в ветвях 0xC180/0xC1FB.
- 0x2FB2: используется в 0x5A53, 0xBD19, 0xBD3D, 0xC171, 0xC189, 0xC1E8 и 0xC200.
- 0x2FB4: часто читается, очищается или инкрементируется в диапазонах 0x3E98, 0x5BB2–0x5BE0 и 0xC0A2–0xC287; это общий управляющий/счётный байт, но его точное значение зависит от вызываемого обработчика.
- 0x2FB5 и 0x2FB6: читаются в 0x5A1B/0x5A21 и 0x5A5D; используются также обработчиками 0xC1A2, 0xC1CC, 0xC1D4, 0xC229 и 0xC239.

### 74.2 Что означает чтение 0x2FA2 + R6 в 0x4256

В 0x43D6–0x43E8 прошивка вычисляет DPTR = 0x2FA2 + R6, читает байт, сохраняет его в RAM[0x71] и передаёт в R3 при вызове 0xAC88.

Это индексное чтение лежит в промежутке 0x2FA2–0x2FB1, но пока не найдено прямого кода инициализации или записи именно в этот диапазон. R6 не сохраняется в локальную RAM в начале 0x4256 и не совпадает с явно сохранённым индексом Part R7. Следовательно, нельзя автоматически называть этот массив таблицей параметров Part: R6 может быть самостоятельным индексом/контекстом вызывающего кода.

### 74.3 Соседняя MIDI-output ветвь не доказывает назначение массива

В 0x5A50–0x5A70 соседние поля 0x2FB2, 0x2FA1, 0x2FB5, 0x2FB6 и 0x2FA0 собираются в регистры перед вызовом 0xC28C; далее управление возвращается в MIDI-output участок, который использует очередь и передатчик 0xA7B3. Это подтверждает, что часть области 0x2FA0–0x2FB6 участвует в управляющем состоянии MIDI-output/сервисной логики. Но без полной трассировки 0xC28C и вызывающих контекстов это не даёт права переносить такое назначение на индексный массив 0x2FA2–0x2FB1.

### 74.4 Вывод для эмулятора

Пока следует разделять:
1. доказанные поля 0x2FA0, 0x2FA1, 0x2FB2, 0x2FB4–0x2FB6 с несколькими подтверждёнными контекстами чтения/записи;
2. неразмеченный диапазон 0x2FA2–0x2FB1, из которого 0x4256 читает элемент по R6;
3. Part record 0x7C00 + 24*R7 и descriptor 0x2900 + 12*R7.

Связь второго диапазона с Part/voice/endpoint остаётся открытой. Не объединять его с Part record без трассировки записи и диапазона R6.


## 75. Разделение MIDI-output serializer и Part-side 0x2FA2+R6 lookup

### 75.1 0xC28C — подтверждённый сериализатор последовательности через MIDI TX

В 0xC28C регистры R5/R6/R7 сохраняются в RAM[0x65..0x67]. Процедура блокирует внутренний флаг 0x21, затем передаёт через 0xA7B3 последовательность фиксированных байтов (включая 0xF0, 0x3F, значение из XDATA 0x3702, 0x22 и 0x44), затем значения R5/R6/R7. Далее вызывается 0xBDDF для дополнительного потока байтов, после чего флаг 0x21 восстанавливается.

0xA7B3 ранее идентифицирован как путь записи в ACIA MIDI transmitter. Поэтому 0xC28C — MIDI-output сериализатор/передатчик структурированной последовательности, а не процедура чтения массива 0x2FA2+R6 и не звуковой голосовой генератор.

### 75.2 Контекст 0x5A68

В 0x5A50–0x5A70 собираются значения из 0x2FB2, 0x2FA1, 0x2FB5/0x2FB6 и 0x2FA0; последнее помещается в R7, после чего вызывается 0xC28C. Это доказывает, что эти поля формируют параметры передаваемой MIDI-output последовательности в данном пути. Точное назначение каждого байта последовательности не установлено.

### 75.3 0x2FA2+R6 остаётся отдельным неразмеченным доступом

В 0x4256 вычисление DPTR = 0x2FA2 + R6 не встречается как прямой MOV DPTR,#0x2FA2 в других местах ROM. Поиск прямых адресных констант 0x2FA2–0x2FB1 не обнаружил статических ссылок; это не исключает косвенных записей через вычисленный DPTR, общие копировщики или циклы.

Вызовы 0x4256 приходят из:
- 0x56BB и 0x56C5 — MIDI/event path;
- 0x5AC0 — output/service path;
- 0xAD6E и 0xADBF — периодическое обслуживание двух внешних страниц.

Поскольку 0x4256 не сохраняет R6 в начале, его значение является входным контекстом вызывающей стороны. Пока не восстановлено, кто и где задаёт R6 во всех пяти контекстах. Это следующий приоритет: обратная трассировка R6 отдельно для каждого caller, затем поиск computed-DPTR write path в 0x2FA2–0x2FB1.

### 75.4 Исправление границы предыдущего вывода

Отсутствие прямых MOV DPTR,#0x2FA2..0x2FB1 означает только отсутствие статических абсолютных ссылок этой формы. Оно не доказывает отсутствие записей в диапазон. До завершения поиска вычисляемых указателей диапазон следует считать неразмеченным, а не неизменяемым или read-only.


## 76. Пять контекстов вызова 0x4256 и входной регистр R6

### 76.1 Пролог 0x4256 не инициализирует R6

Вход 0x4256 сохраняет только R7, R5 и R3 в RAM[0x6E], RAM[0x6F], RAM[0x70]. R6 остаётся нетронутым и используется позднее при вычислении DPTR=0x2FA2+R6. Следовательно, R6 — входной контекст вызывающей стороны, а не локально вычисленный индекс внутри 0x4256.

### 76.2 Пять call sites

- 0x56BB и 0x56C5: перед вызовом загружаются R7=RAM[0x64], R5=RAM[0x66], R3=RAM[0x67]. R6 в видимом call-site блоке не загружается.
- 0x5AC0: перед вызовом загружается R7=RAM[0x5E], R5=RAM[0xE6], R3=RAM[0x9F]. R6 в локальном блоке также явно не загружается.
- 0xAD6E и 0xADBF: две почти симметричные ветви периодического обслуживания страниц 0x35 и 0x36. Перед вызовом вычисляются R5 и R3; R6 не загружается непосредственно перед LCALL.

Отсутствие MOV R6 непосредственно перед LCALL не доказывает, что R6 не менялся выше по потоку. Для каждого caller требуется проследить предшествующую последовательность и сохранение register bank.

### 76.3 Периодические процедуры ADxx: точнее о цикле

0xAD2A–0xAD8D и 0xAD8E–0xADD0 — симметричные обработчики страниц 0x35/0x36. Они формируют индекс/смещение через арифметику с константой 0x10, затем используют R2/R3 как счётчик/адресный контекст и вызывают 0x4256. После возврата восстанавливают сохранённые регистры и выполняют bit-level проверку/обновление внешней страницы.

Это подтверждает, что R6 нельзя без анализа register-bank state отождествлять с индексом цикла R2/R3.

### 76.4 Разделение MIDI-output

0x5AC0 вызывается из очереди MIDI-output после чтения значения RAM[0x5E]. Внутри 0x4256 это отдельный caller от incoming channel-voice path 0x56BB/0x56C5 и от периодических ADxx обработчиков. Следовательно, общий Part-aware обработчик используется в нескольких runtime-контекстах, а не только при Note On/Off.

### 76.5 Следующий обязательный шаг

Для R6 необходимо восстановить register-bank selection (PSW.RS1:RS0), все предшествующие загрузки R6 и PUSH/POP/сохранения на каждом из пяти путей. Только после этого можно установить, является ли R6 Part index, voice slot, loop counter или иным контекстом. До такой проверки массив 0x2FA2–0x2FB1 остаётся неразмеченным.

## 77. Проверка адресной арифметики 0x695A: исправление смещения Part record

### 77.1 Что реально вычисляет код

Повторная проверка байтов вокруг 0x695A/0x6960 выявила важную неоднозначность в прежней интерпретации. В 0x6960 код формирует адрес:
- R7 умножается на 0x18 (24 байта);
- к младшей части адреса прибавляется 0x19;
- старшая часть базируется на 0x7C00;
- затем выполняется MOVX read.

Эффективный адрес при обычной арифметике: 0x7C00 + 0x18*R7 + 0x19, а не 0x7C00 + 0x18*R7 + 0x17.

### 77.2 Следствие

Если массив действительно состоит из записей со stride 0x18, чтение +0x19 попадает на смещение +1 следующей записи (для R7<максимального индекса), а не внутрь текущей 24-байтовой записи. Поэтому прежнее описание 0x695A как чтения поля Part record +0x19 нельзя трактовать как поле внутри 24-байтовой записи.

Пока не доказано, что 0x7C00 — начало именно того же массива 24-байтовых записей, и не восстановлена семантика соседнего байта, корректная формулировка такова: функция индексирует базу 0x7C00 шагом 0x18 и читает байт по смещению 0x19 от выбранного шага. Возможны отдельная соседняя таблица/смежная структура либо ошибка в прежней модели структуры.

### 77.3 Что следует перепроверить

- все записи в диапазон 0x7C00–0x7Dxx, особенно stride и границы массива;
- инициализацию массива и фактическое число записей;
- вызовы 0x695A с разными R7 и соответствующие значения соседних байтов;
- адреса 0x4256, где используются смещения +0x17, +0x1C и +0x26, чтобы отделить разные структуры и не приписывать все поля одному 24-байтовому record.

До этой проверки поле не называется Part parameter +0x19; это только вычисляемый адрес чтения.

## 78. R6 и выбор банка регистров: границы подтверждённого вывода

Проверка кода вокруг всех пяти вызовов 0x4256 не обнаружила явной загрузки R6 непосредственно перед LCALL:
- 0x56BB/0x56C5: загружаются R7, R5, R3, но не R6;
- 0x5AC0: загружаются R7, R5, R3, но не R6;
- 0xAD6E/0xADBF: перед вызовом сохраняются R0–R4 и R7, но не R6.

В проверенных окнах вокруг этих call sites нет явного переключения PSW.RS1:RS0. Это не доказывает, что глобально прошивка никогда не меняет банк: для окончательного вывода нужна проверка всех записей PSW и границ вызывающих процедур. Однако на текущем уровне доказательств нельзя объяснять различия R6 скрытым bank switch.

Практическое следствие: R6 является незафиксированным входным состоянием этих пяти путей. Его значение может приходить от более раннего кода или сохраняться между обработчиками. Не использовать R6 как Part index до восстановления полного потока данных.

## 79. Ограничение по области 0x2FA2–0x2FB1

Найденные статические абсолютные обращения к соседним адресам 0x2FA0, 0x2FA1 и 0x2FB2 не дают доказательства записи в каждый байт 0x2FA2–0x2FB1. В 0x4256 чтение по вычисленному адресу 0x2FA2+R6 подтверждено; источник записи в эту область пока не найден. Обобщённые MOVX @DPTR копировщики и косвенные указатели остаются предметом отдельного анализа. Диапазон сохраняется как неизвестный, а не как пустой или неиспользуемый.

## 80. Отдельный MIDI-командный диспетчер C000–C2C8 и состояние 0x2Fxx

### 80.1 C000–C2C8 — отдельная управляющая ветвь, не аудиогенератор

В области C000 находится набор процедур, который передаёт через ACIA (0xA7B3) фиксированные последовательности байтов и обрабатывает входной код команды в RAM[0x5E]. По адресу 0xC0A0 начинается проверка состояния XDATA[0x2FB4]; далее таблица переходов/ветвление направляет команды к обработчикам C0ED–C280. Это отдельный управляющий протокол. Само наличие MIDI-передачи не означает, что эти процедуры формируют звук.

### 80.2 Подтверждённые записи управляющих полей

В обработчиках C000–C2C8 обнаружены абсолютные записи:
- 0x2FA0 и 0x2FA1 получают значения из RAM[0x5E] в нескольких ветвях;
- 0x2FB2 получает код команды в отдельных обработчиках;
- 0x2FB4 используется как состояние/селектор: обнуляется, инкрементируется, сравнивается с кодами 0x11, 0x3F, 0x7E, 0x22, 0x44, 0x52, 0xF0 и другими;
- 0x2FB5/0x2FB6 используются как соседние счётчики/поля и изменяются в нескольких ветвях;
- 0x2FF7 также участвует в передаче двухбайтовых данных.

Это позволяет классифицировать 0x2FA0/0x2FA1/0x2FB2–0x2FB6 как часть состояния управляющего обмена, но конкретные названия каждого поля пока не назначаются.

### 80.3 Что показал поиск по диапазону 0x2FA2–0x2FB1

Повторный поиск всех абсолютных MOV DPTR immediate адресов 0x2Fxx в прошивке не выявил прямого обращения к 0x2FA2–0x2FB1. В обнаруженных C000–C2C8 обработчиках записи идут в 0x2FA0, 0x2FA1, 0x2FB2 и 0x2FB4–0x2FB6, но не в искомый промежуток.

В 0x4256 остаётся подтверждённым чтение по вычисляемому указателю 0x2FA2+R6. Источник заполнения этой области не установлен. Нельзя объявлять диапазон неиспользуемым: ещё требуется проверить общие функции копирования XDATA, адресацию через MOVX @R0 и передачу указателей через RAM.

### 80.4 0xC28C — сериализатор ответа

0xC28C формирует последовательность байтов через 0xA7B3, включая фиксированные маркеры, данные XDATA[0x3702] и поля RAM[0x65–0x67], после чего передаёт дополнительный блок через 0xBDDF. Это подтверждает роль C28C как сериализатора MIDI/управляющего сообщения. Он не является доказанным голосовым генератором и не раскрывает физическое назначение внешнего аудиоустройства.

## 81. Перекрёстная проверка структуры 0x7C00 и чтения 0x695A

### 81.1 Размер шага 0x18 подтверждён независимыми процедурами

В процедуре инициализации около 0xB665 используется умножение индекса на 0x18 и база 0x7C00. В цикле инициализируются байты записи по смещениям +0x15, +0x16 и +0x17; соседние процедуры также обращаются к смещениям +0x04…+0x17. Это независимое подтверждение шага 24 байта для массива, начинающегося в 0x7C00.

### 81.2 Адрес 0x695A теперь проверен против инициализатора

В 0x695A адрес читается как:
0x7C00 + 0x18*R7 + 0x19.

Поскольку шаг массива равен 0x18, это не поле текущей записи: при R7 меньше последнего индекса адрес равен байту +1 следующей записи. Следовательно, прежняя гипотеза о поле record+0x19 опровергнута именно перекрёстным сравнением с инициализатором массива.

### 81.3 Что делает 0x695A после чтения

После чтения байта процедура классифицирует его значение и через таблицы 0x72D9/0x72DA формирует результат, который записывает в Part descriptor по адресу 0x2903 + 12*R7 (см. также код около 0x69D0). Значит, результат используется как descriptor field +3, но исходный байт читается из следующего 24-байтового элемента относительно индекса R7.

### 81.4 Caller context

- 0x43D0 вызывает 0x695A в ходе обработки Part/runtime path; непосредственно перед вызовом R7 загружен из сохранённого контекста RAM[0x6E].
- 0x5345 вызывает 0x695A после чтения и проверки поля по адресу 0x7C00 + 0x18*RAM[0x68] + 0x19 — это тот же сдвиг на +0x19.
- 0x6BE1 вызывает 0x695A с R7=RAM[0x6D].

Нельзя пока решить, является ли переход к следующей записи намеренной связью между соседними слотами или ошибкой/особенностью индексации. Но теперь доказано, что это реальное чтение соседнего элемента при обычной модели массива, а не внутреннее поле текущей 24-байтовой записи.

### 81.5 Исправление для модели данных

Поле record+0x19 удаляется из описания 24-байтовой записи как недопустимое. До восстановления смысла соседнего элемента использовать нейтральное обозначение: cross_record_source = XDATA[0x7C00 + 0x18*index + 0x19]. Результат преобразования записывается в descriptor[index]+3.

## 82. Критическое исправление: индекс чтения 0x2FA2 — RAM[0x6E], не R6

### 82.1 Реальная адресная последовательность в 0x4256

Пролог 0x4256:
- 0x4256: MOV RAM[0x6E],R7;
- 0x4258: MOV RAM[0x6F],R5;
- 0x425A: MOV RAM[0x70],R3.

Позже, по адресу 0x43D6, последовательность байтов:
74 A2 25 6E F5 82 E4 34 2F F5 83 E0 F5 71
означает:
- A = 0xA2;
- ADD A,RAM[0x6E];
- DPL = A;
- DPH = 0x2F;
- MOVX A,@DPTR;
- сохранить прочитанный байт в RAM[0x71].

Следовательно, эффективный адрес — XDATA[0x2FA2 + RAM[0x6E]]. RAM[0x6E] — сохранённый входной R7, а не R6.

### 82.2 Роль R6 внутри 0x4256

В области 0x4273 действительно есть MOV R6,#0 (7E 00). Далее R6 участвует в парной 16-битной арифметике с R7 при вычислении промежуточных адресов/границ в цикле около 0x4277–0x42CA. Это отдельное использование регистра; к чтению 0x2FA2 по адресу 0x43D6 оно не относится.

### 82.3 Исправление прежних выводов

Все прежние упоминания, что 0x4256 читает 0x2FA2+R6, ошибочны. Правильная формулировка: 0x2FA2 + saved_R7, где saved_R7 = RAM[0x6E].

Это также снимает необходимость объяснять индекс чтения через PSW register-bank selection или наследование R6 от caller. Для адреса 0x2FA2 индекс явно сохранён в RAM[0x6E].

### 82.4 Значение для Part-модели

Caller 0x56BB/0x56C5 загружает R7 из RAM[0x64], caller 0x43D0 использует сохранённый RAM[0x6E], а другие пути могут передавать иной R7. На данном этапе можно утверждать только, что 0x2FA2 индексируется входным R7. Называть этот индекс универсальным Part index можно лишь после сопоставления всех caller-контекстов и ограничений R7.

## 83. Фактическое назначение выборки 0x2FA2+R7 в цепочке 0x4256

### 83.1 Значение не просто читается — оно передаётся в AC88

После чтения XDATA[0x2FA2 + RAM[0x6E]] по адресу 0x43D6 байт сохраняется в RAM[0x71]. Затем код восстанавливает:
- R7 = RAM[0x6E] (исходный индекс);
- R5 = RAM[0x6F] (исходный второй аргумент);
- R3 = RAM[0x71] (прочитанный байт);
и вызывает 0xAC88.

Следовательно, XDATA[0x2FA2 + index] — таблица параметров, используемая при обновлении внешних страниц 0x35/0x36. Она не является доказанным параметром осциллятора или огибающей.

### 83.2 Влияние R3 внутри AC88

В начале AC88 формируется адресный индекс из R7 и R5: R7 умножается на 0x10, R5 делится на 8, частное прибавляется к младшему адресу. Затем R3 копируется в B, умножается на 0x11, и результат используется для вычисления перехода через таблицу/ветвление, расположенное с 0xACA1. Ветви изменяют биты на внешних страницах P2=0x35 и P2=0x36.

Значит, байт из 0x2FA2+index влияет на выбор ветви/маски в обработчике внешней карты состояния. Это подтверждает его роль в конфигурации внешнего механизма, но не раскрывает физическое устройство или музыкальную семантику значения.

### 83.3 Текущий вывод по диапазону

Для каждого входного R7 в 0x4256 используется отдельный байт XDATA[0x2FA2+R7]. Прямой источник записи в этот диапазон пока не найден. Теперь установлена цепочка потребления:
XDATA[0x2FA2+R7] -> RAM[0x71] -> R3 -> 0xAC88 -> изменение битов на внешних страницах 0x35/0x36.

Это делает диапазон 0x2FA2–0x2FB1 частью индексируемой конфигурации внешнего page-map пути, но не доказывает, что все 16 байтов диапазона используются или что R7 всегда равен номеру одной из четырёх Part.

## 84. Part-index mapping in the incoming MIDI dispatcher

### 84.1 Four explicit R7 values

At 0x5980–0x59B0 the dispatcher contains four explicit setup paths:
- R7=0x0C;
- R7=0x0D;
- R7=0x0E;
- R7=0x0F.

Each path loads the current event fields into R5/R3 and calls 0x5671. In 0x5671, R7 is saved to RAM[0x64]. The Note On/Off handling path later reloads R7 from RAM[0x64] and calls 0x4256 at 0x56BB/0x56C5.

### 84.2 Exact indexed addresses on this MIDI path

For these four dispatcher paths, 0x4256 reads:
- index 0x0C -> XDATA[0x2FAE];
- index 0x0D -> XDATA[0x2FAF];
- index 0x0E -> XDATA[0x2FB0];
- index 0x0F -> XDATA[0x2FB1].

This is strong evidence that the final four bytes of the previously unknown range 0x2FA2–0x2FB1 are consulted by the four explicit MIDI Part dispatch paths. Their values are then passed to 0xAC88 to select/update the external page-map branch.

### 84.3 Scope limitation

This mapping is established for the four explicit 0x5980–0x59B0 incoming MIDI paths only. It does not prove that every 0x4256 caller uses R7 as a Part number: the output-queue caller at 0x5AC0 obtains R7 from XDATA[0x30E6], while periodic ADxx callers inherit their own outer context. Therefore the 0x2FA2 table is indexed by the 0x4256 argument, whose semantic domain depends on caller.


## 75. Exact byte-level projection of endpoint scan and slot update (0x0D0E / 0x0D80)

The reachable IC4 disassembly gives this exact sequence; endpoint field names and the physical receiver remain unassigned.

1. At 0x0D11/0x0D16, RAM[0x29] and RAM[0x2A] are independently transformed by MOVC reads from code address 0x1208. These reads occur before the RAM[0x50]==0xFF early return.
2. RAM[0x50] is copied to RAM[0x2D] and P2. The byte at page offset 0xFC is SWAP/AND transformed (its high nibble) and compared for equality with RAM[0x28].
3. On a mode mismatch, IC4 stops when the current page equals RAM[0x51]. Otherwise it reads the next page number from offset (currentPage + 0x7E) modulo 256 in the current page and repeats.
4. On a mode match, internal bit E4 is copied to internal bit 0D. The slot-ID scan begins at page offset 0x70. Byte 0xFF ends this page's list; 0x0F is skipped. For any other identifier, the record base is 0x80 OR ((identifier AND 0x0F) shifted left by 3).
5. A record is accepted only when its byte +0 passes all three ordered tests: (byte0 AND 0x38) is not 0x38; (byte0 AND 0x38) equals 0x10; and (byte0 AND 0x7A) equals 0x12.
6. 0x0D80 reads record byte +5. Zero forces the new byte to zero. Otherwise it performs two byte-width RL A / MUL AB stages using mapped RAM[0x29] and RAM[0x2A]. If the final high byte is zero while both mapped selectors are nonzero, the result is raised to one. The result is written to record byte +1.
7. 0x0D80 then sets bit 0x09, calls 0x0A57, clears bit 0x09 and returns to the slot-ID scan. 0x0A57 remains a separate downstream operation; no 0x0DB7 payload is assigned DSP-register semantics here.

Source/MASSFirmwareEndpointSlotProjection.h models this page chain, slot-ID walk, signature predicates, 8-bit base calculation, two-MUL arithmetic and +1 write using the writable P2-selected XDATA image. Tests cover a linked two-page example, all 256 possible status bytes, the 0x0F skip / 0xFF terminator, base offsets and the arithmetic floor. The projection stops on a page-chain cycle or a slot-ID list with no 0xFF terminator; this is a guard against malformed state, not a claim that firmware has the same guard.


## 76. Byte-accurate slot service after 0x0D80 (0x0A57, 0x0AAF, 0x0AF3)

The first part of 0x0A57 is now projected as a separate operation from the 0x0D0E scanner:

- F0 receives slot byte +1; if slot byte +4 is nonzero, the code reads XDATA page 0x20 at offset 0x40+RAM[0x30] and compares it with slot byte +7.
- On mismatch, 0x1848 is called with A=the XDATA byte, B=slot +4, R2=slot +1. The arithmetic result replaces F0, the helper's final B byte is retained, and internal bit 09 is set.
- If slot +3 is nonzero, 0x0AAF derives R0 from (slot+2 AND 0x0C), multiplies the slot +3 byte by the retained B value, subtracts the product high byte from F0, reads slot +6, compares it with XDATA page:R0, optionally writes that byte to slot +6, then calls 0x1848 again.
- Slot +2 bit 6 selects the 0x0AF3 path. That path selects one of four page offsets (0x35, 0x3D, 0x45, 0x4D), reads the adjacent three-byte state, performs the observed XCHD and two MUL AB transformations, and converges on 0x0B3F.
- If bit 09 is set without the extended path, 0x0A9D prepares R2/R3/R4 from F0 and converges on 0x0B3F.
- At 0x0B3F, slot status byte +0 bit 2 distinguishes the direct 0x0B5C page-0x80 read/modify/write route from the 0x0DB7 four-byte packet route. The projection returns these as different statuses and never labels the packet fields as SAM9407 registers.

The MASS1848Result now preserves the B register left by the second MUL AB/XCH sequence. This matters because 0x0AAF reuses B immediately after the preceding 0x0D80 or 0x1848 call. The current projection covers the 0x0A57 gate, 0x0AAF byte arithmetic, 0x0AF3 slot-value transform and the 0x0B3F packet-vs-direct branch. The detailed 0x0B5C direct page-0x80 read/modify/write transaction and the later 0x0BD1 release path remain separate follow-up work.

The direct 0x0B5C route is also projected as ordered writes to XDATA page 0x80. Its phase preamble conditionally writes 0xC0/0x40 to offset 3 and sets/clears internal bit 0C. The sequence then writes RAM[0x2B]-1 and later RAM[0x2B] to offset 0, derives offsets 1 and 2 through the observed R6/R7 arithmetic and RLC operations, and finishes with the R4-derived byte at offset 3. This is kept as a separate direct page-80 transaction; it is not represented as the sequential 0x0DB7 packet.


## 31. Shared post-service and release cleanup at 0x0BD1

The latest instruction trace closes the continuation that follows the 0x0B3F packet/direct paths:

- 0x0BD1 returns immediately when internal bit 0x09 is clear.
- Otherwise, 0x0BD4 loads RAM[0x4A]. If bit 7 is set, control goes to 0x0C11, loads R1 from RAM[0x2E] (the slot-base pointer), reads XDATA at that offset on the current P2 page, and sets internal bit 0x07 only when the returned byte's bit 1 is set.
- If RAM[0x4A].7 is clear, 0x0BD9 writes 0x0F to XDATA at the current P2 page and offset 0x44.
- When internal bit 0x0A is clear, the routine then returns.
- When bit 0x0A is set, 0x0BE2 computes RAM[0x42] = (RAM[0x2B] & 0x0F) / 5 and calls 0x03B1. It then selects XDATA page 0x80, clears internal bit 0x0C, conditionally sets it when bit E4 is set, and writes four bytes to page 0x80 offsets 0..3: RAM[0x2B]-1, 0, 0, and 0x80 when E4 is set (otherwise 0).

There is a second entry: 0x0B11 jumps directly to 0x0BD4 when the extended-slot path has not set internal bit 0x09. The projection now preserves this forced entry rather than incorrectly treating it as an ordinary 0x0BD1 return.

Implementation note: `MASSFirmwareEndpointSlotServiceProjection::executePostService()` models the marker, bit-07 test, quotient, and page-0x80 cleanup writes. The call to helper 0x03B1 is connected to a bounded projection of its table scan, selected-slot clear and linked-list updates (Section 32). These are firmware slot-state operations; no voice-envelope or audio-chip meaning is inferred from the bit names.


## 32. Helper 0x03B1: allocation-table scan and list maintenance

The helper called from the 0x0BD1 release cleanup is now projected from its MCS-51 instruction body:

- RAM[0x42] selects a category mask: 0x20 for zero, 0x80 for value 2, otherwise 0x40.
- RAM[0x46] is divided by 3 to obtain the scan count. The helper scans absolute XDATA from 0x29D8 for a byte whose category bit is set and whose low five bits equal RAM[0x2D].
- On a match, the category bit is cleared in that table byte. The helper sets P2 from RAM[0x2D], clears a marker at SWAP/RR(RAM[0x42]) + 0x35, writes 0x0F at P2 offset 0x70 + RAM[0x42], and clears the selected slot byte at page 0x29 offset 0xC0 + (scanIndex*3 + RAM[0x42]).
- RAM[0x4B] is decremented. The helper compares RAM[0x4C] with sentinel 0x07. If both RAM[0x4C] and RAM[0x4D] are 0x07, both become 0xFF; if only RAM[0x4C] is 0x07, RAM[0x4C] becomes link[slotIndex]. Otherwise it walks link bytes from E0+RAM[0x4C] until a link value of 0x07 is found. When RAM[0x4D] is 0x07, RAM[0x4D] becomes the last link index; otherwise the tail link is replaced with link[slotIndex].

The implementation exposes scan and list-walk counts and the updated RAM[0x4B..0x4D] values for regression tests. The linked-list walk is bounded to 256 entries in the host model to avoid an unbounded loop on corrupt XDATA; reaching that cap is reported as an unterminated walk. This is a firmware state/slot-allocation model, not evidence that the bytes are audio sample addresses.


## 33. Executable 0x1EDD output fork at 0x2092

The final 0x1EDD output stage is now represented as a separate projection, with the fork controlled by ACC.2 from the XDATA byte at P2:RAM[0x2E]:

- The shared prefix computes R4 = RR(SWAP(F0)) and R3 = R4 & 0xF8.
- If ACC.2 is clear, the 0x210F branch sets R2=0, R5=RAM[0x2B], masks R4 to three bits, conditionally sets ACC.7 from bit 0x0D, and calls 0x0DB7 with A0=0x80. The helper writes [R5,R2,R3,R4 & 0xBF], updates internal bit 0x0C from outgoing bit 7, and the firmware restores P2 from RAM[0x2D].
- If ACC.2 is set, the handler transforms the saved direct byte into R2, masks R4, and uses RAM[0x3E] to choose between a nonzero R5/R6/R7 calculation and a zero R5/R6/R7 set. RLC R3 feeds its old bit 7 into RLC R4.
- That arm clears bit 0x0C, then bit 0x0D may set it and ACC.7 in R4/R7. If bit 0x0A is set, a first direct transaction is sourced from P2 offsets RAM[0x2E]-0x0F through RAM[0x2E]-0x0D; otherwise this transaction is omitted.
- The arm always emits [RAM[0x2B],R5,R6,R7] and [RAM[0x2B]-1,R2,R3,R4] as direct writes to 0x8000..0x8003.

Regression tests exercise both arms, the optional first transaction, byte wrapping at the record-offset arithmetic boundary through the shared XDATA page model, phase-bit changes, and exact packet contents. This documents and emulates firmware-visible byte transactions only: the receiver IC and meanings of the packet fields remain unverified.


## 34. The 0x0E21 control/index preamble

The helper at 0x0E21 is a fixed two-write sequence, separate from the phase-transition behavior of 0x0DCE:

1. It tests the current internal bit 0x0C without changing it.
2. It writes 0xC0 to page-0x80 offset 3 when bit 0x0C is set, otherwise 0x40.
3. It writes the caller's R2 value to page-0x80 offset 0.
4. It returns.

The helper does not read status, toggle the phase latch, or send the remaining two packet bytes. Callers select A0=0x80 before invoking it and are responsible for restoring their prior page. The model records exactly two writes and leaves the phase state unchanged. The call sites at 0x0E59 and 0x0E87 use it as a setup step before subsequent 0x0DB7 packet writes; their higher-level semantic meaning remains under investigation.


## 35. Helper 0x0DF7: phase readback followed by a second packet

The 0x0DF7 routine is called 32 times by 0x0E3A with R6 taking values 0x00 through 0x1F. For each call:

1. Select P2=0x80.
2. Build R5 = SWAP(R6) OR 0x0F.
3. Set initial R4 to 0x80 when internal bit E4 is set, otherwise zero, then call 0x0DCE. That helper performs its phase-transition control write and conditional pre-read at offset 2, writes R5 at offset 0, and reads offsets 1, 2, and 3 into R2/R3/R4.
4. Mask returned R4 to its low three bits; set bit 6 in R3.
5. If E4 is set, add 0x80 to R4.
6. Call 0x0DB7 with the resulting R5/R2/R3/R4 bytes, then restore P2 from RAM[0x2D].

The model composes the previously separated 0x0DCE and 0x0DB7 helpers and requires the caller to provide actual external readback bytes. It does not simulate or assume the receiving device's response.


## 36. Boot initializer 0x0E3A

The 0x0E3A routine is now projected as an ordered initialization plan, with all receiver readback bytes explicitly supplied by the caller:

- It clears internal bit 0x0C, extracts bit 0 of entry R7, applies SWAP/RR, reads XDATA P2:0x20 offset 0x64, applies RR, subtracts one, masks the low nibble, swaps the nibbles and adds the saved R7 contribution.
- It calls 0x0E21 with R2=R7+2. Since bit 0x0C was cleared at entry, the initial control write is 0x40 at offset 3, followed by the index at offset 0.
- It sends 256 packets with R5 = 0, 0xFF, 0xFE, ... 0x01 and R2/R3/R4 all zero.
- It sets internal bit 0x0C and sends the same 256-index sequence with R4=0x80.
- It calls 0x0DF7 for R6=0x00..0x1F (32 probes), carrying the phase state from one output packet to the next.
- It reads offset 0 once and discards that value, computes R2=R7+3, calls 0x0E21 again, and restores P2 from RAM[0x2D].

The result contains all 512 zeroing packets, all 32 readback-dependent probe results, and the initial/final two-write control/index sequences. The 32 readback triplets are inputs; the model never fabricates receiver responses or assigns the initialization values to specific audio registers.


The 0x0C11 projection also carries the incoming internal bit 0x07. The firmware only sets this bit when the byte read at P2:RAM[0x2E] has bit 1 set; a zero read does not clear a previously set bit.
