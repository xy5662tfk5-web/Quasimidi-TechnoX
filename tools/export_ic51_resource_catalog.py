#!/usr/bin/env python3
"""Export IC51 firmware descriptors/command streams. This is not a PCM decoder."""
from __future__ import annotations
import argparse, hashlib, json, zlib
from collections import Counter
from pathlib import Path

BANK = 0x10000
IMAGE = 0x20000
EXPECTED_CRC = "d669570e"
EXPECTED_SHA1 = "0645a1b022ed25a836152933e6df32da4448f49a"
BANK_NAMES = ("A", "B", "C", "D")


class IC51FormatError(ValueError):
    pass


def identity(data):
    return {"size_bytes": len(data), "crc32": "%08x" % (zlib.crc32(data) & 0xffffffff),
            "sha1": hashlib.sha1(data).hexdigest(), "sha256": hashlib.sha256(data).hexdigest()}


def read_names(path):
    if path is None:
        return {}
    obj = json.loads(path.read_text(encoding="utf-8"))
    banks = obj.get("program_banks") if isinstance(obj, dict) else None
    if not isinstance(banks, dict):
        raise IC51FormatError("missing program_banks in Technox.ins JSON")
    result = {}
    for b, key in enumerate(BANK_NAMES):
        entries = banks.get(key)
        if not isinstance(entries, list) or len(entries) != 128:
            raise IC51FormatError("bank {} must contain 128 names".format(key))
        for row in entries:
            if not isinstance(row, dict):
                raise IC51FormatError("malformed name entry in bank {}".format(key))
            p, name = row.get("program"), row.get("name")
            if isinstance(p, bool) or not isinstance(p, int) or not 0 <= p < 128:
                raise IC51FormatError("invalid program index in bank {}".format(key))
            if not isinstance(name, str) or not name.strip() or (b, p) in result:
                raise IC51FormatError("invalid or duplicate program name in bank {}".format(key))
            result[(b, p)] = name.strip()
    if len(result) != 512:
        raise IC51FormatError("expected 512 external program names")
    return result


def parse_descriptor(bank, address):
    if address < 0 or address + 8 > BANK:
        raise IC51FormatError("descriptor header outside bank: 0x{:04X}".format(address))
    fixed = bank[address:address + 8]
    pos = address + 8
    groups, a_end = [], None
    for _ in range(6):
        if pos >= BANK:
            raise IC51FormatError("Table A outside bank at 0x{:04X}".format(address))
        group_id = bank[pos]
        pos += 1
        if group_id >= 5:
            a_end = group_id
            break
        entries = []
        for _ in range(256):
            if pos + 3 > BANK:
                raise IC51FormatError("Table A entry outside bank at 0x{:04X}".format(address))
            selector, d0, d1 = bank[pos:pos + 3]
            pos += 3
            entries.append({"selector": selector, "data0": d0, "data1": d1})
            if selector == 0x7f:
                break
        else:
            raise IC51FormatError("Table A group lacks 0x7F terminator")
        groups.append({"group_id": group_id, "entries": entries})
    if a_end is None:
        raise IC51FormatError("Table A lacks group terminator")
    table_b, b_end = [], None
    for _ in range(256):
        if pos >= BANK:
            raise IC51FormatError("Table B outside bank")
        key = bank[pos]
        pos += 1
        if key >= 6:
            b_end = key
            break
        if pos + 2 > BANK:
            raise IC51FormatError("Table B payload outside bank")
        table_b.append({"key": key, "data0": bank[pos], "data1": bank[pos + 1]})
        pos += 2
    if b_end is None or pos + 2 > BANK:
        raise IC51FormatError("Table B terminator/stream pointer missing")
    stream = bank[pos] | (bank[pos + 1] << 8)
    pos += 2
    return {"descriptor_address": address, "fixed_header_hex": fixed.hex(),
            "fixed_header_bytes": list(fixed), "table_a": groups,
            "table_a_terminator": a_end, "table_b": table_b,
            "table_b_terminator": b_end, "command_stream_pointer": stream,
            "descriptor_end_offset": pos}


