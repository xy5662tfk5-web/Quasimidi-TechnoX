#!/usr/bin/env python3
"""Convert captured PCM WAVs into the TechnoX external sample-bank format.

This imports audio captures; it does not decode the internal TechnoX waveform ROM.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
import wave
from pathlib import Path
from typing import List, Sequence, Tuple

MAX_WORD_COUNT = 0x02000000
MAX_PROGRAMS_PER_BANK = 256
MIN_SAMPLE_RATE = 4000
MAX_SAMPLE_RATE = 192000


class SampleBankBuildError(ValueError):
    pass


def _decode_sample(data: bytes, width: int) -> int:
    if width == 1:
        return (data[0] - 128) << 8  # WAV 8-bit PCM is unsigned.
    if width == 2:
        return int.from_bytes(data, "little", signed=True)
    if width == 3:
        return int.from_bytes(data, "little", signed=True) >> 8
    if width == 4:
        return int.from_bytes(data, "little", signed=True) >> 16
    raise SampleBankBuildError("only 8/16/24/32-bit PCM WAV is supported")


def read_wav_as_mono_i16(path: Path) -> Tuple[int, List[int]]:
    try:
        with wave.open(str(path), "rb") as wav:
            channels = wav.getnchannels()
            width = wav.getsampwidth()
            sample_rate = wav.getframerate()
            frame_count = wav.getnframes()
            if wav.getcomptype() != "NONE":
                raise SampleBankBuildError(
                    "{}: compressed WAV is unsupported".format(path.name)
                )
            if channels not in (1, 2):
                raise SampleBankBuildError(
                    "{}: expected 1 or 2 channels".format(path.name)
                )
            if width not in (1, 2, 3, 4):
                raise SampleBankBuildError(
                    "{}: unsupported PCM bit depth".format(path.name)
                )
            if not MIN_SAMPLE_RATE <= sample_rate <= MAX_SAMPLE_RATE:
                raise SampleBankBuildError(
                    "{}: sample rate outside {}..{} Hz".format(
                        path.name, MIN_SAMPLE_RATE, MAX_SAMPLE_RATE
                    )
                )
            if frame_count <= 0:
                raise SampleBankBuildError("{}: WAV contains no frames".format(path.name))
            raw = wav.readframes(frame_count)
    except (OSError, EOFError, wave.Error) as exc:
        raise SampleBankBuildError("{}: cannot read WAV: {}".format(path.name, exc))

    stride = channels * width
    if len(raw) != frame_count * stride:
        raise SampleBankBuildError("{}: truncated PCM data".format(path.name))

    result = []
    offset = 0
    for _ in range(frame_count):
        left = _decode_sample(raw[offset:offset + width], width)
        offset += width
        if channels == 2:
            right = _decode_sample(raw[offset:offset + width], width)
            offset += width
            value = int((left + right) / 2)  # truncation toward zero
        else:
            value = left
        result.append(max(-32768, min(32767, value)))
    return sample_rate, result


def build_sample_bank(input_directory: Path,
                      waveform_output: Path,
                      map_output: Path,
                      bank: int = 0,
                      start_program: int = 0,
                      root_note: int = 60,
                      gain: int = 127,
                      pan: int = 64,
                      manifest_file: Path = None) -> dict:
    if not input_directory.is_dir():
        raise SampleBankBuildError("input directory does not exist: {}".format(input_directory))
    if not 0 <= bank <= 255 or not 0 <= start_program <= 255:
        raise SampleBankBuildError("bank and start-program must be in 0..255")
    if not 0 <= root_note <= 127 or not 0 <= gain <= 127 or not 0 <= pan <= 127:
        raise SampleBankBuildError("root-note, gain and pan must be in 0..127")

    specs = []
    if manifest_file is None:
        wav_files = sorted(
            (p for p in input_directory.iterdir()
             if p.is_file() and p.suffix.lower() == ".wav"),
            key=lambda p: (p.name.casefold(), p.name),
        )
        if not wav_files:
            raise SampleBankBuildError("no WAV files found")
        if len(wav_files) > MAX_PROGRAMS_PER_BANK - start_program:
            raise SampleBankBuildError(
                "WAV files do not fit in the selected 256-program bank"
            )
        for index, wav_path in enumerate(wav_files):
            specs.append({
                "path": wav_path.resolve(),
                "bank": bank,
                "program": start_program + index,
                "layer": 0,
                "key_low": 0,
                "key_high": 127,
                "velocity_low": 0,
                "velocity_high": 127,
                "root_note": root_note,
                "tune_cents": 0,
                "gain": gain,
                "pan": pan,
                "loop_mode": "one_shot",
                "loop_start_frame": 0,
                "loop_end_frame": 0,
            })
    else:
        try:
            manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
        except (OSError, UnicodeError, json.JSONDecodeError) as exc:
            raise SampleBankBuildError(
                "cannot read sample manifest {}: {}".format(manifest_file, exc)
            )
        if not isinstance(manifest, dict) or not isinstance(manifest.get("entries"), list):
            raise SampleBankBuildError("manifest must contain an entries array")
        if manifest.get("format", "technox-sample-map-manifest-v1") != \
                "technox-sample-map-manifest-v1":
            raise SampleBankBuildError("unsupported manifest format")
        raw_entries = manifest["entries"]
        if not raw_entries:
            raise SampleBankBuildError("manifest entries array is empty")
        if len(raw_entries) > 2048:
            raise SampleBankBuildError("manifest has more than 2048 entries")

        root = input_directory.resolve()

        def read_int(item, key, default=None):
            value = item.get(key, default)
            if isinstance(value, bool) or not isinstance(value, int):
                raise SampleBankBuildError(
                    "manifest entry {} field {} must be an integer".format(
                        len(specs), key
                    )
                )
            return value

        for index, item in enumerate(raw_entries):
            if not isinstance(item, dict):
                raise SampleBankBuildError(
                    "manifest entry {} must be an object".format(index)
                )
            filename = item.get("file")
            if not isinstance(filename, str) or not filename:
                raise SampleBankBuildError(
                    "manifest entry {} requires a file name".format(index)
                )
            relative = Path(filename)
            if relative.is_absolute():
                raise SampleBankBuildError(
                    "manifest entry {} file must be relative to the input directory".format(index)
                )
            wav_path = (root / relative).resolve()
            try:
                wav_path.relative_to(root)
            except ValueError:
                raise SampleBankBuildError(
                    "manifest entry {} file escapes the input directory".format(index)
                )
            if not wav_path.is_file() or wav_path.suffix.lower() != ".wav":
                raise SampleBankBuildError(
                    "manifest entry {} does not reference an existing WAV file".format(index)
                )

            entry = {
                "path": wav_path,
                "bank": read_int(item, "bank"),
                "program": read_int(item, "program"),
                "layer": read_int(item, "layer", 0),
                "key_low": read_int(item, "key_low", 0),
                "key_high": read_int(item, "key_high", 127),
                "velocity_low": read_int(item, "velocity_low", 0),
                "velocity_high": read_int(item, "velocity_high", 127),
                "root_note": read_int(item, "root_note", 60),
                "tune_cents": read_int(item, "tune_cents", 0),
                "gain": read_int(item, "gain", 127),
                "pan": read_int(item, "pan", 64),
                "loop_mode": item.get("loop_mode", "one_shot"),
                "loop_start_frame": read_int(item, "loop_start_frame", 0),
                "loop_end_frame": read_int(item, "loop_end_frame", 0),
            }
            if not 0 <= entry["bank"] <= 255 or not 0 <= entry["program"] <= 255:
                raise SampleBankBuildError(
                    "manifest entry {} bank/program must be in 0..255".format(index)
                )
            if not 0 <= entry["layer"] < 4:
                raise SampleBankBuildError(
                    "manifest entry {} layer must be in 0..3".format(index)
                )
            if not (0 <= entry["key_low"] <= entry["key_high"] <= 127):
                raise SampleBankBuildError(
                    "manifest entry {} has invalid key range".format(index)
                )
            if not (0 <= entry["velocity_low"] <= entry["velocity_high"] <= 127):
                raise SampleBankBuildError(
                    "manifest entry {} has invalid velocity range".format(index)
                )
            if not 0 <= entry["root_note"] <= 127:
                raise SampleBankBuildError(
                    "manifest entry {} root_note must be in 0..127".format(index)
                )
            if not -1200 <= entry["tune_cents"] <= 1200:
                raise SampleBankBuildError(
                    "manifest entry {} tune_cents must be in -1200..1200".format(index)
                )
            if not 0 <= entry["gain"] <= 127 or not 0 <= entry["pan"] <= 127:
                raise SampleBankBuildError(
                    "manifest entry {} gain/pan must be in 0..127".format(index)
                )
            if entry["loop_mode"] not in ("one_shot", "forward", "alternating"):
                raise SampleBankBuildError(
                    "manifest entry {} has unsupported loop_mode".format(index)
                )
            specs.append(entry)

        # A region is unique within one bank/program/layer. Disallow duplicates
        # here rather than silently letting the runtime replace one entry.
        identities = set()
        for index, entry in enumerate(specs):
            identity = (
                entry["bank"], entry["program"], entry["layer"],
                entry["key_low"], entry["key_high"],
                entry["velocity_low"], entry["velocity_high"],
            )
            if identity in identities:
                raise SampleBankBuildError(
                    "manifest contains duplicate bank/program/layer region at entry {}".format(index)
                )
            identities.add(identity)

    waveform_output.parent.mkdir(parents=True, exist_ok=True)
    map_output.parent.mkdir(parents=True, exist_ok=True)
    waveform_temp = waveform_output.with_name(waveform_output.name + ".tmp")
    map_temp = map_output.with_name(map_output.name + ".tmp")
    entries = []
    next_word = 0
    sample_cache = {}
    try:
        with waveform_temp.open("wb") as raw_file:
            for index, spec in enumerate(specs):
                wav_path = spec["path"]
                cache_key = str(wav_path)
                cached = sample_cache.get(cache_key)
                if cached is None:
                    sample_rate, samples = read_wav_as_mono_i16(wav_path)
                    start_word = next_word
                    end_word = start_word + len(samples)
                    if end_word > MAX_WORD_COUNT:
                        raise SampleBankBuildError(
                            "25-bit word-address space exceeded at {}".format(wav_path.name)
                        )
                    raw_file.write(struct.pack("<{}h".format(len(samples)), *samples))
                    sample_cache[cache_key] = (
                        sample_rate, start_word, end_word, len(samples)
                    )
                    next_word = end_word
                else:
                    sample_rate, start_word, end_word, frame_count = cached

                loop_mode = spec["loop_mode"]
                if loop_mode == "one_shot":
                    loop_start_word = 0
                    loop_end_word = 0
                else:
                    loop_start_frame = spec["loop_start_frame"]
                    loop_end_frame = spec["loop_end_frame"]
                    if loop_end_frame == 0:
                        loop_end_frame = frame_count
                    if not (0 <= loop_start_frame < loop_end_frame <= frame_count):
                        raise SampleBankBuildError(
                            "manifest entry {} has invalid loop frame bounds".format(index)
                        )
                    loop_start_word = start_word + loop_start_frame
                    loop_end_word = start_word + loop_end_frame

                entries.append({
                    "bank": spec["bank"],
                    "program": spec["program"],
                    "layer": spec["layer"],
                    "key_low": spec["key_low"],
                    "key_high": spec["key_high"],
                    "velocity_low": spec["velocity_low"],
                    "velocity_high": spec["velocity_high"],
                    "start_word": start_word,
                    "end_word": end_word,
                    "loop_start_word": loop_start_word,
                    "loop_end_word": loop_end_word,
                    "sample_rate": sample_rate,
                    "root_note": spec["root_note"],
                    "tune_cents": spec["tune_cents"],
                    "gain": spec["gain"],
                    "pan": spec["pan"],
                    "byte_order": "little_endian",
                    "loop_mode": loop_mode,
                    "source_name": wav_path.name,
                })

        waveform_digest = hashlib.sha256()
        with waveform_temp.open("rb") as raw_file:
            for chunk in iter(lambda: raw_file.read(1024 * 1024), b""):
                waveform_digest.update(chunk)
        waveform_byte_count = waveform_temp.stat().st_size
        waveform_sha256 = waveform_digest.hexdigest()

        with map_temp.open("w", encoding="utf-8", newline="\n") as map_file:
            json.dump({
                "format": "technox-sam9407-map-v1",
                "waveform_byte_count": waveform_byte_count,
                "waveform_sha256": waveform_sha256,
                "entries": entries,
            }, map_file, ensure_ascii=False, indent=2)
            map_file.write("\n")

        os.replace(str(waveform_temp), str(waveform_output))
        os.replace(str(map_temp), str(map_output))
    except Exception:
        for temp in (waveform_temp, map_temp):
            try:
                temp.unlink()
            except FileNotFoundError:
                pass
        raise

    return {
        "sample_count": len(entries),
        "unique_waveform_count": len(sample_cache),
        "word_count": next_word,
        "byte_count": next_word * 2,
        "waveform_sha256": waveform_sha256,
        "entries": entries,
    }

def main(argv: Sequence[str] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Pack captured WAVs as mono 16-bit PCM and generate a sample map."
    )
    parser.add_argument("input_directory", type=Path)
    parser.add_argument("--waveform-out", type=Path, required=True)
    parser.add_argument("--map-out", type=Path, required=True)
    parser.add_argument("--bank", type=int, default=0)
    parser.add_argument("--start-program", type=int, default=0)
    parser.add_argument("--root-note", type=int, default=60)
    parser.add_argument("--gain", type=int, default=127)
    parser.add_argument("--pan", type=int, default=64)
    parser.add_argument(
        "--manifest", type=Path,
        help="optional JSON map manifest for layered/key/velocity zones"
    )
    args = parser.parse_args(argv)
    try:
        report = build_sample_bank(
            args.input_directory, args.waveform_out, args.map_out,
            args.bank, args.start_program, args.root_note, args.gain, args.pan,
            args.manifest
        )
    except (OSError, SampleBankBuildError, struct.error) as exc:
        print("Sample-bank build failed: {}".format(exc), file=sys.stderr)
        return 2

    print("Built {} samples: {} bytes ({} 16-bit words)".format(
        report["sample_count"], report["byte_count"], report["word_count"]
    ))
    print("Waveforms: {}".format(args.waveform_out))
    print("Map:       {}".format(args.map_out))
    print("Imported WAV captures; not a TechnoX internal waveform-ROM dump.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
