# IC4 indexed pitch guard and 0x2092 packet branch

Date: 2026-11-30

Status: instruction-level firmware trace plus real-ROM 8032 regression assertions. This note describes IC4-side data flow only; it does not assign physical DSP register semantics.

## 1. Proven source of XDATA 0x2018/0x2019

The two bytes are part of a per-slot indexed 16-bit value written by the IC4 routine at 0x02D1 through its common write tail at 0x0392.

### Producer

1. The indexed helper 0x02D1 begins with DPTR = 0x2054 and adds RAM[0x28] to the low address. It reads the per-slot guard byte from XDATA[0x2054 + RAM[0x28]].
2. A zero guard takes the 0x02CA bypass, sets R4=R5=0, and jumps to 0x0392. A nonzero guard supplies a scale from its low nibble and drives signed two-byte input arithmetic from RAM[0x29:0x2A].
3. The nonzero route selects one of two 12-record, four-byte IC4 code tables: base 0x00C8 for the nonnegative path or 0x0098 for the negative path. It combines a table base and a fixed-point interpolation term. The recovered C++ projection is named MASSIndexedPairMathProjection; it reproduces the firmware's limited three-product arithmetic rather than replacing it with a generic full-precision multiply.
4. The shared write tail at 0x0392 sets DPTR=0x2000, adds twice RAM[0x28] to the low address, writes R5, increments DPTR, then writes R4:
   - XDATA[0x2000 + 2*slot] = R5 (high byte)
   - XDATA[0x2001 + 2*slot] = R4 (low byte)

The regression observes this write pair at 0x039E and 0x03A2. It compares the actual bytes against MASSIndexedPairMathProjection for all 16 slot indices and the three observed caller contexts (return PCs 0x3F1B, 0x484C and 0x4C8E). The zero-guard bypass is also exercised.

### Slot 0x0C: exact address and read order

For RAM[0x28] = 0x0C, the write pair is XDATA 0x2018 (high) and 0x2019 (low).

The later reader at 0x1E40–0x1E51 constructs DPTR = 0x2000 + 2*RAM[0x28] + 1, reads the low byte first at 0x1E4B, decrements DPTR, then reads the high byte at 0x1E51. The live Note 72 fixture asserts:
- PC 0x1E4B, XDATA 0x2019 = 0x06;
- PC 0x1E51, XDATA 0x2018 = 0x00;
- caller return PC = 0x1720.

At 0x1E4C, the low byte is exchanged into R4 while the incoming R4 is preserved in B. At 0x1E53, the high byte in A is ORed with that low byte in R4. The branch at 0x1E54 skips the slot write only when the OR result is zero.

On the nonzero route, IC4 merges B's low three bits into the existing slot high byte and writes the three-byte slot in low/middle/high order:
- RAM[0x2E] + 1 receives incoming R2;
- RAM[0x2E] + 2 receives incoming R3;
- RAM[0x2E] + 3 receives (existing byte & 0xF8) | (incoming R4 & 0x07).

The exact Note 72 fixture has high/low guard bytes 0x00/0x06, so the guard is nonzero and the slot writer executes. The slot correction remains separate from the earlier 0x1C61 accumulator transform; the regression explicitly preserves cases where the post-correction middle byte differs from the pre-correction accumulator.

**Interpretation boundary:** this establishes the producer, consumer and byte order of XDATA 0x2018/0x2019. The helper is an indexed, table-driven curve calculation, but the physical units and downstream DSP meaning of the 16-bit result remain unclassified. Do not label it a frequency, sample address or SAM9407 register.

## 2. The 0x2092 branch is an ACC.2 test on the selected slot byte

The instruction sequence immediately before 0x2092 sets R1 = RAM[0x2E] and executes MOVX A,@R1 at PC 0x2091. The next instruction is:

`0x2092: JNB 0xE2, 0x210F`

Because A was just loaded by MOVX, bit address 0xE2 refers to ACC.2. This branch is therefore controlled by bit 2 of the selected-page staging byte XDATA[P2:RAM[0x2E]], not by an independent status SFR or a decoded hardware-ready flag.

### ACC.2 clear: short packet route at 0x210F

