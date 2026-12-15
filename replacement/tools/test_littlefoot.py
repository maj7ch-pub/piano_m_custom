"""Compare native mappings with selected functions read from an owner's app.

Requires an explicit .littlefoot source path. Reads it unchanged; compiles a
small, inspected subset as HOST C++ with stub APIs in a temporary directory.
This is a source-arithmetic comparison, NOT execution of the LittleFoot VM and
NOT proof of hardware, calibration, timing or complete app equivalence.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def function(source, name):
    match = re.search(r"\b(?:int|float|void)\s+" + name + r"\s*\([^)]*\)\s*\{", source)
    if match is None:
        raise ValueError(f"function not found: {name}")
    depth = 1
    end = match.end()
    while depth:
        if end == len(source):
            raise ValueError(f"unterminated function: {name}")
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start():end]


PRELUDE = r"""
#include "lumi_expression.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
template<class L, class H, class V> V clamp(L lo, H hi, V value) {
    return std::max(V(lo), std::min(V(hi), value));
}
int config[128];
int getLocalConfig(int id) { assert(id >= 0 && id < 128); return config[id]; }
bool configArmed, disableEventLoop;
bool currentModeHasPressureEnabled = true, currentModeHasPitchEnabled = true;
int keyOnNotes[24], channel[24], notePolyATGoal[24], notePitchBendGoal[24];
int inversePressureRange_lshift20, inversePitchBendRange_lshift17;
int getMillisecondCounter() { return 0; }
int getNote(int) { return 60; }
bool keyIsPitchBender(int) { return true; }
void sendAftertouch(int, int, int) {}
void sendPitchBend(int, int) {}
void noteEventLoop(int, int, int) {}
"""

MAIN = r"""
int main() {
    lumi_expression_config cfg = {1,127,1,127,0,8192,10,10,16};
    lumi_expression native;
    unsigned long comparisons = 0;
    for (int lo = 0; lo < 127; ++lo) for (int hi = lo+1; hi <= 127; ++hi) {
        cfg.velocity_min = lo; cfg.velocity_max = hi;
        assert(lumi_expression_init(&native, &cfg));
        config[configItemId_user_minVel] = lo;
        config[configItemId_user_maxVel] = hi;
        for (int v = 0; v <= 127; ++v) {
            assert(lumi_expression_velocity(&native, v) == scaleFunc127(v));
            ++comparisons;
        }
    }
    for (int setting = 1; setting <= 24; ++setting) {
        cfg.pressure_throttle = cfg.bend_throttle = setting;
        assert(lumi_expression_init(&native, &cfg));
        int pressure_rate = clamp(1, 127<<8, int(float(127<<8) / logScale23to1000(setting-1)));
        assert(native.pressure_rate_q8 == unsigned(pressure_rate));
        // Setting 1's script float->int conversion exceeds INT32_MAX for bend.
        // Its behaviour is not established; test the safe settings only below.
        if (setting != 1) {
            int bend_rate = clamp(1, 8192<<8, int(float(8192<<8) / logScale23to10000(setting-1)));
            assert(native.bend_rate_q8 == unsigned(bend_rate));
        }
        comparisons += setting == 1 ? 1 : 2;
    }
    keyOnNotes[0] = 60;
    // These ranges keep the script's 32-bit products defined. Narrow-range
    // safety is tested separately against intended maths in test_lumi_processing.
    for (int lo : {0, 1, 35, 100}) {
        cfg.pressure_min = lo; cfg.pressure_max = 127;
        assert(lumi_expression_init(&native, &cfg));
        config[configItemId_user_minPress] = lo;
        inversePressureRange_lshift20 = (1<<20) / (127-lo);
        for (int z = 0; z <= 127; ++z) {
            keyPress(0,z,0);
            assert(lumi_expression_pressure(&native,z) == notePolyATGoal[0]);
            ++comparisons;
        }
    }
    for (int range : {1,16,96}) for (int lo : {0,100,4096}) {
        cfg.pitch_range = range; cfg.bend_min = lo; cfg.bend_max = 8192;
        assert(lumi_expression_init(&native, &cfg));
        config[configItemId_pitchBendRange] = range;
        config[configItemId_user_minPBend] = lo;
        inversePitchBendRange_lshift17 = (1<<17)/(8192-lo);
        for (int p = 0; p <= 16383; ++p) {
            keyMove(0,p,0);
            assert(lumi_expression_bend(&native,p) == notePitchBendGoal[0]);
            ++comparisons;
        }
    }
    std::printf("%lu app-source arithmetic comparisons passed (not a VM/hardware test).\n", comparisons);
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    original = args.source.read_bytes()
    source = re.sub(r"/\*.*?\*/|//[^\n]*", "", original.decode(), flags=re.S)
    constants = "\n".join(re.findall(r"^const int [^;\n]+;", source, flags=re.M))
    selected = "\n".join(function(source, name) for name in
                         ("scaleFunc127", "logScale23to1000", "logScale23to10000", "keyPress", "keyMove"))
    approved = Path(tempfile.gettempdir()) / "opencode"
    temp_root = str(approved) if approved.is_dir() else None
    with tempfile.TemporaryDirectory(prefix="roli-app-parity-", dir=temp_root) as directory:
        directory = Path(directory)
        cpp = directory / "reference.cpp"
        cpp.write_text(PRELUDE + constants + "\n" + selected + MAIN)
        obj = directory / "native.o"
        exe = directory / "compare"
        flags = ["-O2", "-ffp-contract=off", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                 "-I", str(root / "include")]
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + flags + ["-std=c11", "-c",
                       str(root / "src/lumi_expression.c"), "-o", str(obj)], check=True)
        subprocess.run(shlex.split(os.environ.get("CXX", "c++")) + flags + ["-std=c++17",
                       "-Wno-unused-value", str(cpp), str(obj), "-o", str(exe)], check=True)
        print(f"Reference sha256 {hashlib.sha256(original).hexdigest()}", flush=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
