#!/usr/bin/env python3
"""Build the QOT-MIR thin runtime bridge static library (qotc/runtime/libqotmir_rt.a).

The bridge (qotc/runtime/qotmir_rt.cpp) exposes a C ABI over the existing
qotrt_* semantics so both the MIR interpreter (inside qotc.exe) and QBE
generated executables call exactly the same runtime functions.
"""
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
QOTC = os.path.dirname(HERE)
ROOT = os.path.dirname(QOTC)
GEN = os.path.join(QOTC, "tools", "gen_mir_builtins.py")
SRCS = [os.path.join(QOTC, "runtime", "qotmir_rt.cpp"),
        os.path.join(QOTC, "runtime", "qotmir_heap.cpp"),
        os.path.join(QOTC, "runtime", "qotmir_builtins_gen.cpp")]
HDRS = [os.path.join(QOTC, "include", "qot", "mir_rt.h"),
        os.path.join(QOTC, "include", "qot", "mir_heap.h"),
        os.path.join(QOTC, "src", "builtins_gen.cpp")]
OBJS = [os.path.join(QOTC, "runtime", os.path.splitext(os.path.basename(s))[0] + ".o")
        for s in SRCS]
LIB = os.path.join(QOTC, "runtime", "libqotmir_rt.a")
STAMP = os.path.join(QOTC, "runtime", "qotmir_rt.stamp")
CXX = os.environ.get("CXX", "g++")


def digest():
    h = hashlib.sha256()
    h.update(CXX.encode("utf-8"))
    with open(GEN, "rb") as f:
        h.update(f.read())
    for p in SRCS + HDRS:
        with open(p, "rb") as f:
            h.update(f.read())
    return h.hexdigest()


def find_ar(gxx):
    d = os.path.dirname(gxx)
    for name in ("ar.exe", "ar"):
        cand = os.path.join(d, name)
        if os.path.exists(cand):
            return cand
    return shutil.which("ar") or "ar"


def main():
    want = digest()
    if os.path.exists(LIB) and os.path.exists(STAMP):
        if open(STAMP, encoding="utf-8").read().strip() == want:
            return 0
    gxx = shutil.which(CXX) or CXX
    p = subprocess.run([sys.executable, GEN], capture_output=True, text=True, errors="replace")
    if p.returncode != 0:
        sys.stderr.write("gen_mir_builtins failed:\n%s\n%s\n" % (p.stdout, p.stderr))
        return 1
    for src, obj in zip(SRCS, OBJS):
        cmd = [gxx, "-std=c++17", "-O2", "-Wall", "-Wextra",
               "-I" + os.path.join(QOTC, "include"), "-c", src, "-o", obj]
        p = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        if p.returncode != 0:
            sys.stderr.write("qotmir_rt compile failed:\n%s\n%s\n" % (p.stdout, p.stderr))
            return 1
    if os.path.exists(LIB):
        os.remove(LIB)
    p = subprocess.run([find_ar(gxx), "rcs", LIB] + OBJS, capture_output=True, text=True)
    if p.returncode != 0:
        sys.stderr.write("qotmir_rt ar failed:\n%s\n%s\n" % (p.stdout, p.stderr))
        return 1
    with open(STAMP, "w", encoding="utf-8", newline="\n") as f:
        f.write(want + "\n")
    print("[OK] %s" % os.path.relpath(LIB, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
