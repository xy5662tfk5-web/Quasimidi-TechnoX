#!/usr/bin/env python3
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from generate_synthetic_technox_bank import (
    EXPECTED_ASSIGNMENTS,
    SyntheticBankError,
    build_synthetic_bank,
    parse_factory_assignments,
    read_sys_ex,
)


class SyntheticTechnoxBankTests(unittest.TestCase):
    def test_factory_sysex_contains_76_unique_programs(self):
        sysex = read_sys_ex(ROOT / "technox_3140_factory_performances.syx.gz")
        pairs, digest, assignment_count = parse_factory_assignments(sysex)
        self.assertEqual(len(pairs), EXPECTED_ASSIGNMENTS)
        self.assertEqual(assignment_count, 200)
        self.assertEqual(len(digest), 64)
        self.assertEqual(pairs, sorted(set(pairs)))

    def test_builds_76_distinct_pcm_mappings_and_integrity_hash(self):
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / "SampleBank"
            report = build_synthetic_bank(
                ROOT / "technox_3140_factory_performances.syx.gz",
                ROOT / "data" / "technox_ins.json",
                output,
                sample_rate=8000,
                sustain_cycles=12,
            )
            raw = (output / "waveforms.raw").read_bytes()
            mapping = json.loads((output / "sample_map.json").read_text(encoding="utf-8"))
            self.assertEqual(report["generated_program_count"], 76)
            self.assertEqual(mapping["format"], "technox-sam9407-map-v1")
            self.assertEqual(len(mapping["entries"]), 76)
            self.assertEqual(mapping["waveform_byte_count"], len(raw))
            self.assertEqual(mapping["waveform_sha256"], hashlib.sha256(raw).hexdigest())
            self.assertEqual(mapping["provenance"]["kind"], "synthetic-placeholder-not-rom")
            self.assertEqual(mapping["provenance"]["factory_part_assignment_count"], 200)

            identities, sample_hashes = set(), set()
            for entry in mapping["entries"]:
                identity = (entry["bank"], entry["program"])
                self.assertNotIn(identity, identities)
                identities.add(identity)
                self.assertEqual(entry["source_type"], "synthetic-placeholder")
                self.assertEqual(entry["byte_order"], "little_endian")
                self.assertLess(entry["start_word"], entry["end_word"])
                sample = raw[entry["start_word"] * 2:entry["end_word"] * 2]
                self.assertGreater(len(sample), 512)
                self.assertNotEqual(sample, b"\x00" * len(sample))
                sample_hashes.add(hashlib.sha256(sample).digest())
                if entry["loop_mode"] == "forward":
                    self.assertLess(entry["start_word"], entry["loop_start_word"])
                    self.assertLess(entry["loop_start_word"], entry["loop_end_word"])
                    self.assertLess(entry["loop_end_word"], entry["end_word"])
                else:
                    self.assertEqual(entry["loop_mode"], "one_shot")
                    self.assertEqual(entry["loop_start_word"], 0)
                    self.assertEqual(entry["loop_end_word"], 0)
            self.assertEqual(len(identities), 76)
            self.assertEqual(len(sample_hashes), 76)
            self.assertTrue((output / "README.txt").exists())

    def test_rejects_incomplete_sysex(self):
        with self.assertRaisesRegex(SyntheticBankError, "expected 300 factory frames"):
            parse_factory_assignments(b"\xF0\xF7")


if __name__ == "__main__":
    unittest.main()
