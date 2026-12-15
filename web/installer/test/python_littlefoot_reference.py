"""scripts/littlefoot_upload.py's readings, as JSON, for littlefoot.test.mjs. Files only; sends nothing.

  python_littlefoot_reference.py steps PLAN DEVICE COUNTER SAVE   the messages the upload sends, in order
  python_littlefoot_reference.py decode HEX...                    decode() of each device packet
"""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts"))
import littlefoot_upload as U  # noqa: E402

if sys.argv[1] == "steps":
    plan, device, counter, save = sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5] == "1"
    print(json.dumps([value.hex() for kind, value, _ in U.steps(U.read_plan(plan), device, counter, save)
                      if kind == "send"]))
else:
    out = []
    for text in sys.argv[2:]:
        decoded = U.decode(bytes.fromhex(text))
        out.append(None if decoded is None else dict(index=decoded[0], acks=decoded[1], blocks=decoded[2]))
    print(json.dumps(out))
