#!/usr/bin/env python3
"""QOT-MIR managed heap (real RC + intrusive generational cycle GC) tests."""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc")
BUILD = os.path.join(QOTC, "tests", "mir_heap", "build")
CXX = os.environ.get("CXX", "g++")


def main():
    os.makedirs(BUILD, exist_ok=True)
    exe = os.path.join(BUILD, "test_mir_heap.exe")
    cmd = [CXX, "-std=c++17", "-O2", "-w",
           "-I" + os.path.join(QOTC, "include"), "-I" + ROOT,
           os.path.join(HERE, "test_mir_heap.cpp"),
           os.path.join(QOTC, "runtime", "libqotmir_rt.a"),
           os.path.join(QOTC, "runtime", "qotrt.lib"),
           "-lpsapi", "-lws2_32", "-lsecur32", "-lcrypt32", "-o", exe]
    p = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if p.returncode != 0:
        print("FAIL compile:\n%s\n%s" % (p.stdout, p.stderr))
        return 1
    p = subprocess.run([exe], capture_output=True, text=True, errors="replace")
    print(p.stdout.strip())
    if p.stderr:
        print(p.stderr.strip())
    return 0 if p.returncode == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
