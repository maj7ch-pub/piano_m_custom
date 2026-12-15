"""Build and emulate the ARM startup glue at a synthetic address (not firmware).

No device access. No original image is needed for the native checks. --stock
adds differential execution against the caller-supplied verified 1.3.9 image.
Uses existing clang/zig and Unicorn (run with the project .venv).
"""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import random
import shlex
import shutil
import struct
import subprocess

try:
    from unicorn import (Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS,
                         UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_READ, UC_MEM_WRITE)
    from unicorn import arm_const as arm
except ImportError:
    Uc = None

ROOT = Path(__file__).resolve().parents[1]
STOCK_SHA256 = "fbd4a776d13ba0cdc5e72ff4774ef10ef236cc6eeaaf917f680eb09c568fa4dd"
SYNTHETIC = 0x10000000
RAM = 0x20000000
RAM_SIZE = 0x20000
RETURN = 0x10010000
ZERO_IRQS = {61, 62, 79, 80, 82, 83, 85, 86, 88, 89, 90}
SYSTEM = {
    1: ("lumi_reset_handler", 0x080201C4),
    2: ("lumi_nmi_handler", 0x080201CA),
    3: ("lumi_hardfault_handler", 0x080201CC),
    4: ("lumi_memmanage_handler", 0x080201E2),
    5: ("lumi_busfault_handler", 0x080201E4),
    6: ("lumi_usagefault_handler", 0x080201FA),
    11: ("lumi_svcall_handler", 0x08020210),
    12: ("lumi_debugmon_handler", 0x08020212),
    14: ("lumi_pendsv_handler", 0x08020214),
    15: ("lumi_systick_interrupt", 0x080213A4),
}
IRQS = {
    18: ("lumi_adc_interrupt", 0x0802CA50),
    40: ("lumi_link_select_interrupt", 0x08029664),
    47: ("lumi_led_dma_interrupt", 0x0802155C),
    56: ("lumi_dma2_stream0_handler", 0x08029660),
    67: ("lumi_usb_interrupt", 0x08022D5C),
    69: ("lumi_dma2_stream6_handler", 0x08028280),
    77: ("lumi_otg_hs_handler", 0x0802349C),
}
FAULTS = {
    3: ("hardfault", 0x0802117C),
    5: ("busfault", 0x0802117E),
    6: ("usagefault", 0x08021180),
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Elf:
    """Only the ELF32 little-endian segments and symbols the fixture needs."""
    def __init__(self, path):
        self.data = data = path.read_bytes()
        if data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 40:
            raise ValueError("expected little-endian ELF32 ARM")
        self.entry, phoff, shoff = struct.unpack_from("<III", data, 24)
        phsize, phnum, shsize, shnum = struct.unpack_from("<4H", data, 42)
        self.segments = []
        for i in range(phnum):
            kind, off, va, _, size, memsize = struct.unpack_from("<6I", data, phoff + i * phsize)
            if kind == 1 and memsize:
                self.segments.append((va, data[off:off + size], memsize))
        rows = [struct.unpack_from("<10I", data, shoff + i * shsize) for i in range(shnum)]
        self.symbols = {}
        for row in rows:
            if row[1] != 2:
                continue
            names = rows[row[6]]
            strings = data[names[4]:names[4] + names[5]]
            for off in range(row[4], row[4] + row[5], row[9]):
                name, value, _, _, _, section = struct.unpack_from("<IIIBBH", data, off)
                if name and section:
                    name = strings[name:].split(b"\0", 1)[0].decode()
                    self.symbols[name] = value

    def read(self, address, size):
        for va, data, _ in self.segments:
            if va <= address and address + size <= va + len(data):
                return data[address - va:address - va + size]
        raise ValueError(f"no initialized bytes at {address:#x}+{size}")


def build(output, source=None):
    output.mkdir(parents=True, exist_ok=True)
    clang = shlex.split(os.environ.get("CLANG", "clang"))
    zig = os.environ.get("ZIG") or shutil.which("zig")
    if not zig:
        raise RuntimeError("zig not found")
    flags = ["--target=thumbv7em-none-eabi", "-mcpu=cortex-m4", "-mfloat-abi=soft",
             "-ffreestanding", "-ffunction-sections", "-fdata-sections", "-std=c11",
             "-Wall", "-Wextra", "-Werror", "-pedantic", "-O2", "-g",
             "-I", str(ROOT / "include")]
    sources = [source or ROOT / "src/lumi_startup.c", ROOT / "tests/startup_fixture.c"]
    objects = [output / "startup.o", output / "fixture.o"]
    for source, obj in zip(sources, objects):
        subprocess.run(clang + flags + ["-c", str(source), "-o", str(obj)], check=True)
    elf = output / "startup.fixture.elf"
    subprocess.run([zig, "ld.lld", "-T", str(ROOT / "tests/startup_fixture.ld"),
                    f"-Map={output / 'startup.fixture.map'}", "-o", str(elf)] +
                   [str(obj) for obj in objects], check=True)
    return Elf(elf)


def vectors(elf, stock=None, at=SYNTHETIC):
    address = elf.symbols["lumi_vectors"]
    assert address == at and address % 512 == 0
    assert elf.entry == elf.symbols["lumi_reset_handler"]
    expected = [0x20020000]
    original = [0x20020000]
    for slot in range(1, 113):
        if slot < 16:
            entry = SYSTEM.get(slot)
        else:
            irq = slot - 16
            entry = None if irq in ZERO_IRQS else IRQS.get(irq, ("lumi_default_handler", 0x08020216))
        expected.append(elf.symbols[entry[0]] if entry else 0)
        original.append(entry[1] | 1 if entry else 0)
    actual = list(struct.unpack("<113I", elf.read(address, 452)))
    assert actual == expected, [(i, a, b) for i, (a, b) in enumerate(zip(actual, expected)) if a != b]
    assert all(v == 0 or v & 1 for v in actual[1:])
    # Symbol-based expectations alone would miss two roles accidentally made
    # aliases. Compare the sharing relation too, without comparing addresses.
    for i in range(1, 113):
        for j in range(i + 1, 113):
            assert (actual[i] == actual[j]) == (original[i] == original[j]), ("vector alias", i, j)
    stops = [elf.symbols[f"lumi_{name}_stop"] for name, _ in FAULTS.values()]
    assert len(set(stops)) == 3 and not set(stops) & set(actual[1:]), "fault stop alias"
    if stock is not None:
        assert list(struct.unpack_from("<113I", stock)) == original
    return dict(slots=113, zero_slots=actual.count(0),
                default_irqs=actual[16:].count(elf.symbols["lumi_default_handler"]))


def inputs(seeds):
    patterns = [0, 0xFFFFFFFF, 0x55555555, 0xAAAAAAAA,
                0xFFFFFFF1, 0xFFFFFFF9, 0xFFFFFFFD, 0xFFFFFFED]
    for number in range(len(patterns) + seeds):
        rng = random.Random(f"startup-{number}")
        # Constant patterns plus distinct-register inputs: uniform registers
        # alone cannot detect saving r10 instead of r11 or omitting r1 = LR.
        regs = [patterns[number]] * 13 if number < 4 else [rng.getrandbits(32) for _ in range(13)]
        yield dict(r=regs, lr=patterns[number] if number < len(patterns) else rng.getrandbits(32),
                   msp=RAM + RAM_SIZE - 8 * rng.randrange(0, 128),
                   psp=RAM + 0x10000 + 8 * rng.randrange(128),
                   control=2 if number & 1 else 0,
                   xpsr=0x01000000 | (rng.randrange(32) << 27))


def registers():
    return [getattr(arm, f"UC_ARM_REG_R{i}") for i in range(13)]


def run(elf, start, stop, state, exception=0, stock=None, normalize=None, spin=False):
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    if stock is not None:
        uc.mem_map(0x08020000, 0x20000)
        uc.mem_write(0x08020000, stock)
    else:
        pages = set()
        for va, data, memsize in elf.segments:
            for page in range(va & ~4095, (va + memsize + 4095) & ~4095, 4096):
                if page not in pages:
                    uc.mem_map(page, 4096)
                    pages.add(page)
            uc.mem_write(va, data)
    uc.mem_map(RAM, RAM_SIZE)
    uc.mem_write(RAM, b"\xA5" * RAM_SIZE)
    uc.mem_map(RETURN, 4096)
    uc.reg_write(arm.UC_ARM_REG_XPSR, state["xpsr"] | exception)
    uc.reg_write(arm.UC_ARM_REG_CONTROL, state["control"])
    uc.reg_write(arm.UC_ARM_REG_MSP, state["msp"])
    uc.reg_write(arm.UC_ARM_REG_PSP, state["psp"])
    for reg, value in zip(registers(), state["r"]):
        uc.reg_write(reg, value)
    uc.reg_write(arm.UC_ARM_REG_LR, state["lr"])
    accesses, instructions = [], []
    reached = 0

    def code(machine, address, size, context):
        nonlocal reached
        instructions.append(address)
        if address == stop:
            reached += 1
            if reached == (3 if spin else 1):
                machine.emu_stop()

    def access(machine, kind, address, size, value, context):
        # Exclude code and literal fetches, but reject any access elsewhere.
        if kind == UC_MEM_READ and not RAM <= address < RAM + RAM_SIZE:
            assert ((stock is not None and 0x08020000 <= address < 0x08040000) or
                    (stock is None and any(va <= address < va + n for va, _, n in elf.segments)))
            return
        assert RAM <= address and address + size <= RAM + RAM_SIZE, f"unexpected access {address:#x}"
        accesses.append((kind, address, size, normalize.get(value, value) if normalize else value))

    uc.hook_add(UC_HOOK_CODE, code)
    uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, access)
    uc.emu_start(start | 1, 0xFFFFFFFF, count=40)
    assert reached == (3 if spin else 1), f"stop {stop:#x} not reached; instructions {instructions}"
    regs = [uc.reg_read(reg) for reg in registers()]
    if normalize:
        regs = [normalize.get(v, v) for v in regs]
    snapshot = dict(r=regs, lr=uc.reg_read(arm.UC_ARM_REG_LR),
                    msp=uc.reg_read(arm.UC_ARM_REG_MSP), psp=uc.reg_read(arm.UC_ARM_REG_PSP),
                    xpsr=uc.reg_read(arm.UC_ARM_REG_XPSR), control=uc.reg_read(arm.UC_ARM_REG_CONTROL),
                    accesses=accesses)
    return snapshot


