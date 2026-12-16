"""Build the stock-baseline STM32 application image from source, and check it.

Files only: nothing is packaged, sent or flashed. Needs clang with the ARM
backend and zig (ld.lld, objcopy). Every src/*.c but the test-only oracles
(ORACLE) is compiled at -Oz and linked with lumi_application.ld; --gc-sections
keeps what the vectors reach.

The built-in LittleFoot program (stock 0x08031B6E, 0x145B bytes) is a link-time
input, not source. --builtin-image takes the owner's verified stock image; the
bytes are generated into the output directory only, never into the source
tree. Which program a released image carries is the owner's decision.
--program (or LUMI_PROGRAM, so that the checks building through this module
take it) builds in another program instead: a LittleFoot source, compiled as
for an upload by scripts/littlefoot_build.sh's compiler against the device's
natives, or a .bin that compiler wrote. The owner's program
(replacement/littlefoot/) is v2's (2026-12-01).

Static checks on the linked image: stock's vector table shape and values,
the slot size, .data's sentinels and load copy, the stack room against stock's,
that the binding and its envs are in flash, and that no oracle code is linked.
Execution checks are scripts/application_device_check.py.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
SLOT, SLOT_SIZE = 0x08020000, 0x1CFE4  # the installed metadata begins at 0x0803CFE4
RAM, RAM_SIZE = 0x20000000, 0x20000
STOCK_BSS_END = 0x200127B0  # stock's stack room is 0x20020000 down to here
BUILTIN, BUILTIN_SIZE = 0x08031B6E, 0x145B
BUILTIN_ROOM = 0x08033520 - BUILTIN  # the flash bus answers the store vtable's word from 0x08033520 on
COMPILER = ROOT.parent / "rea/littlefoot/littlefoot_compile"
DATA_FIRST, DATA_LAST = 0x12345678, 0x98765432
# The address-map constructor and its shared callees: test-only oracles of
# lumi_application_construct.c (scripts/construct_direct_differential.py).
ORACLE = ["lumi_construct.c", "lumi_construct_native.c", "lumi_construct_map.c", "lumi_construct_shared.c",
          "lumi_config_shared.c", "lumi_store_shared.c", "lumi_queue_shared.c", "lumi_vm_shared.c",
          "lumi_vm_loader_shared.c", "lumi_vm_program_shared.c"]


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


STARTUP = module("application_build_startup", ROOT / "tools/test_startup.py")
# LUMI_DEVICE: the device's own registers where stock reads them directly (lumi_vm.c's TIM4 count).
# -mno-outline: no machine outliner, whose shared tails add a call and a return to hot paths that
# must take stock's cycles. -falign-functions=4: a function's cycles do not depend on where it is
# linked (a branch to a 32-bit instruction at 2 modulo 4 takes one more), so scripts/vm_timing.py's
# build of these objects takes the image's cycles.
FLAGS = ["-Oz" if f == "-O2" else f for f in module("application_build_flags", ROOT / "tools/build_key_engine.py").FLAGS]
FLAGS += ["-DLUMI_DEVICE", "-mno-outline", "-falign-functions=4"]
# LUMI_EXTRA_FLAGS: measurement builds only (scripts that drive the differential harness pass
# -DLUMI_THROUGH_BUS, so the service hooks and registers go where the harness can see them).
FLAGS += shlex.split(os.environ.get("LUMI_EXTRA_FLAGS", ""))
# The production compiler (owner, 2026-11-10): LLVM clang 20.1.7, whose code the cycle pads are
# measured on; CLANG overrides it (Apple clang is a behaviour cross-check, not production).
PINNED_CLANG = "/opt/homebrew/opt/llvm/bin/clang"
assert "-Oz" in FLAGS


def sha(data):
    return hashlib.sha256(data).hexdigest()


def builtin_source(data, origin):
    rows = [", ".join(f"0x{b:02X}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    return (f"/* Generated from {origin} for a local build.\n"
            " * Not source and not for distribution. */\n"
            "#include \"lumi_vm.h\"\n\n"
            "#include <stdint.h>\n\n"
            "const uint8_t lumi_device_builtin[LUMI_VM_BUILTIN_SIZE] = {\n    " + ",\n    ".join(rows) + ",\n};\n")


def compile_program(source, output):
    """The program's bytes, compiled as for an upload (a .bin: already compiled so); checked as
    the VM's loader takes them."""
    if source.suffix == ".bin":
        program = source.read_bytes()
        (output / "builtin_program.bin").write_bytes(program)
    else:
        compiler = Path(os.environ.get("LITTLEFOOT_COMPILE", COMPILER))
        target = output / "builtin_program.bin"
        with (output / "builtin_program.log").open("w") as log:
            subprocess.run([str(compiler), str(source), str(target), "--device-natives",
                            str(compiler.parent / "device-natives.txt")], stdout=log, stderr=subprocess.STDOUT, check=True)
        program = target.read_bytes()
    checksum, size = struct.unpack_from("<HH", program)
    total = size
    for b in program[2:]:
        total = (b + 3 * total) & 0xFFFF
    assert size == len(program) and checksum == total, "not a whole LittleFoot program"
    assert 10 <= size <= BUILTIN_ROOM, ("the program does not fit where the bus serves it", size, BUILTIN_ROOM)
    return program


