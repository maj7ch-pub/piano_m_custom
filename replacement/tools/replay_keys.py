"""Replay scan frames through the connected native C note engine, offline.

Input JSON: {"reference": [r0,r1,r2], "config": {...optional overrides...},
             "frames": [{"timestamp_us": 0, "samples": [[48 ints],[48 ints],[48 ints]]}, ...]}.
References are electrical-reference values, not 48 raw startup samples. ADC
samples must be 0..4095. Timestamp 0 means unknown; no scan rate is assumed.
The engine supports logical notes with stock's channel allocation (single
channel, channel range, MPE zone), held-key poly or channel pressure and
pitch-bend glide, the frame's channel pressure and the LittleFoot key callbacks
(config key_handler), not the full stock MIDI router.
--demo is SYNTHETIC, not a captured keyboard recording.
No original firmware is read and no device is accessed. Nothing is installed.
"""
import argparse
import json
import math
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

SOURCES = ["src/lumi_keys.c", "src/lumi_stock_velocity.c", "src/lumi_stock_transform.c", "src/lumi_sensor.c", "src/lumi_velocity.c", "src/lumi_packet.c"]
DEFAULTS = dict(midi_mode=2, channel=1, velocity_sensitivity=64, fixed_velocity=0,
                fixed_velocity_value=127, lift_sensitivity=127, lift_sensitivity_max=127,
                octave=0, transpose=0, topology_octave=0, chord=0, arpeggiator=0, board_variant=7,
                pressure=1, glide=1, pressure_sensitivity=127, pressure_sensitivity_max=127,
                aftertouch_mode=0, bend_range=48, glide_semitones=1, bend_owner=1, key_handler=0,
                channel_end=16, mpe_members=15, mpe_zone=0)


def demo():
    frames = []
    for amplitude in [0, 0, 100, 200, 400, 700, 1000, 1400, 1400, 1400] + [0] * 51:
        samples = [[0] * 48 for _ in range(3)]
        if amplitude:
            samples[0][2] = samples[0][3] = amplitude
            samples[2][2] = samples[2][3] = 100
        frames.append(dict(timestamp_us=0, samples=samples))
    return dict(reference=[0, 0, 0], frames=frames)


def encode(document, max_frames):
    reference = document.get("reference")
    if not isinstance(reference, list) or len(reference) != 3 or any(
            isinstance(r, bool) or not isinstance(r, (int, float)) or
            not math.isfinite(r) or r < 0 or r > 3.4028234e38 for r in reference):
        raise ValueError("reference must contain three finite nonnegative float32 values")
    config = dict(DEFAULTS)
    overrides = document.get("config", {})
    if not isinstance(overrides, dict) or set(overrides) - set(config):
        raise ValueError("unknown config fields")
    config.update(overrides)
    for name, value in config.items():
        lower, upper = (-128, 127) if name in ("octave", "transpose", "topology_octave") else (0, 255)
        if type(value) is not int or not lower <= value <= upper:
            raise ValueError(f"invalid integer config field {name}")
    frames = document.get("frames")
    if not isinstance(frames, list) or len(frames) > max_frames:
        raise ValueError(f"frames must be a list of at most {max_frames} records")
    lines = [" ".join(format(float(r), ".9g") for r in reference),
             " ".join(str(v) for v in config.values()), str(len(frames))]
    for n, frame in enumerate(frames, 1):
        if not isinstance(frame, dict):
            raise ValueError(f"frame {n}: expected object")
        time = frame.get("timestamp_us", 0)
        samples = frame.get("samples")
        if type(time) is not int or not 0 <= time <= 0xffffffff:
            raise ValueError(f"frame {n}: timestamp_us must be uint32")
        if not isinstance(samples, list) or len(samples) != 3 or any(
                not isinstance(p, list) or len(p) != 48 or
                any(type(s) is not int or not 0 <= s <= 4095 for s in p) for p in samples):
            raise ValueError(f"frame {n}: samples must be three lists of 48 12-bit integers")
        lines.append(str(time) + " " + " ".join(str(s) for p in samples for s in p))
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", type=Path, nargs="?")
    parser.add_argument("--demo", action="store_true")
    parser.add_argument("--key", type=int, default=1, help="key 0..23 whose diagnostics to print")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--max-frames", type=int, default=100000)
    args = parser.parse_args()
    if bool(args.input) == args.demo:
        parser.error("supply either an input JSON file or --demo")
    if not 0 <= args.key < 24 or not 0 <= args.max_frames <= 1000000:
        parser.error("key must be 0..23 and max-frames 0..1000000")
    try:
        document = demo() if args.demo else json.loads(args.input.read_text())
        if not isinstance(document, dict):
            raise ValueError("input must be an object")
        numeric = encode(document, args.max_frames)
    except (ValueError, TypeError, OSError) as error:
        parser.error(str(error))
    root = Path(__file__).resolve().parents[1]
    approved = Path(tempfile.gettempdir()) / "opencode"
    temp_root = str(approved) if approved.is_dir() else None
    with tempfile.TemporaryDirectory(prefix="roli-key-replay-", dir=temp_root) as directory:
        executable = Path(directory) / "replay"
        flags = ["-std=c11", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-pedantic"]
        if args.sanitize:
            flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + flags + ["-I", str(root / "include")] +
                       [str(root / p) for p in SOURCES] + [str(root / "tools/replay_keys.c"), "-lm",
                                                         "-o", str(executable)], check=True)
        print(json.dumps({"source": "synthetic demonstration" if args.demo else "caller-supplied frames",
                          "coverage": "logical notes with stock channel allocation (single, range, "
                                      "MPE zone), poly and channel pressure, pitch-bend glide and "
                                      "LittleFoot key callbacks; no chords/VM/router/transport",
                          "handlers": {0: "default (boot)", 1: "LittleFoot", 2: "app-chosen default"},
                          "timestamp_us_zero": "unknown; not an assumed scan rate",
                          "states": {0: "idle", 1: "attack", 2: "held", 3: "release_pending"}}), flush=True)
        subprocess.run([str(executable), str(args.key)], input=numeric, text=True, check=True)


if __name__ == "__main__":
    main()
