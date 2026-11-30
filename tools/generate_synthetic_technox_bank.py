#!/usr/bin/env python3
"""Generate deterministic synthetic audition PCM for the 76 TechnoX factory-used programs.

This is a placeholder bank, NOT a waveform-ROM dump. It reads 3140 SysEx only
to discover the 76 Bank/Program identities in the 50 factory Performances.
IC4, IC51, the SysEx frames and their opaque bytes are never modified.
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import json
import math
import os
import random
import struct
import sys
import tempfile
from pathlib import Path
from typing import Dict, List, Sequence, Tuple

EXPECTED_PERFORMANCES = 50
FRAMES_PER_PERFORMANCE = 6
EXPECTED_ASSIGNMENTS = 76
SAMPLE_RATE_DEFAULT = 22050
ROOT_NOTE = 60
DEFAULT_SUSTAIN_CYCLES = 1024  # ~3.9 s at C4; avoids the old 0.245 s buzzy loop.
BANK_NAMES = ("A", "B", "C", "D")


class SyntheticBankError(ValueError):
    pass


def read_sys_ex(path: Path) -> bytes:
    try:
        data = path.read_bytes()
        return gzip.decompress(data) if data.startswith(b"\x1f\x8b") else data
    except (OSError, EOFError, gzip.BadGzipFile) as exc:
        raise SyntheticBankError("cannot read factory SysEx {}: {}".format(path, exc))


def parse_factory_assignments(data: bytes) -> Tuple[List[Tuple[int, int]], str, int]:
    frames: List[bytes] = []
    cursor = 0
    while cursor < len(data):
        if data[cursor] != 0xF0:
            raise SyntheticBankError("byte outside an F0...F7 SysEx frame")
        end = data.find(b"\xF7", cursor + 1)
        if end < 0:
            raise SyntheticBankError("unterminated SysEx frame")
        frame = data[cursor:end + 1]
        if any(value & 0x80 for value in frame[1:-1]):
            raise SyntheticBankError("non-7-bit SysEx payload byte")
        frames.append(frame)
        cursor = end + 1
        if len(frames) > EXPECTED_PERFORMANCES * FRAMES_PER_PERFORMANCE:
            raise SyntheticBankError("too many factory SysEx frames")

    expected_count = EXPECTED_PERFORMANCES * FRAMES_PER_PERFORMANCE
    if len(frames) != expected_count:
        raise SyntheticBankError("expected {} factory frames, found {}".format(expected_count, len(frames)))

    header = bytes((0xF0, 0x3F, 0x00, 0x22, 0x44))
    frame_types = (0x05, 0x00, 0x01, 0x02, 0x03, 0x04)
    frame_sizes = (17, 74, 33, 33, 33, 33)
    pairs = set()
    assignment_count = 0

    for performance in range(EXPECTED_PERFORMANCES):
        base = performance * FRAMES_PER_PERFORMANCE
        source_index = performance + 5
        for frame_index, (frame_type, frame_size) in enumerate(zip(frame_types, frame_sizes)):
            frame = frames[base + frame_index]
            if (len(frame) != frame_size or frame[:5] != header or
                    frame[5] != source_index or frame[6] != frame_type or frame[-1] != 0xF7):
                raise SyntheticBankError("invalid frame {} in performance {}".format(frame_index, performance))
        for part in range(4):
            frame = frames[base + 2 + part]
            bank, program = frame[8], frame[9]
            if bank > 3 or program > 127:
                raise SyntheticBankError("invalid Bank/Program in performance {} Part {}".format(performance, part))
            pairs.add((bank, program))
            assignment_count += 1

    if assignment_count != 200:
        raise SyntheticBankError("expected 200 Part assignments, found {}".format(assignment_count))
    if len(pairs) != EXPECTED_ASSIGNMENTS:
        raise SyntheticBankError("expected {} unique programs, found {}".format(EXPECTED_ASSIGNMENTS, len(pairs)))
    return sorted(pairs), hashlib.sha256(data).hexdigest(), assignment_count


def load_catalog(path: Path) -> Dict[Tuple[int, int], str]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise SyntheticBankError("cannot read Technox.ins catalog {}: {}".format(path, exc))
    banks = document.get("program_banks") if isinstance(document, dict) else None
    if not isinstance(banks, dict):
        raise SyntheticBankError("catalog has no program_banks object")
    names: Dict[Tuple[int, int], str] = {}
    for bank, key in enumerate(BANK_NAMES):
        rows = banks.get(key)
        if not isinstance(rows, list) or len(rows) != 128:
            raise SyntheticBankError("catalog bank {} must contain 128 programs".format(key))
        for row in rows:
            if not isinstance(row, dict):
                raise SyntheticBankError("malformed program entry in bank {}".format(key))
            program, name = row.get("program"), row.get("name")
            if (isinstance(program, bool) or not isinstance(program, int) or
                    not 0 <= program <= 127 or not isinstance(name, str) or not name.strip()):
                raise SyntheticBankError("invalid program entry in bank {}".format(key))
            if (bank, program) in names:
                raise SyntheticBankError("duplicate Bank/Program in catalog")
            names[(bank, program)] = name.strip()
    if len(names) != 512:
        raise SyntheticBankError("catalog must contain exactly 512 Bank/Program names")
    return names


def family_for(name: str) -> str:
    n = name.casefold().replace("_", " ")
    if any(x in n for x in ("drum", "kick", "snare", "hat", "cymbal", "clap", "tom",
                            "noise shot", "bell tree", "triangle")):
        return "percussion"
    if any(x in n for x in ("music box", "glock", "bell", "mallet", "vibra", "vibes")):
        return "bell"
    if any(x in n for x in ("piano", "guitar", "pluck", "harp", "mellotron")):
        return "pluck"
    if any(x in n for x in ("bass", "moog", "ms-20", "taurus", "303")):
        return "bass"
    if any(x in n for x in ("choir", "voice", "vocal")):
        return "choir"
    if any(x in n for x in ("pad", "string", "cloud", "space", "angel", "atmos", "sweep")):
        return "pad"
    if any(x in n for x in ("organ", "farfisa")):
        return "organ"
    if any(x in n for x in ("fx", "effect", "storm", "zap", "fresh air", "splatter")):
        return "effect"
    return "lead"


def stable_rng(bank: int, program: int, name: str) -> random.Random:
    key = "{}:{}:{}".format(bank, program, name).encode("utf-8")
    return random.Random(int.from_bytes(hashlib.blake2s(key, digest_size=8).digest(), "little"))


def harmonic_wave(phase: float, family: str, weights: Sequence[float],
                  offsets: Sequence[float]) -> float:
    value = 0.0
    for index, (weight, offset) in enumerate(zip(weights, offsets), 1):
        if family == "organ" and index % 2 == 0:
            continue
        if family == "bass" and index % 3 == 0:
            weight *= 0.55
        value += weight * math.sin(phase * index + offset)
    return value


def synthesize_pcm(bank: int, program: int, name: str, sample_rate: int,
                   sustain_cycles: int) -> Tuple[List[int], str, int, int]:
    rng = stable_rng(bank, program, name)
    family = family_for(name)
    one_shot = family in ("percussion", "bell", "pluck", "effect")
    frequency = 440.0 * (2.0 ** ((ROOT_NOTE - 69) / 12.0))
    count = 7 if family in ("bell", "pluck") else 14
    slope = 0.72 + rng.random() * 0.9
    weights = [1.0 / (h ** slope) for h in range(1, count + 1)]
    offsets = [rng.uniform(-math.pi, math.pi) for _ in weights]
    if family in ("pad", "choir"):
        weights = [w * (1.22 if i % 2 == 0 else 0.88) for i, w in enumerate(weights)]
    elif family == "lead":
        weights = [w * (1.0 if i % 2 == 0 else 0.75) for i, w in enumerate(weights)]
    elif family == "bass":
        weights[0] *= 1.2

    samples: List[float] = []
    if one_shot:
        duration = 0.78 if family in ("percussion", "effect") else 1.28
        frame_count = max(256, int(sample_rate * duration))
        noise_state = 0.0
        for i in range(frame_count):
            t = i / float(sample_rate)
            if family == "percussion":
                if any(x in name.casefold() for x in ("kick", "tom")):
                    freq = 48.0 + 112.0 * math.exp(-t * 17.0)
                    phase = 2.0 * math.pi * freq * (t + (1.0 - math.exp(-t * 17.0)) / 17.0)
                    value = math.sin(phase) * math.exp(-t * 4.5)
                    value += 0.10 * math.sin(2.0 * math.pi * 1800.0 * t) * math.exp(-t * 65.0)
                else:
                    noise_state = 0.68 * noise_state + 0.32 * rng.uniform(-1.0, 1.0)
                    metallic = sum(math.sin(2.0 * math.pi * f * t) / (1.0 + k * 0.4)
                                  for k, f in enumerate((3100.0, 4170.0, 5230.0, 6800.0), 1))
                    decay = math.exp(-t * (8.0 if "hat" in name.casefold() else 4.2))
                    value = (0.7 * noise_state + 0.16 * metallic) * decay
            elif family == "effect":
                noise_state = 0.72 * noise_state + 0.28 * rng.uniform(-1.0, 1.0)
                phase = 2.0 * math.pi * (frequency * t + 90.0 * (1.0 - math.exp(-t * 7.0)))
                value = (0.42 * math.sin(phase) + 0.45 * noise_state) * math.exp(-t * 2.4)
                value += 0.12 * math.sin(phase * 2.0) * math.exp(-t * 3.5)
            elif family == "bell":
                ratios = (1.0, 2.01, 2.73, 3.91, 5.43, 6.8, 8.17)
                decays = (2.0, 3.0, 4.8, 5.7, 7.0, 8.5, 10.0)
                value = sum(weights[k] * math.sin(2.0 * math.pi * frequency * ratio * t + offsets[k])
                            * math.exp(-t * decays[k]) for k, ratio in enumerate(ratios))
            else:
                value = 0.0
                for k in range(count):
                    ratio = (k + 1) * (1.0 + 0.0015 * (k + 1) ** 2)
                    value += weights[k] * math.sin(2.0 * math.pi * frequency * ratio * t + offsets[k]) * math.exp(-t * (1.7 + 0.92 * k))
                value += 0.035 * rng.uniform(-1.0, 1.0) * math.exp(-t * 22.0)
            samples.append(value)
        loop_mode, loop_start, loop_end = "one_shot", 0, 0
    else:
        attack_ms = 220 if family == "pad" else 110 if family == "choir" else 55
        attack_frames = max(32, int(sample_rate * attack_ms / 1000.0))
        cycles = max(8, int(sustain_cycles))
        loop_frames = max(128, int(round(cycles * sample_rate / frequency)))
        release_frames = max(64, int(sample_rate * 0.34))
        loop_end = attack_frames + loop_frames
        noise_table = [rng.uniform(-1.0, 1.0) for _ in range(loop_frames)]
        for i in range(loop_end + release_frames):
            loop_position = i - attack_frames
            phase = 2.0 * math.pi * cycles * loop_position / loop_frames
            # Two complete, seam-safe timbre movements fit inside every loop.
            # The old 64-cycle image repeated at ~4.1 Hz around C4 and sounded
            # like a static test oscillator. Longer loops plus moving partial
            # balance give sustained programs audible spectral motion.
            motion_phase = 2.0 * math.pi * 2.0 * loop_position / loop_frames
            motion = math.sin(motion_phase)
            brightness = 0.68 + 0.27 * motion
            moving_weights = [
                weight * math.exp(-0.045 * harmonic * (1.0 - brightness))
                for harmonic, weight in enumerate(weights, 1)
            ]
            slow_level = 0.965 + 0.035 * math.sin(motion_phase)
            if family == "pad":
                modulated_phase = phase + 0.035 * motion
                value = harmonic_wave(modulated_phase, family, moving_weights, offsets)
                value += 0.23 * harmonic_wave(
                    phase * (1.0 + 1.0 / cycles) + 0.06 * motion,
                    family, moving_weights[:6], offsets[:6]
                )
                value += 0.025 * math.sin(phase * 0.125 + 0.18 * motion)
            elif family == "choir":
                formants = (0.4, 1.0, 0.85, 0.32, 0.62, 0.22, 0.14, 0.08, 0.06, 0.04, 0.02, 0.015, 0.01, 0.008)
                value = sum(w * f * math.sin(phase * h + offsets[h - 1])
                            for h, (w, f) in enumerate(zip(moving_weights, formants), 1))
                value += 0.07 * math.sin(phase * 2.0 + 0.015 * math.sin(phase) + 0.02 * motion)
            elif family == "bass":
                value = harmonic_wave(phase, family, moving_weights, offsets) + 0.28 * math.sin(phase * 0.5)
                value = math.tanh(value * 1.5)
            elif family == "organ":
                value = harmonic_wave(phase, family, moving_weights, offsets)
                value += 0.18 * math.sin(phase * 2.0 + offsets[0] + 0.015 * motion)
            else:
                value = harmonic_wave(phase + 0.025 * motion, family, moving_weights, offsets) + 0.08 * math.sin(phase * 2.0 + 0.3 + 0.02 * motion)
                if "303" in name.casefold() or "res" in name.casefold():
                    value = math.tanh(value * 2.3)
            if family in ("pad", "choir"):
                value += noise_table[(i - attack_frames) % loop_frames] * 0.018
            value *= slow_level
            if i < attack_frames:
                progress = i / float(attack_frames)
                envelope = 0.035 + 0.965 * (progress ** (1.6 if family == "pad" else 0.9))
                value = value * envelope + 0.025 * rng.uniform(-1.0, 1.0) * math.exp(-progress * 10.0)
            elif i >= loop_end:
                value *= math.exp(-((i - loop_end) / float(release_frames)) * 4.8)
            samples.append(value)
        loop_mode, loop_start = "forward", attack_frames

    peak = max((abs(v) for v in samples), default=0.0)
    if peak < 1.0e-9:
        raise SyntheticBankError("generator produced silence for {}".format(name))
    pcm = [max(-32768, min(32767, int(round(v * 0.72 / peak * 32767.0)))) for v in samples]
    return pcm, loop_mode, loop_start, loop_end


def build_synthetic_bank(sysex_path: Path, catalog_path: Path, output_dir: Path,
                         all_512: bool = False, sample_rate: int = SAMPLE_RATE_DEFAULT,
                         sustain_cycles: int = DEFAULT_SUSTAIN_CYCLES) -> dict:
    if not 4000 <= sample_rate <= 192000:
        raise SyntheticBankError("sample rate must be in 4000..192000 Hz")
    raw_sysex = read_sys_ex(sysex_path)
    factory_pairs, sysex_hash, assignment_count = parse_factory_assignments(raw_sysex)
    catalog = load_catalog(catalog_path)
    pairs = ([(b, p) for b in range(4) for p in range(128)] if all_512 else factory_pairs)
    output_dir.mkdir(parents=True, exist_ok=True)
    if not output_dir.is_dir():
        raise SyntheticBankError("output path is not a directory")

    waveform = output_dir / "waveforms.raw"
    sample_map = output_dir / "sample_map.json"
    waveform_tmp = waveform.with_name(waveform.name + ".tmp")
    map_tmp = sample_map.with_name(sample_map.name + ".tmp")
    entries = []
    next_word = 0
    try:
        with waveform_tmp.open("wb") as stream:
            for bank, program in pairs:
                name = catalog[(bank, program)]
                pcm, loop_mode, loop_start_frame, loop_end_frame = synthesize_pcm(
                    bank, program, name, sample_rate, sustain_cycles
                )
                start_word = next_word
                end_word = start_word + len(pcm)
                if end_word > 0x02000000:
                    raise SyntheticBankError("25-bit sample word-address space exceeded")
                stream.write(struct.pack("<{}h".format(len(pcm)), *pcm))
                next_word = end_word
                loop_start_word = start_word + loop_start_frame if loop_mode != "one_shot" else 0
                loop_end_word = start_word + loop_end_frame if loop_mode != "one_shot" else 0
                entries.append({
                    "bank": bank, "program": program, "layer": 0,
                    "key_low": 0, "key_high": 127, "velocity_low": 0, "velocity_high": 127,
                    "start_word": start_word, "end_word": end_word,
                    "loop_start_word": loop_start_word, "loop_end_word": loop_end_word,
                    "sample_rate": sample_rate, "root_note": ROOT_NOTE, "tune_cents": 0,
                    "gain": 112, "pan": 64, "byte_order": "little_endian",
                    "loop_mode": loop_mode,
                    "source_name": "B{}_P{:03d}_{}.synthetic".format(bank, program, name),
                    "program_name": name, "source_type": "synthetic-placeholder",
                    "synthesis_profile": family_for(name),
                })

        byte_count = waveform_tmp.stat().st_size
        digest = hashlib.sha256()
        with waveform_tmp.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
        waveform_hash = digest.hexdigest()
        document = {
            "format": "technox-sam9407-map-v1",
            "waveform_byte_count": byte_count,
            "waveform_sha256": waveform_hash,
            "entries": entries,
            "provenance": {
                "kind": "synthetic-placeholder-not-rom",
                "generator": "generate_synthetic_technox_bank.py",
                "sample_rate_hz": sample_rate, "root_note": ROOT_NOTE,
                "sustain_cycles": sustain_cycles,
                "source_performance_sysex_sha256": sysex_hash,
                "factory_performance_count": EXPECTED_PERFORMANCES,
                "factory_part_assignment_count": assignment_count,
                "factory_unique_program_count": len(factory_pairs),
                "generated_program_count": len(pairs),
                "all_512_mode": bool(all_512),
                "warning": "Synthetic PCM only; not Quasimidi factory waveform ROM or authentic factory samples.",
            },
        }
        map_tmp.write_text(json.dumps(document, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        os.replace(str(waveform_tmp), str(waveform))
        os.replace(str(map_tmp), str(sample_map))
    except Exception:
        for path in (waveform_tmp, map_tmp):
            try:
                path.unlink()
            except FileNotFoundError:
                pass
        raise

    (output_dir / "README.txt").write_text(
        "TechnoX synthetic audition bank\n\n"
        "This is newly generated placeholder PCM, not a waveform-ROM dump and not authentic factory audio.\n"
        "Sustained programs use long, slowly evolving loops (default 1024 cycles at C4).\n"
        "IC4, IC51, the 3140 SysEx and original Performance data are not modified.\n\n"
        "Install waveforms.raw and sample_map.json in:\n"
        "  ~/Library/Application Support/Quasimidi TechnoX/SampleBank/\n"
        "Restart the plugin/Standalone. Back up any existing SampleBank files first.\n\n"
        "Default mode: the 76 distinct Bank/Program pairs used by 50 factory Performances.\n"
        "Use --all-512 to generate all 4 x 128 catalog programs.\n",
        encoding="utf-8",
    )
    return {
        "sample_count": len(entries), "unique_waveform_count": len(entries),
        "word_count": next_word, "byte_count": byte_count,
        "waveform_sha256": waveform_hash, "factory_assignment_count": assignment_count,
        "factory_unique_program_count": len(factory_pairs), "generated_program_count": len(pairs),
        "all_512_mode": bool(all_512), "output_waveform": str(waveform),
        "output_map": str(sample_map),
    }


def main(argv: Sequence[str] | None = None) -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(
        description="Generate synthetic TechnoX audition PCM (not ROM data)."
    )
    parser.add_argument("--sysex", type=Path, default=root / "technox_3140_factory_performances.syx.gz",
                        help="factory 3140 SysEx, raw or gzip-compressed")
    parser.add_argument("--catalog", type=Path, default=root / "data" / "technox_ins.json",
                        help="program catalog extracted from Technox.ins")
    parser.add_argument("--output-dir", type=Path, required=True,
                        help="output folder for waveforms.raw and sample_map.json")
    parser.add_argument("--all-512", action="store_true",
                        help="generate all 512 program identities instead of the 76 factory-used pairs")
    parser.add_argument("--sample-rate", type=int, default=SAMPLE_RATE_DEFAULT)
    parser.add_argument("--sustain-cycles", type=int, default=DEFAULT_SUSTAIN_CYCLES)
    args = parser.parse_args(argv)
    try:
        report = build_synthetic_bank(args.sysex, args.catalog, args.output_dir,
                                      args.all_512, args.sample_rate, args.sustain_cycles)
    except (OSError, ValueError, struct.error) as exc:
        print("Synthetic TechnoX bank build failed: {}".format(exc), file=sys.stderr)
        return 2
    print("Generated {} synthetic programs from {} factory Part assignments.".format(
        report["generated_program_count"], report["factory_assignment_count"]))
    print("PCM image: {} ({} bytes, SHA-256 {})".format(
        report["output_waveform"], report["byte_count"], report["waveform_sha256"]))
    print("Sample map: {}".format(report["output_map"]))
    print("Synthetic placeholder only; no IC4/IC51 or waveform-ROM data was changed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