def build(output, image, replace=None, program=None):
    """Compile, link and check into output (a new directory). Returns (elf, binary, report).

    replace maps a src/ file name to another source (a test's mutant). program: a LittleFoot
    source built in instead of stock's program (default LUMI_PROGRAM, else stock's)."""
    assert sha(image) == STARTUP.STOCK_SHA256, "not the verified stock 1.3.9 image"
    output.mkdir(parents=True, exist_ok=False)
    clang = shlex.split(os.environ.get("CLANG", PINNED_CLANG))
    zig = os.environ.get("ZIG") or shutil.which("zig")
    assert zig, "zig not found"
    program = program or os.environ.get("LUMI_PROGRAM") or None
    flags = FLAGS
    # c2.2.0 (-DLUMI_FIX_NATIVE=1): no VM, so no built-in program to link.
    native = "-DLUMI_FIX_NATIVE=1" in FLAGS
    generated = output / "lumi_device_builtin.c"
    if native:
        assert program is None, "a build with LUMI_FIX_NATIVE has no LittleFoot program"
        builtin = b""
    elif program is None:
        builtin = image[BUILTIN - SLOT:BUILTIN - SLOT + BUILTIN_SIZE]
        origin = "the owner's verified stock 1.3.9 image"
    else:
        program = Path(program).resolve()
        builtin = compile_program(program, output)
        origin = f"{program.name} (built-in program instead of stock's)"
        flags = FLAGS + [f"-DLUMI_VM_BUILTIN_SIZE=0x{len(builtin):X}u"]
    if not native:
        generated.write_text(builtin_source(builtin, origin))
    replace = replace or {}
    assert all((ROOT / "src" / name).is_file() and name not in ORACLE for name in replace), replace
    assert all((ROOT / "src" / name).is_file() for name in ORACLE), "an oracle source is missing"
    sources = [replace.get(p.name, p) for p in sorted((ROOT / "src").glob("*.c")) if p.name not in ORACLE]
    objects = []
    for source in sources + ([] if native else [generated]):
        obj = output / "obj" / (source.stem + ".o")
        obj.parent.mkdir(exist_ok=True)
        subprocess.run(clang + flags + ["-I", str(ROOT / "include"), "-I", str(ROOT / "src"),
                                        "-c", str(source), "-o", str(obj)], check=True)
        objects.append(str(obj))
    elf_path, bin_path = output / "lumi_application.elf", output / "lumi_application.bin"
    subprocess.run([zig, "ld.lld", "--gc-sections", "-T", str(ROOT / "lumi_application.ld"),
                    f"-Map={output / 'lumi_application.map'}", "-o", str(elf_path)] + objects, check=True)
    subprocess.run([zig, "objcopy", "-O", "binary", str(elf_path), str(bin_path)], check=True)
    elf, binary = STARTUP.Elf(elf_path), bin_path.read_bytes()
    report = check(elf, binary, image)
    if native:
        vm = sorted(name for name in elf.symbols if name in ("lumi_device_builtin", "lumi_vm_native_name", "lumi_vm_hash",
                                                             "lumi_vm_setup", "lumi_vm_write_byte"))
        assert not vm, ("VM code or a built-in program linked", vm)
    version = subprocess.run(clang + ["--version"], capture_output=True, text=True, check=True).stdout
    report.update(boundary=__doc__, flags=flags, compiler=version.splitlines()[0],
                  sources={(str(p.relative_to(ROOT)) if p.is_relative_to(ROOT) else str(p)): sha(p.read_bytes()) for p in sources +
                           [ROOT / "lumi_application.ld"] + sorted((ROOT / "include").glob("*.h")) +
                           ([program] if program else [])},
                  builtin_sha256=sha(builtin) if builtin else None, builtin_bytes=len(builtin),
                  elf_sha256=sha(elf.data), bin_sha256=sha(binary), bin_bytes=len(binary))
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    return elf, binary, report


