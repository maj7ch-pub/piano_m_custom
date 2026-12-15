"""Execute typed task adapters and the inherited-s16 shim in an ARM fixture.

Module bodies are scripted: this verifies dispatch, live scalar env views, the
void-callback refusal boundary and s16 capture. Not stock instruction parity,
integrated module effects, startup, exception delivery, preemption or timing.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn import arm_const as A

ROOT = Path(__file__).resolve().parents[1]
RETURN, RAM, RAM_SIZE = 0x11000000, 0x20000000, 0x20000


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def build(output):
    startup = load("tasks_elf", ROOT / "tools/test_startup.py")
    flags = load("tasks_flags", ROOT / "tools/build_key_engine.py").FLAGS
    compiler = shlex.split(os.environ.get("CLANG", "clang"))
    objects = []
    for source in ["src/lumi_tasks.c", "tests/test_lumi_tasks.c", "tools/arm_linkcheck.c"]:
        obj = output / (Path(source).stem + ".o")
        subprocess.run(compiler + flags + ["-DLUMI_TASKS_ARM_FIXTURE", "-I", str(ROOT / "include"),
                                           "-c", str(ROOT / source), "-o", str(obj)], check=True)
        objects.append(str(obj))
    elf = output / "tasks.fixture.elf"
    subprocess.run([os.environ.get("ZIG") or shutil.which("zig"), "ld.lld", "--gc-sections",
                    "--entry=main", "--undefined=fixture_binding", "-Ttext=0x10000000", "-o", str(elf)] + objects, check=True)
    return startup.Elf(elf)


class Machine:
    def __init__(self, elf):
        self.elf = elf
        uc = self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(A.UC_CPU_ARM_CORTEX_M4)
        spans = sorted((at & ~4095, (at + mem + 4095) & ~4095) for at, _, mem in elf.segments if mem)
        merged = []
        for start, end in spans:
            assert 0 < start < end <= RETURN, (hex(start), hex(end))
            if merged and start <= merged[-1][1]:
                merged[-1][1] = max(end, merged[-1][1])
            else:
                merged.append([start, end])
        for start, end in merged:
            uc.mem_map(start, end - start)
        for at, data, _ in elf.segments:
            uc.mem_write(at, data)
        uc.mem_map(RAM, RAM_SIZE)
        uc.mem_map(RETURN, 4096)
        uc.reg_write(A.UC_ARM_REG_C1_C0_2, 0xF00000)

    def put(self, name, value):
        self.uc.mem_write(self.elf.symbols[name], value.to_bytes(4, "little"))

    def word(self, name):
        return int.from_bytes(self.uc.mem_read(self.elf.symbols[name], 4), "little")

    def call(self, name, r0=0, s16=0x12345678):
        uc = self.uc
        uc.reg_write(A.UC_ARM_REG_R0, r0)
        uc.reg_write(A.UC_ARM_REG_S16, s16)
        uc.reg_write(A.UC_ARM_REG_SP, RAM + RAM_SIZE - 256)
        uc.reg_write(A.UC_ARM_REG_LR, RETURN | 1)
        uc.emu_start(self.elf.symbols[name] | 1, RETURN, count=20000)
        assert self.word("fixture_failures") == 0
        return uc.reg_read(A.UC_ARM_REG_PC) == RETURN


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    elf = build(args.output)
    results = []
    for s16 in [0, 1, 0x12345678, 0x80000000, 0xFFFFFFFF, 0x7F800001]:
        m = Machine(elf)
        m.put("expected_s16", s16)
        assert m.call("main", s16=s16) and m.word("calls") == 11
        results.append(dict(name=f"dispatch_s16_{s16:08x}", calls=m.word("calls")))
    m = Machine(elf)
    m.put("selected", 2)
    m.put("answer", 3)  # LUMI_KEYS_NUMERIC
    stops = []

    def code(uc, address, size, _):
        if address == elf.symbols["stop"] & ~1:
            stops.append(uc.reg_read(A.UC_ARM_REG_R0))

    m.uc.hook_add(UC_HOOK_CODE, code)
    assert not m.call("lumi_task_keys", m.word("fixture_binding"))
    assert stops == [3] and m.word("calls") == 1
    results.append(dict(name="returning_refusal_still_spins", stops=stops))
    report = dict(boundary=__doc__, cases=len(results), passed=len(results), results=results,
                  elf_sha256=hashlib.sha256(elf.data).hexdigest())
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{len(results)} ARM task checks passed; scripted module bodies, no device/image")


if __name__ == "__main__":
    main()
