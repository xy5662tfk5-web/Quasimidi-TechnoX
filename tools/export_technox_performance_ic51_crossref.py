#!/usr/bin/env python3
"""Join factory 3140 Performance Part assignments to IC51 firmware descriptors."""
from __future__ import annotations
import argparse, gzip, hashlib, json
from pathlib import Path
from export_ic51_resource_catalog import export_catalog, IC51FormatError

HEADER = bytes((0xF0, 0x3F, 0x00, 0x22, 0x44))
BANKS = ("A", "B", "C", "D")


def read_frames(path: Path):
    raw = path.read_bytes()
    if raw.startswith(b"\x1f\x8b"):
        raw = gzip.decompress(raw)
    frames, cursor = [], 0
    while cursor < len(raw):
        if raw[cursor] != 0xF0:
            raise IC51FormatError("non-SysEx byte at offset 0x{:X}".format(cursor))
        end = raw.find(b"\xF7", cursor + 1)
        if end < 0:
            raise IC51FormatError("unterminated SysEx frame at offset 0x{:X}".format(cursor))
        frame = raw[cursor:end + 1]
        if any(x & 0x80 for x in frame[1:-1]):
            raise IC51FormatError("non-7-bit SysEx payload at offset 0x{:X}".format(cursor))
        frames.append(frame)
        cursor = end + 1
    if len(frames) != 300:
        raise IC51FormatError("expected 300 SysEx frames, found {}".format(len(frames)))
    return raw, frames


def export_cross_reference(ic51_path: Path, performance_path: Path,
                           names_path: Path | None, output_path: Path) -> dict:
    sysex, frames = read_frames(performance_path)
    import tempfile
    with tempfile.TemporaryDirectory(prefix="technox-crossref-") as folder:
        catalog = export_catalog(ic51_path, Path(folder) / "ic51.json", names_path,
                                 require_reference_identity=True)
    resource_by_pair = {}
    for pointer_bank in catalog["pointer_banks"]:
        for record in pointer_bank["programs"]:
            pair = (record["program_bank_number"], record["program_number"])
            if pair in resource_by_pair:
                raise IC51FormatError("duplicate resource mapping for {}".format(pair))
            resource_by_pair[pair] = record

    performances, usages = [], {}
    lengths = (17, 74, 33, 33, 33, 33)
    selectors = (0x05, 0x00, 0x01, 0x02, 0x03, 0x04)
    for index in range(50):
        group = frames[index * 6:(index + 1) * 6]
        source_index = index + 5
        for frame, length, selector in zip(group, lengths, selectors):
            if (len(frame) != length or frame[:5] != HEADER or
                    frame[5] != source_index or frame[6] != selector):
                raise IC51FormatError("invalid Performance {} block 0x{:02X}".format(index, selector))
        name = group[0][8:16].decode("ascii", "replace").rstrip()
        parts = []
        for frame in group[2:6]:
            bank, program, part_selector = frame[8], frame[9], frame[6]
            if not 0 <= bank < 4 or not 0 <= program < 128:
                raise IC51FormatError("invalid Bank/Program in Performance {} selector {}".format(index, part_selector))
            resource = resource_by_pair.get((bank, program))
            if resource is None:
                raise IC51FormatError("no IC51 descriptor for Bank/Program {}:{}".format(bank, program))
            use = {"performance_index": index, "performance_source_index": source_index,
                   "performance_name": name, "part_block_selector": part_selector,
                   "part_frame_hex": frame.hex()}
            usages.setdefault((bank, program), []).append(use)
            parts.append({"part_block_selector": part_selector, "bank_number": bank,
                          "program_bank": BANKS[bank], "program_number": program,
                          "descriptor_address": resource["descriptor_address"],
                          "command_stream_pointer": resource["command_stream_pointer"],
                          "part_frame_hex": frame.hex()})
        performances.append({"performance_index": index, "source_index": source_index,
                              "name": name, "name_frame_hex": group[0].hex(),
                              "global_frame_hex": group[1].hex(), "parts": parts})

    if sum(len(p["parts"]) for p in performances) != 200 or len(usages) != 76:
        raise IC51FormatError("expected 50 Performances / 200 Parts / 76 unique Bank-Program pairs")
    unique = []
    for (bank, program), uses in sorted(usages.items()):
        resource = resource_by_pair[(bank, program)]
        unique.append({"bank_number": bank, "program_bank": BANKS[bank],
                       "program_number": program, "use_count": len(uses),
                       "descriptor_address": resource["descriptor_address"],
                       "command_stream_pointer": resource["command_stream_pointer"],
                       "fixed_header_hex": resource["fixed_header_hex"],
                       "table_a": resource["table_a"], "table_b": resource["table_b"],
                       "command_streams": resource["command_streams"], "usages": uses})
    counts = {key: sum(x["program_bank"] == key for x in unique) for key in BANKS}
    result = {
        "format": "technox-performance-to-ic51-resource-cross-reference-v1",
        "provenance": {"performance_sysex_file": performance_path.name,
                       "performance_sysex_sha256": hashlib.sha256(sysex).hexdigest(),
                       "ic51_rom_identity": catalog["provenance"]["rom_identity"],
                       "program_names_are_external_metadata": True,
                       "warning": "This maps factory Performance Bank/Program identities to firmware descriptors and command streams. It does not decode PCM or prove waveform addresses."},
        "summary": {"performance_count": 50, "part_block_count": 200,
                    "unique_bank_program_pairs": 76, "program_bank_use_counts": counts},
        "performances": performances, "unique_program_resources": unique,
    }
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return result


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ic51", type=Path, default=root / "technox_IC51_nm27c010_v105.bin")
    parser.add_argument("--performances", type=Path, default=root / "technox_3140_factory_performances.syx.gz")
    parser.add_argument("--catalog", type=Path, default=root / "data" / "technox_ins.json")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--without-program-names", action="store_true")
    args = parser.parse_args()
    try:
        result = export_cross_reference(args.ic51, args.performances,
                                        None if args.without_program_names else args.catalog,
                                        args.output)
    except (OSError, EOFError, gzip.BadGzipFile, json.JSONDecodeError, IC51FormatError, ValueError) as exc:
        parser.exit(2, "Performance/IC51 cross-reference failed: {}\n".format(exc))
    print("{} Performances / {} Part blocks / {} unique programs".format(
        result["summary"]["performance_count"], result["summary"]["part_block_count"],
        result["summary"]["unique_bank_program_pairs"]))
    print("Bank distribution: {}".format(result["summary"]["program_bank_use_counts"]))
    print("Output: {}".format(args.output))


if __name__ == "__main__":
    main()
