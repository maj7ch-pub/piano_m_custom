"""Real typed-module service and frame connections at synthetic ARM addresses.

Executes task 3, USB phase B/input, Nordic parsing, VM queue/disabled-program
leave, a key frame, real packet/button/UI/save callbacks and per-use route
sampling on common typed state. Save covers driver blackout, DMA-completion
calls into the real IRQ body, synchronous drain, program-before-Block-Config
saving, changed slot/settings during drain, and the final Nordic reply. The
flash/register models, DMA completion and boot state are synthetic seams; no
real IRQ delivery or physical store is exercised. Not stock differential
execution, constructor/address mapping, preemption or timing. Tick is sampled
at adapter dispatch; like stock's, the save reads no tick after its drain.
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

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    tasks = load("live_task_machine", ROOT / "tools/test_tasks.py")
    startup = load("live_elf", ROOT / "tools/test_startup.py")
    tests = load("live_sources", ROOT / "tools/test_host.py")
    flags = load("live_flags", ROOT / "tools/build_key_engine.py").FLAGS
    compiler = shlex.split(os.environ.get("CLANG", "clang"))
    sources = tests.TESTS["test_lumi_live"] + ["tests/test_lumi_live.c", "tools/arm_linkcheck.c"]
    objects = []
    for source in sources:
        obj = args.output / (Path(source).stem + ".o")
        subprocess.run(compiler + flags + ["-DLUMI_LIVE_ARM_FIXTURE", "-I", str(ROOT / "include"),
                                           "-c", str(ROOT / source), "-o", str(obj)], check=True)
        objects.append(str(obj))
    path = args.output / "live.fixture.elf"
    probes = ["packet", "button", "save", "ui"]
    roots = ["--undefined=fixture_" + name + "_refusal" for name in probes]
    roots += ["--undefined=fixture_refusal_effects"]
    subprocess.run([os.environ.get("ZIG") or shutil.which("zig"), "ld.lld", "--gc-sections"] + roots + [
                    "--entry=main", "-Ttext=0x10000000", "-o", str(path)] + objects, check=True)
    machine = tasks.Machine(startup.Elf(path))
    # Real module bodies take more instructions than the scripted task fixture.
    uc = machine.uc
    from unicorn import arm_const as A
    uc.reg_write(A.UC_ARM_REG_SP, tasks.RAM + tasks.RAM_SIZE - 256)
    uc.reg_write(A.UC_ARM_REG_LR, tasks.RETURN | 1)
    uc.emu_start(machine.elf.symbols["main"] | 1, tasks.RETURN, count=5000000)
    assert uc.reg_read(A.UC_ARM_REG_PC) == tasks.RETURN, "fixture did not return"
    assert machine.word("fixture_failures") == 0, machine.word("fixture_failures")
    refusals = []
    for name, status in zip(probes, [1, 2, 1, 1]):
        # 1 INVALID, 2 UNSUPPORTED; a returning stop must not return to the
        # parser, queue a success reply, or consume its trailing note.
        uc.reg_write(A.UC_ARM_REG_SP, tasks.RAM + tasks.RAM_SIZE - 256)
        uc.reg_write(A.UC_ARM_REG_LR, tasks.RETURN | 1)
        uc.emu_start(machine.elf.symbols["fixture_" + name + "_refusal"] | 1, tasks.RETURN, count=1000000)
        assert uc.reg_read(A.UC_ARM_REG_PC) != tasks.RETURN, name
        assert machine.word("fixture_stop_calls") == 1, name
        assert machine.word("fixture_stop_status") == status & 0xFFFFFFFF, name
        assert machine.word("fixture_continued") == 0, name
        assert machine.word("fixture_failures") == 0, name
        machine.call("fixture_refusal_effects")
        effects = uc.reg_read(A.UC_ARM_REG_R0)
        assert effects & 0xFFFF == 0, (name, effects)  # no reply/output
        if name == "save":
            assert effects & 0x10000, effects  # saving flag was already made
        if name == "button":
            assert effects >> 24 == 4, effects  # trailing message unconsumed
        refusals.append(dict(name=name, status=status, terminal_with_returning_stop=True, effects=effects))
    report = dict(boundary=__doc__, cases=13, passed=13, fixture_failures=0, refusals=refusals,
                  compiler=dict(command=compiler, version=subprocess.check_output(compiler + ["--version"], text=True)),
                  elf_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                  source_sha256={source: hashlib.sha256((ROOT / source).read_bytes()).hexdigest() for source in sources})
    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    print("13 real-module ARM connection/refusal groups passed; synthetic boot/registers, no device/image")


if __name__ == "__main__":
    main()