The alternate route:
1. clears R2;
2. copies RAM[0x2B] into R5;
3. masks R4 to its low three bits;
4. sets internal bit E7 when internal bit 0x0D is set;
5. selects P2=0x80 and calls 0x0DB7;
6. restores P2 from RAM[0x2D].

At entry to 0x0DB7, the four outgoing bytes are the firmware helper's normal order [R5, R2, R3, R4]. This route emits one four-byte transaction. R3 is the value prepared earlier at 0x2085–0x208E.

### ACC.2 set: multi-packet route at 0x2095–0x210B

The other route derives R2/R3/R4/R5/R6/R7 from the current slot and handler state. It can emit:
- an optional packet when internal bit 0x0A is set, with command byte RAM[0x2B]-2 and three bytes from the selected-page staging area;
- a packet with command byte RAM[0x2B] and payload R5/R6/R7;
- a packet with command byte RAM[0x2B]-1 and payload R2/R3/R4.

The optional packet is gated by bit 0x0A; the remaining two writes are the ordinary multi-packet route. They all use the same 0x8000 four-byte aperture but are distinct context-dependent commands. No physical DSP register meaning is assigned to their command bytes.

The regression captures the Note 72 route at PC 0x210F and verifies the prepared registers used by that short-packet branch. The same test now includes a separate controlled ACC.2-set rerun:

- It sends the same Note 72 through the emulated ACIA after its Note Off.
- Immediately before executing the original instruction at PC 0x2092, the test ORs ACC.2 into the accumulator for that one branch only. The preceding 0x2091 MOVX and all original ROM instructions still execute.
- The unmodified `JNB ACC.2,0x210F` falls through to PC 0x2095, and execution reaches the multi-packet writer region 0x20CC–0x210B.
- The captured run executes 4,438,897 instructions and assembles 550 four-byte transactions total. Two transactions have their final register write in the 0x20CC–0x210B multi-packet writer region; the byte-context cycle stamps are monotonic within each packet.
- Relative to the normal 549-packet Note 72 pass, this is the expected one-packet increase from replacing one short packet with two ordinary multi-packet writes. No optional bit-0x0A prelude is emitted in this particular captured branch.

This is a synthetic branch-condition intervention, not evidence that a physical TechnoX naturally presents ACC.2=1 for Note 72. It proves that the original firmware's alternate branch executes and assembles the expected two ordinary packet transactions when its condition is set. The optional bit-0x0A packet remains a separate conditional case and is not inferred from this run. The packet bytes remain raw; no physical DSP register semantics are assigned.

## 3. Current integration boundary

- The original 8032 machine executes IC4 and forwards its actual MOVX traffic through MASSFirmwarePeripheralBridge.
- The backend records host writes, FF10 writes, external-memory writes and bus-control changes. It still declines unknown peripheral reads so the machine's established fallback remains authoritative.
- MASSOriginalVoiceProgramRuntime and MASSFirmwareResourceCommandPlanner are snapshot-driven projections of the IC51 stream and 0x0DB7 packet builders. They are not a second live DSP command executor and must not be connected as one until the exact IC4 boundary state and transaction ownership are supplied.
- The SAM9407 remains a candidate only. Its datasheet host interface is 16-bit with A0-A2, CS/RD/WR and ready/byte-lane signaling. The four-byte IC4 aperture is not yet mapped to those pins through verified board glue logic.

## 4. Next engineering actions

1. Add a separate controlled test for the optional bit-0x0A prelude packet without conflating it with the two ordinary ACC.2-set packets.
2. Correlate the producer callers of 0x02D1 with the real event/Part types so the indexed curve table can be assigned a semantic name only where supported.
3. Keep the 0x2018/0x2019 result and the 0x1E4B slot guard as separate stages in the code API.
4. Continue hardware identification and pin-level host-bus mapping before implementing a SAM9407 host or DSP emulator.

## 5. Reproducibility

The findings are covered by `tests/test_technox_8032_machine.cpp` and the C++17 unit-test job in the Intel macOS workflow. The current branch's latest confirmed Intel workflow at the time of this note is run 46363428905 (commit 8ecd7d8); its `build` and `unit-tests` jobs completed successfully. The new source-comment update is a separate follow-up commit and must pass its own CI run.
