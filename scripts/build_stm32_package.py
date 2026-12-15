"""Offline STM32-only package builder. Never sends data to hardware. Analysis only, NOT flash approval."""
import argparse
from pathlib import Path

from firmware_codec import build_stm32_only, decode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", type=Path,
                        help="stock package supplying the V and I header lines")
    parser.add_argument("output", type=Path)
    parser.add_argument("--image", type=Path,
                        help="raw STM32 application linked for 0x08020000; default: the template's own")
    parser.add_argument("--version",
                        help="the V header line's value; default: the template's")
    args = parser.parse_args()
    template = args.template.read_bytes()
    image = args.image.read_bytes() if args.image else None
    result = build_stm32_only(template, image, args.version)
    manifest, _ = decode(result)
    region = manifest["regions"][0]
    # Exclusive creation: never overwrite a template or an existing artifact.
    with args.output.open("xb") as output:
        output.write(result)
    print("Wrote %d bytes: STM32 image %d bytes in %d packets, sha256 %s"
          % (len(result), region["size"], region["packet_count"], region["sha256"]))
    print("Final CRC-32 %s covers the STM32 image only." % manifest["final_crc32"])
    print("Offline artifact only; it has NOT been device-tested.")
    print("Files only: nothing was sent to a keyboard.")


if __name__ == "__main__":
    main()