def expected(state, exception=0):
    return dict(r=list(state["r"]), lr=state["lr"], msp=state["msp"], psp=state["psp"],
                xpsr=state["xpsr"] | exception, control=state["control"], accesses=[])


def verify(elf, seeds, stock=None):
    assert Uc is not None, "Unicorn not installed; run with .venv/bin/python"
    if stock is not None:
        assert digest(stock) == STOCK_SHA256, "not the verified stock 1.3.9 image"
    table = vectors(elf, stock)
    symbols, results = elf.symbols, []

    def check(name, native, wanted, original=None):
        assert native == wanted, (name, "native", native, "expected", wanted)
        if original is not None:
            assert native == original, (name, "native", native, "stock", original)
        results.append(dict(name=name, status="pass", differential=original is not None))

    for number, state in enumerate(inputs(seeds)):
        native = run(elf, symbols["lumi_reset_handler"], symbols["lumi_application_start"] & ~1,
                     state, normalize={symbols["lumi_startup_entry"]: "entry"})
        wanted = expected(state)
        wanted["r"][0] = "entry"
        stack = "psp" if state["control"] & 2 else "msp"
        wanted[stack] -= 40
        saved = ["entry"] + state["r"][1:8] + [state["r"][11], state["lr"]]
        wanted["accesses"] = [(UC_MEM_WRITE, wanted[stack] + 4 * i, 4, value) for i, value in enumerate(saved)]
        original = run(elf, 0x080201C4, 0x0802021C, state, stock=stock,
                       normalize={0x08020219: "entry"}) if stock is not None else None
        check(f"reset_{number}", native, wanted, original)
        state = dict(state, control=0)  # Handler mode uses MSP; LR may still select PSP for r0.
        for exception, (name, oldstop) in FAULTS.items():
            newstop = symbols[f"lumi_{name}_stop"]
            native = run(elf, symbols[f"lumi_{name}_handler"], newstop & ~1, state, exception,
                         normalize={newstop: "fault_stop"}, spin=True)
            wanted = expected(state, exception)
            wanted["r"][:3] = [state["psp"] if state["lr"] & 4 else state["msp"], state["lr"], "fault_stop"]
            wanted["xpsr"] = (wanted["xpsr"] & ~0xC0000000) | (0 if state["lr"] & 4 else 0x40000000)
            original = run(elf, SYSTEM[exception][1], oldstop, state, exception, stock=stock,
                           normalize={oldstop | 1: "fault_stop"}, spin=True) if stock is not None else None
            check(f"{name}_{number}", native, wanted, original)

    state = next(inputs(0))
    for slot in (2, 4, 11, 12, 14, 16):
        name, old = SYSTEM[slot] if slot < 16 else ("lumi_default_handler", 0x08020216)
        new = symbols[name]
        native = run(elf, new, new & ~1, state, slot, spin=True)
        original = run(elf, old, old, state, slot, stock=stock, spin=True) if stock is not None else None
        check(name, native, expected(state, slot), original)
    for irq, target, oldtarget in ((56, "lumi_nordic_rearm_interrupt", 0x080294E8),
                                   (77, "lumi_usb_interrupt", 0x08022D5C), (69, None, RETURN)):
        state = dict(state, lr=RETURN | 1)
        native = run(elf, symbols[IRQS[irq][0]], symbols[target] & ~1 if target else RETURN, state, irq + 16)
        original = run(elf, IRQS[irq][1], oldtarget, state, irq + 16, stock=stock) if stock is not None else None
        check(f"irq_{irq}", native, expected(state, irq + 16), original)
    return dict(vector_table=table, cases=len(results), counts=dict(Counter(r["name"].split("_")[0] for r in results)),
                differential=stock is not None, stock_sha256=digest(stock) if stock is not None else None,
                fixture_sha256=digest(elf.data), results=results,
                limits=["Synthetic direct handler entry; no exception entry/return or NVIC model",
                        "Code addresses normalized; literal reads and PC excluded; no timing claim",
                        "Interrupt bodies and application continuation are test-only stops",
                        "No MMIO, device access, application image or update package"])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "build/startup-check")
    parser.add_argument("--stock", type=Path)
    parser.add_argument("--seeds", type=int, default=0, help="additional deterministic register/stack inputs")
    args = parser.parse_args()
    if args.seeds < 0:
        parser.error("--seeds must be nonnegative")
    elf = build(args.output)
    report = verify(elf, args.seeds, args.stock.read_bytes() if args.stock else None)
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{report['cases']}/{report['cases']} startup cases pass; 113 vector slots checked" +
          (" against stock" if args.stock else " (native only)"))
    print(f"Synthetic ELF sha256 {report['fixture_sha256']}; no device accessed; not firmware.")


if __name__ == "__main__":
    main()
