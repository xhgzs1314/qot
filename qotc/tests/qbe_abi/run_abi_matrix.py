#!/usr/bin/env python3
"""Win64 / SysV ABI full-matrix independent probe.

Compiles the target-neutral abi_matrix.ssa with the vendored QBE for either
amd64_win or amd64_sysv, links abi_matrix_probe.c, and runs all 19 cells:
  V01..V06  varargs (int / double / mixed / QBE caller / stack-heavy)
  S01..S08  struct return (4..64 bytes, sret + args, C->QBE struct return)
  H01..H04  shadow space / home / canary / nested call chain
All cells are checked against a pure-C mirror; stdout is ABI-independent and
must match byte-for-byte between the amd64_win and amd64_sysv builds.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "build")
IS_WIN = sys.platform == "win32"
EXE = ".exe" if IS_WIN else ""
CC = os.environ.get("CC", "gcc")


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def asm_checks(asm, target):
    """Instruction-level ABI evidence (printed separately, not in matrix)."""
    msgs = []
    if target == "amd64_win":
        checks = [
            (".seh_proc", "SEH unwind metadata"),
            ("subq $32, %rsp", "32-byte shadow space reservation"),
            ("movq %rcx, 0x8(%rsp)", "varargs register home into shadow space"),
            ("movq %xmm", "varargs float->int register duplication"),
            ("movaps %xmm6,", "XMM6 callee-saved preservation"),
        ]
    else:
        checks = [
            (".cfi_startproc", "DWARF CFI unwind metadata"),
        ]
    for needle, label in checks:
        ok = needle in asm
        msgs.append(("PASS " if ok else "FAIL ") + "%s asm: %s" % (target, label))
        if not ok:
            return msgs, False
    return msgs, True


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", default="amd64_win" if IS_WIN else "amd64_sysv")
    ap.add_argument("--qbe-cli", default=os.path.join(BUILD, "qbe_cli" + EXE))
    ap.add_argument("--emit-matrix", default=None,
                    help="write normalized matrix stdout to this file")
    ap.add_argument("--compare", default=None,
                    help="compare normalized matrix stdout byte-for-byte with this file")
    args = ap.parse_args(argv)

    os.makedirs(BUILD, exist_ok=True)
    cli = args.qbe_cli
    if not os.path.exists(cli):
        run_probes = os.path.join(HERE, "run_probes.py")
        if run(os.path.join(sys.executable, run_probes)).returncode != 0:
            print("FAIL cannot build QBE CLI for abi matrix")
            return 1
        if not os.path.exists(cli):
            print("FAIL QBE CLI missing after build:", cli)
            return 1

    ssa = os.path.join(HERE, "abi_matrix.ssa")
    asm = os.path.join(BUILD, "abi_matrix_%s.s" % args.target)
    exe = os.path.join(BUILD, "abi_matrix_%s%s" % (args.target, EXE))
    cp = run([cli, "-t", args.target, "-o", asm, ssa])
    if cp.returncode != 0:
        print("FAIL QBE compile (%s): %s" % (args.target, cp.stderr.strip()))
        return 1
    with open(asm, "r", encoding="utf-8", errors="replace") as f:
        asm_text = f.read()
    amsgs, aok = asm_checks(asm_text, args.target)
    for m in amsgs:
        print(m)

    cp = run([CC, "-O0", "-Wall", "-Wextra",
              os.path.join(HERE, "abi_matrix_probe.c"), asm, "-o", exe])
    if cp.returncode != 0:
        print("FAIL driver link (%s): %s" % (args.target, cp.stderr.strip()))
        return 1
    rp = run([exe])
    matrix = rp.stdout.replace("\r\n", "\n")
    print(matrix.strip())
    ok = (rp.returncode == 0 and aok
          and "ABI_MATRIX 19 PASS 0 FAIL" in matrix
          and "RESULT: ALL PASS" in matrix)
    if args.emit_matrix:
        with open(args.emit_matrix, "w", encoding="utf-8", newline="\n") as f:
            f.write(matrix)
        print("PASS matrix written:", args.emit_matrix)
    if args.compare:
        with open(args.compare, "r", encoding="utf-8") as f:
            other = f.read().replace("\r\n", "\n")
        if matrix == other:
            print("PASS matrix byte-identical to:", args.compare)
        else:
            print("FAIL matrix differs from:", args.compare)
            ok = False
    print("ABI_MATRIX_RESULT(%s): %s" % (args.target, "ALL PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
