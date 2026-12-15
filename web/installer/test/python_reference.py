"""firmware_codec.decode's reading of each package named, as JSON lines, for protocol.test.mjs.

Files only; sends nothing.
"""
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts"))
import firmware_codec as fc  # noqa: E402

for name in sys.argv[1:]:
    blob = Path(name).read_bytes()
    try:
        manifest, images = fc.decode(blob)
    except ValueError as error:
        print(json.dumps({"file": name, "error": str(error)}))
        continue
    print(json.dumps({"file": name, "version": manifest["version"], "device": manifest["device"],
                      "messages": manifest["messages"], "slots": sorted(images),
                      "image_sha256": hashlib.sha256(images[5]).hexdigest() if 5 in images else None,
                      "final_crc32": manifest["final_crc32"]}))
