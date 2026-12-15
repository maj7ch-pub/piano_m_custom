"""ble_midi.py's framing and reader for the cases on stdin, as JSON, for protocol.test.mjs.

stdin: {"packets": [[message hex, stamp, payload], ...], "reader": [[packet hex, ...], ...]}
stdout: {"packets": [[packet hex, ...], ...], "reader": [[message hex, ...], ...]}
Files only; sends nothing.
"""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts"))
import ble_midi  # noqa: E402

cases = json.load(sys.stdin)
packets = [[p.hex() for p in ble_midi.ble_packets(bytes.fromhex(m), stamp, payload)]
           for m, stamp, payload in cases["packets"]]
readers = []
for stream in cases["reader"]:
    reader = ble_midi.BleMidiReader()
    readers.append([m.hex() for packet in stream for m in reader.feed(bytes.fromhex(packet))])
print(json.dumps({"packets": packets, "reader": readers}))
