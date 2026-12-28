#!/usr/bin/env python3
"""QBE vendor verification harness (Win64 ABI + library mode).

Builds the patched QBE sources into a scratch directory, links the probes in
this folder, and checks:
  1. XMM6-XMM15 are preserved across a QBE call (C asm caller).
  2. SEH directives exist and C++ exceptions / backtraces cross QBE frames.
  3. Library API returns diagnostics without exiting, recovers after longjmp.
  4. qbe_compile_mem output is byte-identical to the CLI on the vendored test
     corpus (amd64_sysv and amd64_win).
Exit code 0 iff all checks pass.
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import run_abi_matrix

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QBE = os.path.join(ROOT, "qotc", "third_party", "qbe")
BUILD = os.path.join(HERE, "build")
CC = os.environ.get("CC", "gcc")
CXX = os.environ.get("CXX", "g++")
IS_WIN = sys.platform == "win32"
EXE = ".exe" if IS_WIN else ""
TARGET = "amd64_win" if IS_WIN else "amd64_sysv"


COMMON = [
    "util.c", "parse.c", "abi.c", "cfg.c", "mem.c", "ssa.c", "alias.c",
    "load.c", "copy.c", "fold.c", "gvn.c", "gcm.c", "simpl.c", "ifopt.c",
    "live.c", "spill.c", "rega.c", "emit.c", "qbe_lib.c", "qbe_memio.c",
]
AMD64 = ["amd64/targ.c", "amd64/sysv.c", "amd64/isel.c", "amd64/emit.c",
         "amd64/winabi.c"]
ARM64 = ["arm64/targ.c", "arm64/abi.c", "arm64/isel.c", "arm64/emit.c"]
RV64 = ["rv64/targ.c", "rv64/abi.c", "rv64/isel.c", "rv64/emit.c"]
LIB_SRCS = COMMON + AMD64 + ARM64 + RV64


def run(cmd, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if p.returncode != 0:
        sys.stderr.write("CMD FAILED: %s\n%s\n%s\n" % (" ".join(cmd), p.stdout, p.stderr))
    return p


def compile_qbe():
    objs = []
    jobs = []
    for rel in LIB_SRCS + ["main.c"]:
        src = os.path.join(QBE, rel)
        obj = os.path.join(BUILD, rel.replace("/", "_") + ".o")
        objs.append(obj)
        jobs.append(([CC, "-std=c99", "-O2", "-Wall", "-Wextra", "-Wpedantic",
                      "-c", src, "-o", obj], rel))
    with ThreadPoolExecutor(max_workers=8) as ex:
        futs = [ex.submit(run, cmd) for cmd, _ in jobs]
        for (cmd, rel), f in zip(jobs, futs):
            p = f.result()
            if p.returncode != 0:
                raise SystemExit("QBE compile failed for %s" % rel)
    lib_objs = objs[:-1]
    cli = os.path.join(BUILD, "qbe_cli" + EXE)
    p = run([CC, "-O2"] + objs + ["-o", cli])
    if p.returncode != 0:
        raise SystemExit("QBE CLI link failed")
    probe = os.path.join(BUILD, "qbe_lib_probe" + EXE)
    p = run([CC, "-O2", os.path.join(HERE, "qbe_lib_probe.c")] + lib_objs + ["-o", probe])
    if p.returncode != 0:
        raise SystemExit("qbe_lib_probe link failed")
    return cli, probe


def compile_case(probe, target, ssa, out_s):
    p = run([probe, target, ssa, out_s])
    if p.returncode != 0:
        raise SystemExit("compile %s (%s) failed: %s" % (ssa, target, p.stderr))


def main():
    os.makedirs(BUILD, exist_ok=True)
    cli, probe = compile_qbe()
    failures = 0

    # ---- 1. Platform ABI probe (Win64 SEH/XMM vs SysV DWARF CFI) ----
    if IS_WIN:
        xmm_s = os.path.join(BUILD, "xmm_case.s")
        xmm_ssa = os.path.join(HERE, "xmm_case.ssa")
        compile_case(probe, "amd64_win", xmm_ssa, xmm_s)
        with open(xmm_s, "r", encoding="utf-8") as f:
            asm = f.read()
        uses_high = all(("xmm%d" % i) in asm for i in (6, 7, 8, 9, 15))
        save_cnt = asm.count("movaps %xmm")
        restore_cnt = asm.count(", %xmm")
        print("xmm asm: uses XMM6-9/15=%s, movaps saves=%d" % (uses_high, save_cnt))
        if not uses_high or save_cnt < 5:
            print("FAIL xmm probe asm does not exercise/save high XMM registers")
            failures += 1
        xmm_exe = os.path.join(BUILD, "xmm_probe" + EXE)
        p = run([CC, "-O0", os.path.join(HERE, "xmm_probe.c"), xmm_s, "-o", xmm_exe])
        if p.returncode != 0:
            raise SystemExit("xmm_probe build failed")
        p = run([xmm_exe])
        print(p.stdout.strip())
        if p.returncode != 0:
            failures += 1

        # ---- 2. SEH metadata + C++ exception / backtrace through QBE frames ----
        seh_s = os.path.join(BUILD, "seh_case.s")
        compile_case(probe, "amd64_win", os.path.join(HERE, "seh_case.ssa"), seh_s)
        seh_exe = os.path.join(BUILD, "seh_probe" + EXE)
        p = run([CXX, "-std=c++17", "-O0", os.path.join(HERE, "seh_probe.cpp"), seh_s,
                 "-static", "-o", seh_exe])
        if p.returncode != 0:
            raise SystemExit("seh_probe build failed")
        p = run([seh_exe, seh_s])
        print(p.stdout.strip())
        if p.returncode != 0:
            failures += 1

        # ---- 2b. Win64 ABI full matrix: varargs / struct return / shadow space ----
        margs = ["--target", "amd64_win", "--qbe-cli", cli]
        cross = os.path.join(BUILD, "matrix_sysv.txt")
        if os.path.exists(cross):
            margs += ["--compare", cross]
        if run_abi_matrix.main(margs) != 0:
            failures += 1
    else:
        # System V: DWARF .eh_frame lets C++ exceptions and unwinders cross QBE frames.
        sysv_s = os.path.join(BUILD, "sysv_case.s")
        compile_case(probe, "amd64_sysv", os.path.join(HERE, "sysv_case.ssa"), sysv_s)
        sysv_exe = os.path.join(BUILD, "sysv_probe" + EXE)
        p = run([CXX, "-std=c++17", "-O0", os.path.join(HERE, "sysv_probe.cpp"), sysv_s,
                 "-o", sysv_exe])
        if p.returncode != 0:
            raise SystemExit("sysv_probe build failed: " + p.stderr)
        p = run([sysv_exe, sysv_s])
        print(p.stdout.strip())
        if p.returncode != 0:
            failures += 1

        # ---- 2b. SysV ABI full matrix: cross-target byte comparison base ----
        margs = ["--target", "amd64_sysv", "--qbe-cli", cli]
        cross = os.path.join(BUILD, "matrix_win.txt")
        if os.path.exists(cross):
            margs += ["--compare", cross]
        if run_abi_matrix.main(margs) != 0:
            failures += 1

    # ---- 3. Library API error behavior (no exit, recoverable) ----
    p = run([probe, "--err", TARGET, "function w $f( {"])
    if p.returncode != 0 or "qbe:" not in p.stderr:
        print("library --err check failed:", p.returncode, p.stderr)
        failures += 1
    else:
        print("PASS library bad IL reported:", p.stderr.strip())
    p = run([probe, "--err", "no_such_target", "function w $f() { @s ret }"])
    if p.returncode != 0 or "unknown target" not in p.stderr:
        print("library unknown-target check failed:", p.returncode, p.stderr)
        failures += 1
    else:
        print("PASS library unknown target reported")
    p = run([probe, "--recover"])
    print(p.stdout.strip())
    if p.returncode != 0:
        failures += 1
    p = run([probe, "--pheap"])
    print(p.stdout.strip())
    if p.returncode != 0 or "live=0" not in p.stdout:
        print("library PHeap cleanup check failed:", p.returncode, p.stderr)
        failures += 1
    p = run([probe, "--text", TARGET,
             "export function w $add(w %a, w %b) {\n@start\n\t%c =w add %a, %b\n\tret %c\n}\n"])
    want_mark = ".seh_proc add" if IS_WIN else ".cfi_startproc"
    if p.returncode != 0 or want_mark not in p.stdout:
        print("library valid compile failed:", p.returncode, p.stderr)
        failures += 1
    else:
        print("PASS library valid compile")

    # ---- 4. lib output == CLI output on vendored test corpus ----
    testdir = os.path.join(QBE, "test")
    files = sorted(f for f in os.listdir(testdir) if f.endswith(".ssa") and not f.startswith("_"))
    diffs = []
    skipped = 0
    for target in ("amd64_sysv", "amd64_win"):
        for fn in files:
            src = os.path.join(testdir, fn)
            if target == "amd64_win" and fn == "tls.ssa":
                skipped += 1  # QBE amd64_win does not support TLS (upstream limitation)
                continue
            out_s = os.path.join(BUILD, "conf.s")
            lp = run([probe, target, src, out_s])
            cp = run([cli, "-t", target, "-o", os.path.join(BUILD, "conf_cli.s"), src])
            if lp.returncode != 0 or cp.returncode != 0:
                diffs.append((target, fn, "rc lib=%d cli=%d" % (lp.returncode, cp.returncode)))
                continue
            with open(out_s, "rb") as f:
                a = f.read().replace(b"\r\n", b"\n")
            with open(os.path.join(BUILD, "conf_cli.s"), "rb") as f:
                b = f.read().replace(b"\r\n", b"\n")
            if a != b:
                diffs.append((target, fn, "output mismatch"))
    print("corpus conformance: %d files x 2 targets, skipped=%d, diffs=%d"
          % (len(files), skipped, len(diffs)))
    if diffs:
        for d in diffs[:10]:
            print("  DIFF", d)
        failures += 1

    print("RESULT: %s" % ("ALL PASS" if failures == 0 else "%d FAILURES" % failures))
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
