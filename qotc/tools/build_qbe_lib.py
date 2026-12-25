#!/usr/bin/env python3
"""Build the vendored QBE 1.3 library (qotc/runtime/libqbe.a), incrementally.

The static library contains every QBE target (amd64 sysv/apple/win, arm64,
rv64) plus the QOT library-mode patch (qbe_lib.c / qbe_memio.c).  It is linked
into qotc.exe so the compiler embeds QBE in-process (no external tool).

Stamp is a content hash of all QBE sources/headers, so touching or editing a
source triggers a rebuild without relying on mtimes.
"""
import hashlib
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
QOTC = os.path.dirname(HERE)
ROOT = os.path.dirname(QOTC)
QBE = os.path.join(QOTC, "third_party", "qbe")
RUNTIME = os.path.join(QOTC, "runtime")
OBJDIR = os.path.join(RUNTIME, "qbe_obj")
LIB = os.path.join(RUNTIME, "libqbe.a")
STAMP = os.path.join(RUNTIME, "libqbe.stamp")
CC = os.environ.get("CC", "gcc")
AR = os.environ.get("AR", "ar")

SOURCES = [
    "util.c", "parse.c", "abi.c", "cfg.c", "mem.c", "ssa.c", "alias.c",
    "load.c", "copy.c", "fold.c", "gvn.c", "gcm.c", "simpl.c", "ifopt.c",
    "live.c", "spill.c", "rega.c", "emit.c", "qbe_lib.c", "qbe_memio.c",
    "amd64/targ.c", "amd64/sysv.c", "amd64/isel.c", "amd64/emit.c",
    "amd64/winabi.c",
    "arm64/targ.c", "arm64/abi.c", "arm64/isel.c", "arm64/emit.c",
    "rv64/targ.c", "rv64/abi.c", "rv64/isel.c", "rv64/emit.c",
]


def source_fingerprint():
    h = hashlib.sha256()
    for dirpath, dirnames, filenames in os.walk(QBE):
        dirnames[:] = sorted(d for d in dirnames if d not in ("test", "patches", "obj"))
        for fn in sorted(filenames):
            if not (fn.endswith(".c") or fn.endswith(".h")):
                continue
            p = os.path.join(dirpath, fn)
            rel = os.path.relpath(p, QBE).replace("\\", "/")
            h.update(rel.encode("utf-8"))
            with open(p, "rb") as f:
                h.update(f.read())
    h.update(("CC=" + CC + "\n").encode("utf-8"))
    return h.hexdigest()


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.stderr.write("CMD FAILED: %s\n%s\n%s\n" % (" ".join(cmd), p.stdout, p.stderr))
    return p


def main():
    os.makedirs(OBJDIR, exist_ok=True)
    fp = source_fingerprint()
    if os.path.isfile(LIB) and os.path.isfile(STAMP):
        if open(STAMP, encoding="utf-8").read().strip() == fp:
            return 0
    jobs = []
    objs = []
    for rel in SOURCES:
        src = os.path.join(QBE, rel)
        obj = os.path.join(OBJDIR, rel.replace("/", "_") + ".o")
        objs.append(obj)
        jobs.append([CC, "-std=c99", "-O2", "-Wall", "-Wextra", "-Wpedantic",
                     "-c", src, "-o", obj])
    with ThreadPoolExecutor(max_workers=8) as ex:
        results = list(ex.map(run, jobs))
    for cmd, p in zip(jobs, results):
        if p.returncode != 0:
            sys.stderr.write("qbe lib: compile failed: %s\n" % cmd[-2])
            return 1
    if os.path.exists(LIB):
        os.remove(LIB)
    p = run([AR, "rcs", LIB] + objs)
    if p.returncode != 0:
        return 1
    with open(STAMP, "w", encoding="utf-8") as f:
        f.write(fp + "\n")
    print("[OK] %s" % os.path.relpath(LIB, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
