#!/usr/bin/env python3
"""Tests for factory Performance -> IC51 descriptor cross-reference."""
from __future__ import annotations
import json, sys, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from export_technox_performance_ic51_crossref import export_cross_reference


class PerformanceIC51CrossReferenceTests(unittest.TestCase):
    def test_50_performances_200_parts_resolve_to_76_programs(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / "crossref.json"
            doc = export_cross_reference(
                ROOT / "technox_IC51_nm27c010_v105.bin",
                ROOT / "technox_3140_factory_performances.syx.gz",
                ROOT / "data" / "technox_ins.json", output)
            saved = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(saved["summary"]["performance_count"], 50)
        self.assertEqual(saved["summary"]["part_block_count"], 200)
        self.assertEqual(saved["summary"]["unique_bank_program_pairs"], 76)
        self.assertEqual(saved["summary"]["program_bank_use_counts"], {"A": 20, "B": 28, "C": 25, "D": 3})
        self.assertEqual(sum(x["use_count"] for x in doc["unique_program_resources"]), 200)

    def test_arp_pad_known_routes_match_ic51(self):
        with tempfile.TemporaryDirectory() as folder:
            doc = export_cross_reference(
                ROOT / "technox_IC51_nm27c010_v105.bin",
                ROOT / "technox_3140_factory_performances.syx.gz",
                ROOT / "data" / "technox_ins.json", Path(folder) / "crossref.json")
        first = doc["performances"][0]
        self.assertEqual(first["name"], "ArpPad")
        self.assertEqual([(x["program_bank"], x["program_number"]) for x in first["parts"]],
                         [("C", 10), ("B", 93), ("A", 0), ("A", 0)])
        self.assertEqual([(x["descriptor_address"], x["command_stream_pointer"]) for x in first["parts"]],
                         [(0x464D, 0x0153), (0x931D, 0x0051), (0x24D4, 0x0030), (0x24D4, 0x0030)])


if __name__ == "__main__":
    unittest.main()
