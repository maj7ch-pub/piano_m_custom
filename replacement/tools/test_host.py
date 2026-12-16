"""Build/run original portable C tests, with no vendor image or device access."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

TESTS = {
    "test_lumi_f32": [],
    "test_lumi_link": ["src/lumi_link.c"],
    "test_lumi_control": ["src/lumi_link.c", "src/lumi_ring.c", "src/lumi_control.c"],
    "test_lumi_processing": ["src/lumi_sensor.c", "src/lumi_expression.c", "src/lumi_velocity.c"],
    "test_lumi_keys": ["src/lumi_keys.c", "src/lumi_stock_velocity.c",
                       "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_store": ["src/lumi_store.c", "src/lumi_keys.c", "src/lumi_stock_velocity.c",
                        "src/lumi_sensor.c", "src/lumi_velocity.c", "src/lumi_chord.c",
                        "src/lumi_config.c", "src/lumi_topology.c", "src/lumi_packet.c", "src/lumi_midi_out.c", "src/lumi_queue.c"],
    "test_lumi_chord": ["src/lumi_chord.c"],
    "test_lumi_queue": ["src/lumi_queue.c"],
    "test_lumi_midi_out": ["src/lumi_midi_out.c", "src/lumi_queue.c", "src/lumi_chord.c"],
    "test_lumi_config": ["src/lumi_config.c", "src/lumi_topology.c", "src/lumi_packet.c", "src/lumi_midi_out.c", "src/lumi_queue.c",
                         "src/lumi_chord.c", "src/lumi_store.c", "src/lumi_keys.c", "src/lumi_stock_velocity.c",
                         "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_clock": ["src/lumi_clock.c", "src/lumi_config.c", "src/lumi_topology.c", "src/lumi_packet.c", "src/lumi_midi_out.c",
                        "src/lumi_queue.c", "src/lumi_chord.c", "src/lumi_store.c", "src/lumi_keys.c",
                        "src/lumi_stock_velocity.c", "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_topology": ["src/lumi_topology.c"],
    "test_lumi_midi_in": ["src/lumi_midi_in.c", "src/lumi_topology.c", "src/lumi_clock.c", "src/lumi_config.c",
                          "src/lumi_packet.c", "src/lumi_midi_out.c", "src/lumi_queue.c", "src/lumi_chord.c",
                          "src/lumi_store.c", "src/lumi_keys.c", "src/lumi_stock_velocity.c",
                          "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_sched": ["src/lumi_sched.c"],
    "test_lumi_scan": ["src/lumi_scan.c"],
    "test_lumi_consumer": ["src/lumi_consumer.c", "src/lumi_scan.c", "src/lumi_topology.c", "src/lumi_config.c",
                           "src/lumi_packet.c", "src/lumi_midi_out.c", "src/lumi_queue.c", "src/lumi_chord.c",
                           "src/lumi_store.c", "src/lumi_keys.c", "src/lumi_stock_velocity.c",
                           "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_service": ["src/lumi_service.c", "src/lumi_clock.c", "src/lumi_config.c", "src/lumi_topology.c", "src/lumi_packet.c",
                          "src/lumi_midi_out.c", "src/lumi_queue.c", "src/lumi_chord.c", "src/lumi_store.c",
                          "src/lumi_keys.c", "src/lumi_stock_velocity.c", "src/lumi_sensor.c", "src/lumi_velocity.c"],
    "test_lumi_periodic": ["src/lumi_periodic.c", "src/lumi_queue.c"],
    "test_lumi_usb": ["src/lumi_usb.c", "src/lumi_queue.c"],
    "test_lumi_leds": ["src/lumi_leds.c"],
    "test_lumi_lighting": ["src/lumi_lighting.c", "src/lumi_config_shared.c", "src/lumi_queue_shared.c", "src/lumi_leds.c", "src/lumi_config.c", "src/lumi_topology.c", "src/lumi_packet.c",
                           "src/lumi_midi_out.c", "src/lumi_queue.c", "src/lumi_chord.c", "src/lumi_store.c",
                           "src/lumi_keys.c", "src/lumi_stock_velocity.c", "src/lumi_sensor.c",
                           "src/lumi_velocity.c"],
    "test_lumi_buttons": ["src/lumi_buttons.c"],
    "test_lumi_nordic": ["src/lumi_nordic.c", "src/lumi_queue.c"],
    "test_lumi_boot": ["src/lumi_boot.c", "src/lumi_sched.c"],
    "test_lumi_application": ["src/lumi_application.c"],
    "test_lumi_tasks": ["src/lumi_tasks.c"],
    "test_lumi_construct": ["src/lumi_construct.c"],
    "test_lumi_construct_native": ["src/lumi_construct_native.c", "src/lumi_construct.c", "src/lumi_store.c",
                                    "src/lumi_config.c", "src/lumi_topology.c", "src/lumi_keys.c", "src/lumi_stock_velocity.c",
                                    "src/lumi_sensor.c", "src/lumi_velocity.c", "src/lumi_chord.c",
                                     "src/lumi_packet.c", "src/lumi_midi_out.c", "src/lumi_queue.c"],
    "test_lumi_vm_shared": ["src/lumi_vm_shared.c", "src/lumi_vm_program_shared.c", "src/lumi_queue_shared.c", "src/lumi_queue.c"],
}
TESTS["test_lumi_shared_ui"] = TESTS["test_lumi_lighting"]
TESTS["test_lumi_key_report"] = list(TESTS["test_lumi_keys"])
TESTS["test_lumi_frame"] = list(dict.fromkeys(TESTS["test_lumi_consumer"] + TESTS["test_lumi_midi_in"] + [
    "src/lumi_frame.c", "src/lumi_vm.c", "src/lumi_vm_natives.c", "src/lumi_vm_packet.c",
    "src/lumi_native.c", "src/lumi_custom.c", "src/lumi_queue_shared.c", "src/lumi_tasks.c", "src/lumi_service.c", "src/lumi_periodic.c",
    "src/lumi_lighting.c", "src/lumi_leds.c", "src/lumi_usb.c", "src/lumi_config_shared.c"]))
TESTS["test_lumi_live"] = TESTS["test_lumi_frame"] + ["src/lumi_live.c", "src/lumi_buttons.c"]
TESTS["test_lumi_live_shared"] = TESTS["test_lumi_frame"] + ["tests/lumi_live_device_view.c", "src/lumi_buttons.c"]
# The test includes src/lumi_construct_map.c itself, for its tables.
TESTS["test_lumi_construct_map"] = list(TESTS["test_lumi_frame"])
# The test includes src/lumi_vm.c itself, for its static load().
TESTS["test_lumi_vm_load"] = [source for source in TESTS["test_lumi_frame"] if source != "src/lumi_vm.c"]
TESTS["test_lumi_construct_shared"] = list(dict.fromkeys(TESTS["test_lumi_lighting"] + [
    "src/lumi_construct_shared.c", "src/lumi_construct_native.c", "src/lumi_construct.c",
    "src/lumi_store_shared.c", "src/lumi_vm_loader_shared.c", "src/lumi_vm_shared.c"]))
# The fixes of stock's bugs (include/lumi_fix.h, docs/FIXES.md): every tests/test_fix_*.c is
# built with the fixes on, against the live application's sources. All other tests keep them off.
FIX_TESTS = sorted(p.stem for p in (Path(__file__).resolve().parents[1] / "tests").glob("test_fix_*.c"))
for name in FIX_TESTS:
    TESTS[name] = list(TESTS["test_lumi_live"])
    if "src/lumi_nordic.c" not in TESTS[name]:
        TESTS[name].append("src/lumi_nordic.c")  # the link: not in the live test's list
# A fix test's own switches, on top of LUMI_FIXES: c2.2.0's native program has its own build.
FIX_FLAGS = {"test_fix_native": ["-DLUMI_FIX_NATIVE=1"]}
# A fix test built once more with some switches off: (test, its name, the flags).
FIX_VARIANTS = [("test_fix_velocity", "test_fix_velocity_v2_1", ["-DLUMI_FIX_V11=0"]),
                ("test_fix_velocity", "test_fix_velocity_v2_2", ["-DLUMI_FIX_V13=0"]),
                ("test_fix_velocity", "test_fix_velocity_v2_3", ["-DLUMI_FIX_V12=1"]),
                ("test_fix_velocity", "test_fix_velocity_v2_4", ["-DLUMI_FIX_V14=0"]),
                ("test_fix_native", "test_fix_native_unfixed", ["-DLUMI_FIX_NATIVE=1", "-DLUMI_NATIVE_SCRIPT_FIXES=0"]),
                ("test_fix_native", "test_fix_native_vm_rate", ["-DLUMI_FIX_NATIVE=1", "-DLUMI_NATIVE_FRAME_RATE=0"])]
for test, name, _ in FIX_VARIANTS:
    TESTS[name] = TESTS[test]
for sources in TESTS.values():
    if "src/lumi_keys.c" in sources and "src/lumi_stock_transform.c" not in sources:
        sources.append("src/lumi_stock_transform.c")
    if "src/lumi_keys.c" in sources and "src/lumi_packet.c" not in sources:
        sources.append("src/lumi_packet.c")
PORTABLE = ["src/lumi_link.c", "src/lumi_ring.c", "src/lumi_queue.c", "src/lumi_control.c",
            "src/lumi_sensor.c", "src/lumi_expression.c", "src/lumi_velocity.c",
            "src/lumi_stock_velocity.c", "src/lumi_stock_transform.c", "src/lumi_keys.c", "src/lumi_store.c", "src/lumi_chord.c",
            "src/lumi_midi_out.c", "src/lumi_packet.c", "src/lumi_config.c", "src/lumi_clock.c",
            "src/lumi_topology.c", "src/lumi_midi_in.c", "src/lumi_vm.c", "src/lumi_vm_natives.c",
            "src/lumi_vm_packet.c", "src/lumi_native.c", "src/lumi_custom.c", "src/lumi_sched.c", "src/lumi_scan.c", "src/lumi_consumer.c",
            "src/lumi_service.c", "src/lumi_periodic.c", "src/lumi_usb.c", "src/lumi_leds.c",
            "src/lumi_lighting.c", "src/lumi_buttons.c", "src/lumi_nordic.c", "src/lumi_boot.c",
              "src/lumi_construct.c", "src/lumi_construct_native.c", "src/lumi_config_shared.c",
               "src/lumi_vm_shared.c", "src/lumi_queue_shared.c", "src/lumi_vm_program_shared.c",
                "src/lumi_store_shared.c", "src/lumi_vm_loader_shared.c", "src/lumi_construct_shared.c",
                  "src/lumi_application.c", "src/lumi_frame.c", "src/lumi_tasks.c", "src/lumi_live.c",
                   "src/lumi_construct_map.c"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true",
                        help="also run every test under ASan/UBSan (the plain build still runs: sanitizer "
                             "codegen hid a clang -O2 vectorizer stack overwrite in lumi_store.c)")
    parser.add_argument("--sanitize-undefined", action="store_true",
                        help="as --sanitize, but UBSan only: Homebrew LLVM 20.1.7's ASan runtime hangs "
                             "before main on Darwin 27.2")
    parser.add_argument("--arm-object", action="store_true",
                        help="also cross-compile the portable modules to ARM Cortex-M4 objects with clang")
    parser.add_argument("--test", action="append", choices=sorted(TESTS),
                        help="run only this named test (repeatable); default: all")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    compiler = shlex.split(os.environ.get("CC", "cc"))
    temp_root = os.environ.get("TMPDIR")
    approved = Path(tempfile.gettempdir()) / "opencode"
    if approved.is_dir():
        temp_root = str(approved)
    with tempfile.TemporaryDirectory(prefix="roli-c-tests-", dir=temp_root) as directory:
        variants = [[]] + ([["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]] if args.sanitize else [])
        variants += [["-fsanitize=undefined", "-fno-omit-frame-pointer"]] if args.sanitize_undefined else []
        for flags in variants:
            if flags:
                print("under ASan/UBSan:" if "-fsanitize=address,undefined" in flags else "under UBSan:",
                      flush=True)
            for name, sources in TESTS.items():
                if args.test and name not in args.test:
                    continue
                executable = Path(directory) / name
                command = compiler + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O2",
                                      "-ffp-contract=off"] + flags
                variant = next((v for v in FIX_VARIANTS if v[1] == name), None)
                command += ["-DLUMI_FIXES"] + (variant[2] if variant else FIX_FLAGS.get(name, [])) \
                    if name in FIX_TESTS or variant else []
                command += ["-I", str(root / "include")] + [str(root / source) for source in sources]
                command += [str(root / "tests" / ((variant[0] if variant else name) + ".c")), "-lm", "-o", str(executable)]
                subprocess.run(command, check=True)
                # A hang is a failure, not a wait: the whole sanitized suite takes minutes.
                subprocess.run([str(executable)], check=True, timeout=900)
        if args.arm_object:
            for source in PORTABLE:
                obj = Path(directory) / (Path(source).stem + ".arm.o")
                subprocess.run(["clang", "--target=arm-none-eabi", "-mcpu=cortex-m4", "-mthumb",
                                "-ffreestanding", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
                                "-ffp-contract=off",
                                "-I", str(root / "include"), "-c", str(root / source),
                                "-o", str(obj)], check=True)
                header = obj.read_bytes()[:20]
                if header[:6] != b"\x7fELF\x01\x01" or int.from_bytes(header[18:20], "little") != 40:
                    raise RuntimeError("cross-compiler did not emit little-endian ELF32 ARM")
            print("Cortex-M4 Thumb objects compiled and ELF machine checked (not linked/flashed).")


if __name__ == "__main__":
    main()
