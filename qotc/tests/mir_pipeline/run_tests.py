#!/usr/bin/env python3
"""QOT-MIR pipeline end-to-end tests (Round 2).

1. C++ unit tests for core passes (ty_lattice / ownership_elaborate / verify).
2. For each qotc/tests/mir_pipeline/cases/*.qot:
     old pipeline:      qotc run <case>
     MIR interpreter:   qotc mirrun <case>
     + ownership pass:  qotc mirrun <case> --ownership
     QBE AOT:           qotc mirbuild <case> -o out.exe ; out.exe
     artifacts:         --emit=mir / --emit=qbe / --emit=qasm non-empty
   Pass iff all executions exit 0 and stdout matches byte-for-byte (CRLF
   normalized) against the old pipeline.
3. Typed trap cases (overflow / int_div by zero): mirrun and QBE exe must exit
   3 with the same diagnostic text as the old pipeline.

Usage: python qotc/tests/mir_pipeline/run_tests.py [--filter=substr] [--skip-unit]
"""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc", "qotc.exe" if os.name == "nt" else "qotc")
if not os.path.exists(QOTC):
    QOTC = os.path.join(ROOT, "qotc", "qotc")
CASES = os.path.join(HERE, "cases")
BUILD = os.path.join(HERE, "build")
CXX = os.environ.get("CXX", "g++")

UNIT_SOURCES = [
    "src/ops_gen.cpp", "src/ty.cpp", "src/mir.cpp", "src/verify.cpp",
    "src/diag.cpp", "src/pass_manager.cpp", "src/native_types.cpp",
    "src/mir_module.cpp", "src/pass_ty_lattice.cpp", "src/pass_mir_opt.cpp", "src/ownership.cpp",
    "src/pass_inline.cpp", "src/pass_specialize.cpp",
    "tests/mir_pipeline/test_mir_pipeline.cpp",
]

TRAP_CASES = [
    (os.path.join(ROOT, "testing", "cases", "interp",
                  "feat_typed_overflow_interp.qot"), 3, "可鉴符整数运算溢出：+"),
    (os.path.join(ROOT, "testing", "cases", "interp",
                  "feat_typed_divzero_interp.qot"), 3, "可鉴符整数除零：int_div"),
]


def run(cmd, timeout=20):
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=timeout)
        return (p.returncode,
                p.stdout.decode("utf-8", "replace").replace("\r\n", "\n"),
                p.stderr.decode("utf-8", "replace").replace("\r\n", "\n"))
    except subprocess.TimeoutExpired:
        return (-99, "", "TIMEOUT")


def run_unit():
    os.makedirs(BUILD, exist_ok=True)
    exe = os.path.join(BUILD, "test_mir_pipeline.exe")
    cmd = [CXX, "-std=c++17", "-O2", "-Wall", "-Wextra",
           "-I" + os.path.join(ROOT, "qotc", "include"), "-I" + ROOT]
    cmd += [os.path.join(ROOT, "qotc", s) for s in UNIT_SOURCES]
    cmd += ["-o", exe]
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        print("FAIL unit compile:\n%s\n%s" % (r.stdout, r.stderr))
        return 1
    r = run([exe])
    print(r[1].strip())
    if r[0] != 0:
        print("FAIL unit tests rc=%d err=%s" % (r[0], r[2]))
        return 1
    print("OK   mir_pipeline unit tests")
    return 0


def check_trap(f):
    fails = 0
    if not os.path.exists(f):
        print("SKIP trap missing %s" % f)
        return 0
    old = run([QOTC, "run", f])
    mir = run([QOTC, "mirrun", f])
    exe = os.path.join(BUILD, os.path.splitext(os.path.basename(f))[0] + "_trap.exe")
    if os.path.exists(exe):
        os.remove(exe)
    bld = run([QOTC, "mirbuild", f, "-o", exe])
    qbe = run([exe]) if bld[0] == 0 and os.path.exists(exe) else (bld[0], "", bld[2])
    ok = (old[0] == 3 and mir[0] == 3 and qbe[0] == 3 and
          old[1] == mir[1] == qbe[1] == "" and
          old[2] == mir[2] == qbe[2])
    print("%s trap %s" % ("OK  " if ok else "FAIL", os.path.basename(f)))
    if not ok:
        fails += 1
        print("  old ", old[0], repr(old[1]), repr(old[2][-160:]))
        print("  mir ", mir[0], repr(mir[1]), repr(mir[2][-160:]))
        print("  qbe ", qbe[0], repr(qbe[1]), repr(qbe[2][-160:]))
    return fails


def main():
    flt = None
    skip_unit = False
    for a in sys.argv[1:]:
        if a.startswith("--filter="):
            flt = a[len("--filter="):]
        elif a == "--skip-unit":
            skip_unit = True
    fails = 0
    if not skip_unit and not flt:
        fails += run_unit()
    os.makedirs(BUILD, exist_ok=True)
    cases = sorted(glob.glob(os.path.join(CASES, "*.qot")))
    if flt:
        cases = [c for c in cases if flt in os.path.basename(c)]
    for case in cases:
        name = os.path.basename(case)
        old = run([QOTC, "run", case])
        mir = run([QOTC, "mirrun", case])
        own = run([QOTC, "mirrun", case, "--ownership"])
        out_exe = os.path.join(BUILD, os.path.splitext(name)[0] + "_mir.exe")
        if os.path.exists(out_exe):
            os.remove(out_exe)
        bld = run([QOTC, "mirbuild", case, "-o", out_exe])
        new = run([out_exe]) if bld[0] == 0 and os.path.exists(out_exe) else (bld[0], "", bld[2])
        ok = (old[0] == mir[0] == own[0] == new[0] == 0 and
              old[1] == mir[1] == own[1] == new[1])
        if ok:
            print("OK   %s" % name)
        else:
            fails += 1
            print("FAIL %s" % name)
            for tag, r in (("old-run", old), ("mirrun", mir), ("mirrun-own", own),
                           ("qbe-exe", new), ("mirbuild", bld)):
                if r[1] or r[2] or r[0] != 0:
                    print("  [%s] rc=%d out=%r err=%r"
                          % (tag, r[0], r[1][:300], r[2][:300]))
    if not flt:
        for f, _code, _sub in TRAP_CASES:
            fails += check_trap(f)
    if cases:
        c0 = cases[0]
        for what in ("mir", "qbe", "qasm"):
            outf = os.path.join(BUILD, "artifact_" + os.path.basename(c0) + "." + what)
            r = run([QOTC, "--in=" + c0, "--emit=" + what, "--out=" + outf])
            ok = r[0] == 0 and os.path.exists(outf) and os.path.getsize(outf) > 0
            print("%s --emit=%s" % ("OK  " if ok else "FAIL", what))
            if not ok:
                fails += 1
                print("  rc=%d err=%r" % (r[0], r[2][:200]))
    print("== %d cases, %d failures ==" % (len(cases), fails))
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
