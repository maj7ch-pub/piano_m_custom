"""Build the M1 STM32 application image from original sources and check it.

Files only: nothing is packaged, sent or flashed. Needs clang (any build with the
ARM backend) and zig, which provides ld.lld and objcopy.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess

SLOT_START = 0x08020000
SLOT_SIZE = 0x1CFE4
METADATA_END = 0x0803D000  # installed metadata, written by the bootloader; M1 reads it
RAM_START = 0x20000000
RAM_SIZE = 128 * 1024
STACK_RESERVE = 0x1000
VECTOR_COUNT = 113

SOURCES = ["m1/startup.c", "m1/board.c", "m1/link.c", "m1/main.c",
           "src/lumi_link.c", "src/lumi_queue.c", "src/lumi_ring.c", "src/lumi_control.c"]
CFLAGS = ["--target=thumbv7em-none-eabi", "-mcpu=cortex-m4", "-mfloat-abi=soft",
          "-ffreestanding", "-fno-common", "-ffunction-sections", "-fdata-sections",
          "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Os", "-g"]

# What M1 must never write: flash programming and option-byte control, the
# system reset request, the ST ROM, OTP, option bytes, and flash outside its slot.
FORBIDDEN_WORDS = {
    0x40023C04: "FLASH_KEYR", 0x40023C08: "FLASH_OPTKEYR", 0x40023C0C: "FLASH_SR",
    0x40023C10: "FLASH_CR", 0x40023C14: "FLASH_OPTCR", 0xE000ED0C: "SCB_AIRCR",
}
FORBIDDEN_RANGES = [
    (0x1FFF0000, 0x1FFFC010, "system memory, OTP or option bytes"),
    (0x08000000, SLOT_START, "flash below the application slot"),
    (METADATA_END, 0x08080000, "flash above the installed metadata"),
]


def forbidden(value):
    if value in FORBIDDEN_WORDS:
        return FORBIDDEN_WORDS[value]
    for start, end, name in FORBIDDEN_RANGES:
        if start <= value < end:
            return name
    return None


def thumb_constants(code, base):
    """Yield (address, value) for every aligned word and every MOVW/MOVT pair
    loading one register, so constants built by instructions are seen too."""
    for offset in range(0, len(code) - 3, 4):
        yield base + offset, struct.unpack_from("<I", code, offset)[0]
    low = {}
    for offset in range(0, len(code) - 3, 2):
        first, second = struct.unpack_from("<HH", code, offset)
        kind = first & 0xFBF0
        if kind not in (0xF240, 0xF2C0) or second & 0x8000:
            continue
        value = (((first & 0xF) << 12) | ((first & 0x400) << 1) |
                 ((second & 0x7000) >> 4) | (second & 0xFF))
        register = (second >> 8) & 0xF
        if kind == 0xF240:
            low[register] = (offset, value)
        elif register in low and offset - low[register][0] <= 32:
            yield base + offset, (value << 16) | low[register][1]


def load_segments(elf):
    if elf[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", elf, 18)[0] != 40:
        raise SystemExit("linker output is not a little-endian ELF32 ARM file")
    entry, phoff = struct.unpack_from("<II", elf, 24)
    phentsize, phnum = struct.unpack_from("<HH", elf, 42)
    segments = []
    for i in range(phnum):
        p_type, _, vaddr, paddr, filesz, memsz = struct.unpack_from("<6I", elf, phoff + i * phentsize)
        if p_type == 1:
            segments.append((vaddr, paddr, filesz, memsz))
    return entry, segments


def dependencies(path, root):
    """The files under root that a clang -MMD dependency file names."""
    names = path.read_text().replace("\\\n", " ").split(":", 1)[1].split()
    return {Path(name).resolve() for name in names if Path(name).resolve().is_relative_to(root)}


def check_image(entry, segments, image, root, sources):
    problems = []
    loaded = [paddr for _, paddr, filesz, _ in segments if filesz]
    if not loaded or min(loaded) != SLOT_START:
        problems.append(f"the image does not start at {SLOT_START:#010x}")
    for vaddr, paddr, filesz, memsz in segments:
        if filesz and not SLOT_START <= paddr <= paddr + filesz <= SLOT_START + SLOT_SIZE:
            problems.append(f"load segment {paddr:#010x}+{filesz:#x} leaves the slot")
    ram = sum(memsz for vaddr, _, _, memsz in segments if RAM_START <= vaddr < RAM_START + RAM_SIZE)
    if ram > RAM_SIZE - STACK_RESERVE:
        problems.append(f"static RAM {ram:#x} leaves less than {STACK_RESERVE:#x} for the stack")
    if len(image) > SLOT_SIZE:
        problems.append(f"image is {len(image):#x} bytes; the slot holds {SLOT_SIZE:#x}")
    if len(image) < VECTOR_COUNT * 4:
        problems.append("image is shorter than the vector table")
        return problems, ram

    vectors = struct.unpack_from(f"<{VECTOR_COUNT}I", image)
    if vectors[0] != RAM_START + RAM_SIZE:
        problems.append(f"initial SP {vectors[0]:#010x}; the boot chain needs one above 0x2001EFFF")
    for index, vector in enumerate(vectors[1:], 1):
        if vector and not (vector & 1 and SLOT_START <= vector - 1 < SLOT_START + len(image)):
            problems.append(f"vector {index} = {vector:#010x} is not a Thumb address in the image")
    if vectors[1] != entry | 1:
        problems.append(f"ELF entry {entry:#010x} differs from the reset vector {vectors[1]:#010x}")

    for address, value in thumb_constants(image, SLOT_START):
        name = forbidden(value)
        if name:
            problems.append(f"constant {value:#010x} ({name}) at {address:#010x}")
    # The source text of what M1 compiles: m1/, its sources and their headers.
    for path in sorted(set((root / "m1").iterdir()) | set(sources)):
        for match in re.finditer(r"0[xX]([0-9a-fA-F]{8})", path.read_text()):
            name = forbidden(int(match.group(1), 16))
            if name:
                problems.append(f"{path.relative_to(root)} mentions {match.group(0)} ({name})")
    return problems, ram


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    root = Path(__file__).resolve().parents[1]
    parser.add_argument("--output", type=Path, default=root / "build" / "m1")
    args = parser.parse_args()
    clang = shlex.split(os.environ.get("CLANG", "clang"))
    zig = os.environ.get("ZIG") or shutil.which("zig")
    if zig is None:
        raise SystemExit("zig not found; set ZIG to its path")

    objects = args.output / "obj"
    objects.mkdir(parents=True, exist_ok=True)
    built = []
    scanned = set()
    for source in SOURCES:
        obj = objects / (Path(source).stem + ".o")
        dep = obj.with_suffix(".d")
        subprocess.run(clang + CFLAGS + ["-I", str(root / "include"), "-I", str(root / "m1"),
                                         "-MMD", "-MF", str(dep), "-c", str(root / source), "-o", str(obj)],
                       check=True)
        built.append(str(obj))
        scanned |= dependencies(dep, root)
    if not {(root / source).resolve() for source in SOURCES} <= scanned:
        raise SystemExit("the dependency files do not name every M1 source")
    elf = args.output / "m1.elf"
    binary = args.output / "m1.bin"
    subprocess.run([zig, "ld.lld", "-T", str(root / "m1" / "m1.ld"), "--gc-sections",
                    f"-Map={args.output / 'm1.map'}", "-o", str(elf)] + built, check=True)
    subprocess.run([zig, "objcopy", "-O", "binary", str(elf), str(binary)], check=True)

    entry, segments = load_segments(elf.read_bytes())
    image = binary.read_bytes()
    problems, ram = check_image(entry, segments, image, root, scanned)
    if problems:
        raise SystemExit("M1 image checks failed:\n  " + "\n  ".join(problems))
    print(f"{binary}: {len(image)} of {SLOT_SIZE} bytes, static RAM {ram} bytes")
    print(f"sha256 {hashlib.sha256(image).hexdigest()}")
    print("Checked: slot bounds, vector table, entry, initial SP, and no forbidden\n"
          "register or region constants (literal and MOVW/MOVT scan; base-plus-offset\n"
          "access is left to the disassembly review), nor addresses in the source text\n"
          f"of m1/ and the {len(scanned)} files M1 compiles. Not packaged, sent or installed.")


if __name__ == "__main__":
    main()