def decode_stream(bank, pointer, flag_set):
    if not 0 <= pointer < BANK:
        raise IC51FormatError("stream pointer outside bank: 0x{:04X}".format(pointer))
    pos, slots, status = pointer, 0, "unknown"
    commands, truncated = [], False
    while slots < 16:
        if pos >= BANK:
            status, truncated = "truncated", True
            break
        op = bank[pos]
        if op == 0xff:
            status = "ff_terminator"
            break
        group = op & 0x38
        extended = False
        if group == 0x00:
            length, kind = 4, "conditional_record"
            if not flag_set and pos + 3 < BANK and bank[pos + 3] & 8:
                length, extended = 7, True
        elif group == 0x08:
            length, kind = 7, "pitch_parameter"
        elif group == 0x10:
            if pos + 1 >= BANK:
                status, truncated = "truncated", True
                break
            length = 7
            kind = "empty_multi_parameter" if bank[pos + 1] == 0 else "multi_parameter"
        elif group == 0x18:
            length, kind = 4, "four_byte_command"
        elif group == 0x20:
            length, kind = 4, "three_payload_command"
        elif group == 0x38:
            length, kind = 1, "marker"
        else:
            length, kind = 1, "single_byte_advance"
        if pos + length > BANK:
            status, truncated = "truncated", True
            break
        raw = bank[pos:pos + length]
        commands.append({"bank_offset": pos, "opcode": op, "opcode_group": group,
                         "kind": kind, "length": length,
                         "branches_to_extended_command": extended, "bytes_hex": raw.hex()})
        pos += length
        slots += 1
        if group == 0x20:
            status = "control_command"
            break
    if status == "unknown":
        status = "slot_limit_16" if slots == 16 else "unknown"
    return {"firmware_flag_0a_set": flag_set, "status": status,
            "terminated_by_ff": status == "ff_terminator",
            "ended_by_control_command": status == "control_command",
            "truncated": truncated, "slots_consumed": slots,
            "bytes_consumed": pos - pointer, "end_offset": pos, "commands": commands}