def check(elf, binary, image):
    s = elf.symbols
    word = lambda at: struct.unpack_from("<I", binary, at - SLOT)[0]
    in_flash = lambda at: SLOT <= at < SLOT + len(binary)
    in_ram = lambda at: RAM <= at < RAM + RAM_SIZE
    table = STARTUP.vectors(elf, image, at=SLOT)
    assert binary[:452] == elf.read(SLOT, 452), "the binary does not begin with the vectors"
    assert len(binary) <= SLOT_SIZE, ("image too large for the slot", len(binary), SLOT_SIZE)
    for va, data, memsize in elf.segments:
        assert (SLOT <= va and va + memsize <= SLOT + SLOT_SIZE) or (in_ram(va) and va + memsize <= RAM + RAM_SIZE), hex(va)
    start, end, load = s["lumi_data_start"], s["lumi_data_end"], s["lumi_data_load"]
    assert start == RAM and end - start >= 8 and in_flash(load)
    assert len(binary) == load - SLOT + (end - start), "the binary must end with .data's load copy"
    assert binary[load - SLOT:] == elf.read(start, end - start)
    assert word(load) == DATA_FIRST and word(load + end - start - 4) == DATA_LAST, "the .data sentinels"
    bss_start, bss_end = s["lumi_bss_start"], s["lumi_bss_end"]
    assert end <= bss_start < bss_end <= STOCK_BSS_END, ("stack room below stock's", hex(bss_end))
    # The binding and every env it names are flash constants (lumi_application_entry.c).
    binding = s["lumi_application"]
    assert in_flash(binding)
    fields = struct.unpack_from("<11I", binary, binding - SLOT)
    names = ["start", "boot", "boot_env", "construct", "leds", "leds_env", "nordic", "nordic_env", "usb", "usb_env",
             "refusal"]
    b = dict(zip(names, fields))
    assert b["refusal"] == 0 and b["start"] == s["lumi_application_state_start"]
    assert in_flash(b["construct"]) and b["construct"] & 1, "construct is not Thumb code in the image"
    for name in ["boot_env", "leds_env", "nordic_env", "usb_env"]:
        assert in_flash(b[name]), name
    for name in ["boot", "leds", "nordic", "usb"]:
        assert bss_start <= b[name] < bss_end, name
    # The address-map constructor and its shared callees are test-only.
    oracle = sorted(name for name in s if name.startswith("lumi_construct") or "_shared" in name)
    assert not oracle, ("oracle code linked", oracle[:8])
    layout = word(b["boot_env"] + 44)
    assert in_flash(layout)
    copy, copies, zero, zeros, data_first, data_last, bss_first, bss_last = struct.unpack_from("<8I", binary, layout - SLOT)
    assert (copies, zeros) == (2, 2) and in_flash(copy) and in_flash(zero)
    assert struct.unpack_from("<6I", binary, copy - SLOT) == (load, start, end, load, 0x10000000, 0x10000000)
    assert struct.unpack_from("<4I", binary, zero - SLOT) == (bss_start, bss_end, 0x10000000, 0x10000000)
    assert (data_first, data_last, bss_first, bss_last) == (start, end - 4, bss_start, bss_end - 4)
    return dict(vector_table=table, text_end=load, data=[start, end], bss=[bss_start, bss_end],
                slot_free=SLOT_SIZE - len(binary), stack_room=RAM + RAM_SIZE - bss_end,
                stock_stack_room=RAM + RAM_SIZE - STOCK_BSS_END, binding=b)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--builtin-image", type=Path, required=True,
                        help="the owner's verified stock 1.3.9 application image")
    parser.add_argument("--program", type=Path,
                        help="a LittleFoot source, or its compiled .bin, to build in instead of stock's program "
                             "(default LUMI_PROGRAM)")
    args = parser.parse_args()
    _, binary, report = build(args.output, args.builtin_image.read_bytes(), program=args.program)
    print(f"built-in program: {report['builtin_bytes']} bytes, sha256 {report['builtin_sha256']}"
          if report["builtin_sha256"] else "built-in program: none (LUMI_FIX_NATIVE: no VM)")
    print(f"lumi_application.bin: {len(binary)} bytes, {report['slot_free']} free in the slot; "
          f"stack room {report['stack_room']} (stock {report['stock_stack_room']}); sha256 {report['bin_sha256']}")


if __name__ == "__main__":
    main()
