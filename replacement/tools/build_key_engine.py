"""Build the native key engine as a Cortex-M4F library and freestanding link check.

Files only; uses existing clang/zig, installs nothing. Hard-float ABI is explicit.
The link-check ELF is placed at SYNTHETIC address 0x10000000, has no vector table
or board startup, and is NOT firmware. No raw image/package is produced. Do not
combine this hard-float library with M1's soft-float objects without a deliberate
ABI/startup change. The engine still has limited logical-note coverage.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

SOURCES = ["src/lumi_keys.c", "src/lumi_stock_velocity.c", "src/lumi_stock_transform.c", "src/lumi_sensor.c", "src/lumi_velocity.c",
           "src/lumi_store.c", "src/lumi_chord.c", "src/lumi_queue.c", "src/lumi_midi_out.c",
           "src/lumi_packet.c", "src/lumi_config.c", "src/lumi_clock.c", "src/lumi_topology.c",
           "src/lumi_midi_in.c", "src/lumi_vm.c", "src/lumi_vm_natives.c", "src/lumi_vm_packet.c",
           "src/lumi_native.c", "src/lumi_custom.c", "src/lumi_sched.c", "src/lumi_scan.c", "src/lumi_consumer.c", "src/lumi_service.c",
           "src/lumi_periodic.c", "src/lumi_usb.c", "src/lumi_leds.c", "src/lumi_lighting.c",
           "src/lumi_buttons.c", "src/lumi_nordic.c", "src/lumi_boot.c", "src/lumi_construct.c",
            "src/lumi_construct_native.c", "src/lumi_config_shared.c", "src/lumi_vm_shared.c", "src/lumi_queue_shared.c",
             "src/lumi_vm_program_shared.c", "src/lumi_store_shared.c", "src/lumi_vm_loader_shared.c",
               "src/lumi_construct_shared.c", "src/lumi_frame.c", "src/lumi_application.c", "src/lumi_tasks.c", "src/lumi_live.c"]
FLAGS = ["--target=thumbv7em-none-eabi", "-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16",
         "-mfloat-abi=hard", "-std=c11", "-ffreestanding", "-fno-common", "-ffp-contract=off",
         "-ffunction-sections", "-fdata-sections", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O2", "-g"]


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=root / "build/key-engine")
    args = parser.parse_args()
    clang = shlex.split(os.environ.get("CLANG", "clang"))
    zig = os.environ.get("ZIG") or shutil.which("zig")
    if zig is None:
        parser.error("zig not found; set ZIG to an existing executable")
    objects = args.output / "obj"
    objects.mkdir(parents=True, exist_ok=True)
    built = []
    for source in SOURCES + ["tools/arm_linkcheck.c"]:
        obj = objects / (Path(source).stem + ".o")
        subprocess.run(clang + FLAGS + ["-I", str(root / "include"), "-c", str(root / source),
                                       "-o", str(obj)], check=True)
        built.append(str(obj))
    archive = args.output / "liblumi_keys.a"
    subprocess.run([zig, "ar", "rcs", str(archive)] + built[:-1], check=True)
    elf = args.output / "key_engine.linkcheck.elf"
    subprocess.run([zig, "ld.lld", "-Ttext=0x10000000", "--entry=lumi_keys_step", "--gc-sections",
                    "--undefined=lumi_keys_init", "--undefined=lumi_keys_config_defaults",
                    "--undefined=lumi_sensor_reference", "--undefined=lumi_velocity_measure",
                    "--undefined=lumi_store_init", "--undefined=lumi_store_boot_erase",
                    "--undefined=lumi_store_load_block", "--undefined=lumi_store_save_block",
                    "--undefined=lumi_store_save_program", "--undefined=lumi_store_delete_all",
                    "--undefined=lumi_store_keys_config", "--undefined=lumi_store_chord_config",
                    "--undefined=lumi_chord_note",
                    "--undefined=lumi_chord_init", "--undefined=lumi_chord_slide",
                    "--undefined=lumi_midi_out_init", "--undefined=lumi_midi_out_config_defaults",
                    "--undefined=lumi_midi_out_send", "--undefined=lumi_midi_out_send_two",
                    "--undefined=lumi_midi_out_control", "--undefined=lumi_midi_out_poly_pressure",
                    "--undefined=lumi_midi_out_pitch_bend", "--undefined=lumi_midi_out_raw",
                    "--undefined=lumi_midi_out_route", "--undefined=lumi_midi_out_reset_channel",
                    "--undefined=lumi_config_init", "--undefined=lumi_config_set",
                    "--undefined=lumi_config_changed", "--undefined=lumi_config_set_range",
                    "--undefined=lumi_config_mode", "--undefined=lumi_config_announce",
                    "--undefined=lumi_config_notify", "--undefined=lumi_config_broadcast",
                    "--undefined=lumi_config_table_clear_flags", "--undefined=lumi_config_table_flags",
                    "--undefined=lumi_clock_init", "--undefined=lumi_clock_tick", "--undefined=lumi_clock_pulse",
                    "--undefined=lumi_clock_ms", "--undefined=lumi_clock_tempo", "--undefined=lumi_clock_message",
                    "--undefined=lumi_topology_init", "--undefined=lumi_topology_message",
                    "--undefined=lumi_topology_find", "--undefined=lumi_topology_present",
                    "--undefined=lumi_midi_in_init", "--undefined=lumi_midi_in_nordic",
                    "--undefined=lumi_midi_in_usb", "--undefined=lumi_midi_in_route",
                    "--undefined=lumi_vm_init", "--undefined=lumi_vm_hash", "--undefined=lumi_vm_queue",
                    "--undefined=lumi_vm_events", "--undefined=lumi_vm_task", "--undefined=lumi_vm_reset",
                    "--undefined=lumi_vm_load", "--undefined=lumi_vm_save", "--undefined=lumi_vm_packet",
                    f"-Map={args.output / 'key_engine.map'}", "-o", str(elf)] + built, check=True)
    data = elf.read_bytes()
    if data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 40:
        raise SystemExit("not a little-endian ELF32 ARM link")
    entry = struct.unpack_from("<I", data, 24)[0]
    flags = struct.unpack_from("<I", data, 36)[0]
    if not (entry & 1 and 0x10000000 <= entry < 0x10010000 and flags & 0x400):
        raise SystemExit("entry or hard-float ABI check failed")
    print(f"Library: {archive}")
    print(f"Link check: {elf}, Thumb entry {entry:#x}, hard-float ABI")
    print(f"ELF sha256 {hashlib.sha256(data).hexdigest()}")
    print("No unresolved link symbols. NOT FIRMWARE: no vectors/startup, synthetic load address;")
    print("not packaged, sent, installed or run on a device. M1 is unchanged.")


if __name__ == "__main__":
    main()
