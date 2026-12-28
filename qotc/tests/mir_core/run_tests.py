#!/usr/bin/env python3
"""Build and run QOT-MIR foundation unit tests.

Checks:
  1. qotc/tools/gen_qot_ops.py --check (generated ops files match ops.def)
  2. compile test_mir_core with -Wall -Wextra against the new qotc sources
  3. run all test cases
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc")
BUILD = os.path.join(HERE, "build")
CXX = os.environ.get("CXX", "g++")

SOURCES = [
    "src/ops_gen.cpp",
    "src/ty.cpp",
    "src/mir.cpp",
    "src/verify.cpp",
    "src/diag.cpp",
    "src/pass_manager.cpp",
    "src/native_types.cpp",
    "tests/mir_core/test_mir_core.cpp",
]


def main():
    os.makedirs(BUILD, exist_ok=True)
    p = subprocess.run([sys.executable, os.path.join(QOTC, "tools", "gen_qot_ops.py"), "--check"])
    if p.returncode != 0:
        return p.returncode
    exe = os.path.join(BUILD, "test_mir_core.exe")
    cmd = [CXX, "-std=c++17", "-O2", "-Wall", "-Wextra",
           "-I" + os.path.join(QOTC, "include"), "-I" + ROOT]
    cmd += [os.path.join(QOTC, s) for s in SOURCES]
    cmd += ["-o", exe]
    p = subprocess.run(cmd)
    if p.returncode != 0:
        print("compile failed")
        return p.returncode
    p = subprocess.run([exe])
    return p.returncode


if __name__ == "__main__":
    sys.exit(main())
