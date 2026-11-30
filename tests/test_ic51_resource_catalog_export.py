#!/usr/bin/env python3
"""Regression tests for the firmware-derived IC51 descriptor/resource catalog."""
from __future__ import annotations
import hashlib, json, sys, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from export_ic51_resource_catalog import EXPECTED_SHA1, IC51FormatError, export_catalog


class IC51ResourceCatalogExportTests(unittest.TestCase):
    def setUp(self):
        self.ic51 = ROOT / "technox_IC51_nm27c010_v105.bin"
        self.names = ROOT / "data" / "technox_ins.json"

    def test_exports_all_512_descriptors_and_both_stream_variants(self):
        original = hashlib.sha256(self.ic51.read_bytes()).hexdigest()
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / "catalog.json"
            doc = export_catalog(self.ic51, output, self.names)
            loaded = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(doc["format"], "technox-ic51-resource-catalog-v1")
        self.assertEqual(loaded["provenance"]["rom_identity"]["sha1"], EXPECTED_SHA1)
        self.assertEqual(loaded["summary"]["descriptor_count"], 512)
        self.assertEqual(len(loaded["pointer_banks"]), 2)
        pairs = []
        for physical, bank in enumerate(loaded["pointer_banks"]):
            self.assertEqual(bank["pointer_bank"], physical)
            self.assertEqual(bank["pointer_count"], 256)
            self.assertEqual(bank["distinct_descriptor_count"], 256)
            self.assertEqual(len(bank["programs"]), 256)
            for index, row in enumerate(bank["programs"]):
                named_bank = physical * 2 + (1 if index >= 128 else 0)
                self.assertEqual(row["pointer_index"], index)
                self.assertEqual(row["program_bank_number"], named_bank)
                self.assertEqual(row["program_number"], index & 0x7f)
                self.assertTrue(row["program_name"])
                self.assertIn("flag_0a_clear", row["command_streams"])
                self.assertIn("flag_0a_set", row["command_streams"])
                for stream in row["command_streams"].values():
                    self.assertFalse(stream["truncated"])
                    self.assertIn(stream["status"], {"ff_terminator", "control_command", "slot_limit_16"})
                pairs.append((row["program_bank"], row["program_number"]))
        self.assertEqual(len(set(pairs)), 512)
        self.assertEqual({x[0] for x in pairs}, {"A", "B", "C", "D"})
        self.assertEqual(hashlib.sha256(self.ic51.read_bytes()).hexdigest(), original)

    def test_pointer_and_stream_pointer_endianness_and_known_vectors(self):
        with tempfile.TemporaryDirectory() as folder:
            doc = export_catalog(self.ic51, Path(folder) / "catalog.json", self.names)
        self.assertEqual(doc["mapping"]["pointer_table_entry_endianness"], "big_endian_16_bit")
        self.assertEqual(doc["mapping"]["descriptor_stream_pointer_endianness"], "little_endian_16_bit")
        self.assertEqual(doc["pointer_banks"][0]["programs"][0]["descriptor_address"], 0x24d4)
        self.assertEqual(doc["pointer_banks"][1]["programs"][0]["descriptor_address"], 0x0f5b)

    def test_only_bank0_pointer_words_48_and_49_form_the_startup_header(self):
        with tempfile.TemporaryDirectory() as folder:
            doc = export_catalog(self.ic51, Path(folder) / "catalog.json", self.names)
        header = doc["summary"]["startup_bulk_transfer_header"]
        self.assertEqual(header["pointer_bank"], 0)
        self.assertEqual((header["source_address"], header["byte_count"]),
                         (0x3c64, 0x354f))
        self.assertEqual(header["exclusive_end"], 0x71b3)
        self.assertTrue(header["same_words_are_also_descriptor_pointers"])
        self.assertEqual(header["descriptor_addresses_inside_source_range"], 98)
        self.assertEqual(header["stream_pointers_inside_source_range"], 39)

        # In physical bank 1 the same pointer-table indexes are ordinary descriptors C/72 and C/73.
        bank1 = doc["summary"]["bank1_pointer_entries_48_49"]
        self.assertEqual([(x["pointer_index"], x["descriptor_address"]) for x in bank1],
                         [(0x48, 0x295c), (0x49, 0x2574)])
        self.assertEqual([(x["program_bank"], x["program_number"]) for x in bank1],
                         [("C", 72), ("C", 73)])

    def test_rejects_wrong_image_size(self):
        with tempfile.TemporaryDirectory() as folder:
            wrong = Path(folder) / "short.bin"
            wrong.write_bytes(b"\x00" * 128)
            with self.assertRaisesRegex(IC51FormatError, "must be 0x20000 bytes"):
                export_catalog(wrong, Path(folder) / "out.json", self.names,
                               require_reference_identity=False)


if __name__ == "__main__":
    unittest.main()