def export_catalog(ic51_path, output_path, names_path=None, require_reference_identity=True):
    image = ic51_path.read_bytes()
    ident = identity(image)
    if len(image) != IMAGE:
        raise IC51FormatError("IC51 image must be 0x20000 bytes, found 0x{:X}".format(len(image)))
    if require_reference_identity and (ident["crc32"] != EXPECTED_CRC or ident["sha1"] != EXPECTED_SHA1):
        raise IC51FormatError("IC51 reference identity mismatch")
    names = read_names(names_path)
    pointer_banks = []
    group_counts, group_ids, table_b_counts = Counter(), Counter(), Counter()
    stream_clear, stream_set = Counter(), Counter()
    startup_bulk_transfer_header = None
    bank1_pointer_entries_48_49 = []
    for physical in range(2):
        bank = image[physical * BANK:(physical + 1) * BANK]
        records, pointers, streams = [], [], set()
        for index in range(256):
            off = index * 2
            desc_addr = (bank[off] << 8) | bank[off + 1]  # BE pointer
            pointers.append(desc_addr)
            if desc_addr in pointers[:-1]:
                raise IC51FormatError("duplicate descriptor pointer in bank {} index {:02X}".format(physical, index))
            desc = parse_descriptor(bank, desc_addr)
            stream_ptr = desc["command_stream_pointer"]
            streams.add(stream_ptr)
            variants = {"flag_0a_clear": decode_stream(bank, stream_ptr, False),
                        "flag_0a_set": decode_stream(bank, stream_ptr, True)}
            if any(v["truncated"] for v in variants.values()):
                raise IC51FormatError("truncated stream in bank {} index {:02X}".format(physical, index))
            named_bank = physical * 2 + (1 if index >= 128 else 0)
            program = index & 0x7f
            records.append({"program_bank": BANK_NAMES[named_bank],
                            "program_bank_number": named_bank, "program_number": program,
                            "program_name": names.get((named_bank, program)),
                            "pointer_bank": physical, "pointer_index": index,
                            "pointer_table_byte_offset": off, **desc,
                            "command_streams": variants})
            group_counts[len(desc["table_a"])] += 1
            table_b_counts[len(desc["table_b"])] += 1
            for group in desc["table_a"]:
                group_ids[group["group_id"]] += 1
            stream_clear[variants["flag_0a_clear"]["status"]] += 1
            stream_set[variants["flag_0a_set"]["status"]] += 1
        if physical == 0:
            source, count = pointers[0x48], pointers[0x49]
            end = source + count
            startup_bulk_transfer_header = {
                "pointer_bank": 0,
                "pointer_index_first": 0x48,
                "pointer_index_second": 0x49,
                "source_address": source,
                "byte_count": count,
                "exclusive_end": end,
                "same_words_are_also_descriptor_pointers": True,
                "descriptor_addresses_inside_source_range": sum(source <= x < end for x in pointers),
                "stream_pointers_inside_source_range": sum(
                    source <= x["command_stream_pointer"] < end for x in records),
            }
        else:
            bank1_pointer_entries_48_49 = [
                {"pointer_bank": 1, "pointer_index": index,
                 "program_bank": "C", "program_number": index & 0x7f,
                 "descriptor_address": pointers[index]}
                for index in (0x48, 0x49)
            ]
        pointer_banks.append({"pointer_bank": physical, "physical_image_offset": physical * BANK,
                              "pointer_count": 256, "distinct_descriptor_count": len(set(pointers)),
                              "descriptor_pointer_min": min(pointers), "descriptor_pointer_max": max(pointers),
                              "distinct_command_stream_pointer_count": len(streams), "programs": records})

    def counter_rows(c):
        return [{"key": key, "count": value} for key, value in sorted(c.items(), key=lambda x: str(x[0]))]

    result = {
        "format": "technox-ic51-resource-catalog-v1",
        "provenance": {"source_image": ic51_path.name, "rom_identity": ident,
                       "descriptor_format_source": "IC4 v1.05 firmware model; mirrored from Source/MASSResourceROM.h",
                       "program_name_source": str(names_path) if names_path else None,
                       "program_names_are_external_metadata": True,
                       "warning": "Firmware descriptor/command catalog only; no PCM, codec, sample rate, loop points or waveform addresses are decoded or inferred."},
        "mapping": {
            "pointer_table_entry_endianness": "big_endian_16_bit",
            "descriptor_stream_pointer_endianness": "little_endian_16_bit",
            "pointer_table_entries_per_physical_bank": 256,
            "program_banks": {"A": {"pointer_bank": 0, "pointer_indices": "0x00..0x7F"},
                              "B": {"pointer_bank": 0, "pointer_indices": "0x80..0xFF"},
                              "C": {"pointer_bank": 1, "pointer_indices": "0x00..0x7F"},
                              "D": {"pointer_bank": 1, "pointer_indices": "0x80..0xFF"}},
            "descriptor_layout": {"fixed_header_bytes": 8,
                                  "table_a_group_ids": "0..4; group id >=5 terminates Table A",
                                  "table_a_entry": "selector, data0, data1; selector 0x7F terminates a group",
                                  "table_b_entry": "key, data0, data1; key >=6 terminates Table B",
                                  "command_stream_pointer": "two-byte little-endian offset after Table B"},
            "command_stream_decoder": {"maximum_slots": 16,
                                       "group_0": "four bytes; flag 0x0A clear plus byte +3 bit 3 selects seven-byte branch",
                                       "group_8": "seven-byte pitch-parameter record",
                                       "group_10": "seven-byte multi-parameter record; byte +1 zero selects empty/filler case",
                                       "group_18": "four-byte command", "group_20": "four-byte control-exit command",
                                       "group_38": "one-byte marker/filler", "groups_28_30": "one-byte advance",
                                       "terminators": "0xFF, group-0x20 control exit, or 16-slot limit"}},
        "summary": {"descriptor_count": 512, "pointer_count_per_bank": 256,
                    "unique_stream_pointers_per_bank": [x["distinct_command_stream_pointer_count"] for x in pointer_banks],
                    "descriptor_table_group_count_distribution": counter_rows(group_counts),
                    "table_a_group_id_counts": counter_rows(group_ids),
                    "table_b_entry_count_distribution": counter_rows(table_b_counts),
                    "stream_status_flag_0a_clear": counter_rows(stream_clear),
                    "stream_status_flag_0a_set": counter_rows(stream_set),
                    "startup_bulk_transfer_header": startup_bulk_transfer_header,\n                     "bank1_pointer_entries_48_49": bank1_pointer_entries_48_49},
        "pointer_banks": pointer_banks}
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return result


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ic51", type=Path, default=root / "technox_IC51_nm27c010_v105.bin")
    parser.add_argument("--catalog", type=Path, default=root / "data" / "technox_ins.json")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--without-program-names", action="store_true")
    parser.add_argument("--allow-unverified-rom", action="store_true")
    args = parser.parse_args()
    try:
        result = export_catalog(args.ic51, args.output,
                                None if args.without_program_names else args.catalog,
                                require_reference_identity=not args.allow_unverified_rom)
    except (OSError, json.JSONDecodeError, IC51FormatError, ValueError) as exc:
        parser.exit(2, "IC51 catalog export failed: {}\n".format(exc))
    print("IC51 catalog: {} descriptors; stream starts {}".format(
        result["summary"]["descriptor_count"], result["summary"]["unique_stream_pointers_per_bank"]))
    header = result["summary"]["startup_bulk_transfer_header"]
    print("startup bank0: 0x{:04X}+0x{:04X}: {} descriptor pointers and {} stream pointers inside".format(
        header["source_address"], header["byte_count"],
        header["descriptor_addresses_inside_source_range"],
        header["stream_pointers_inside_source_range"]))
    print("bank1 entries 0x48/0x49 are descriptors: {}".format(
        [hex(row["descriptor_address"])
         for row in result["summary"]["bank1_pointer_entries_48_49"]]))
    print("Output: {} bytes. PCM decoding was not performed.".format(args.output.stat().st_size))


if __name__ == "__main__":
    main()
