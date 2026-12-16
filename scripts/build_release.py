"""Build the two release packages from this source and ROLI's own LUMI Keys 1.3.9 update.

    python3 scripts/build_release.py "BLOCKS lightkey 1.3.9.syx" --output release

- c1.4.0-inofficial, fixed stock: the fixes of docs/FIXES.md as on 2026-11-27 (fixes-7), with
  ROLI's built-in program copied from ROLI's update;
- c2.2.0-inofficial, v2: those fixes, the velocity work V6-V8, V11, V13 and the velocity curve
  page's curve V14, and the owner's script's whole behaviour native in the firmware, with no
  LittleFoot VM and no built-in program (LUMI_FIX_NATIVE, docs/fixes/v2-6.md). It replaces
  c2.1.0-inofficial (the VM running the owner's script, replacement/littlefoot/CustomRoliPianoM.bin,
  built in; owner, 2026-12-16), which this script at commit b82f416 builds, as it builds
  c2.0.0-inofficial at commit faccaba.

ROLI's update supplies the stock application image (the build checks its vectors against it,
and the fixed-stock image takes ROLI's built-in program from it) and the packages' header
lines; it is not part of this source. Needs LLVM clang and zig (ld.lld, objcopy); the
published packages were built with Homebrew clang 20.1.7 (CLANG, default
/opt/homebrew/opt/llvm/bin/clang) and zig 0.16.0, and the script says whether yours are equal
to them byte for byte. Files only: nothing is sent to a keyboard.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import firmware_codec as F  # noqa: E402

ROLI_UPDATE = "7f621804adabcd82628ef418df54039854e33c4a8cefc0212c88d54e791e91ca"  # BLOCKS lightkey 1.3.9.syx
STOCK_IMAGE = "fbd4a776d13ba0cdc5e72ff4774ef10ef236cc6eeaaf917f680eb09c568fa4dd"
# (version, what, extra flags, built-in program or None for ROLI's, image sha256, package sha256)
RELEASES = [
    ("c1.4.0-inofficial", "fixed stock", "-DLUMI_FIX_V6=0 -DLUMI_FIX_V7=0 -DLUMI_FIX_V8=0", None,
     "f97ded5a4d0f99d75518f60a5e8db406b1701a1f7e6a4985f63b5886217fddd7",
     "c4285e8348e152326ed0b0919b277244225fdb8ab85b8508e6bc01ebb37b5ed7"),
    ("c2.2.0-inofficial", "v2, native", "-DLUMI_FIX_NATIVE=1", None,
     "017adaa7959f619824f5b170dcdfc2f7ed85a7f5f2dd0721614b7834ae77cb11",
     "0e55a43be0ade89c3b3f663da7f92b537f64d7bfaf0e4ea4257d71898edcca4b"),
]


def package_name(version):
    """The published package's file name: the project's name and the version line (owner,
    2026-12-16). Until then they were called lumi-app-only-<version>.syx, as the project's
    private research packages still are."""
    return f"piano-m-custom-{version}.syx"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("roli_update", type=Path, help="ROLI's BLOCKS lightkey 1.3.9.syx")
    parser.add_argument("--output", type=Path, default=ROOT / "release", help="a new directory")
    args = parser.parse_args()
    update = args.roli_update.read_bytes()
    if sha(update) != ROLI_UPDATE:
        parser.error(f"{args.roli_update} is not ROLI's LUMI Keys 1.3.9 update (sha256 {ROLI_UPDATE[:16]}...)")
    _, images = F.decode(update)
    assert sha(images[5]) == STOCK_IMAGE
    args.output.mkdir(parents=True, exist_ok=False)
    stock = args.output / "stock-1.3.9-application.bin"
    stock.write_bytes(images[5])
    equal = True
    for version, what, flags, program, image_sha, package_sha in RELEASES:
        build = args.output / f"build-{version}"
        env = dict(os.environ, LUMI_EXTRA_FLAGS=flags, LUMI_PROGRAM="")
        command = [sys.executable, str(ROOT / "replacement/tools/build_application.py"), "--output", str(build),
                   "--builtin-image", str(stock)] + (["--program", str(program)] if program else [])
        subprocess.run(command, env=env, check=True)
        image = (build / "lumi_application.bin").read_bytes()
        package = F.build_stm32_only(update, image, version)
        assert F.decode(package)[1] == {5: image}
        name = args.output / package_name(version)
        name.write_bytes(package)
        same = sha(image) == image_sha and sha(package) == package_sha
        equal &= same
        print(f"{name.name} ({what}): image {len(image):,} bytes, sha256 {sha(image)}; package sha256 {sha(package)}; "
              + ("equal to the published package" if same else "NOT equal to the published package"))
    stock.unlink()
    print("Both packages are the published ones, byte for byte." if equal else
          "A package differs from the published one: another compiler or linker version gives other bytes.")


if __name__ == "__main__":
    main()
