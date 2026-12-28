#!/usr/bin/env python3
"""Run QBE's own test corpus (test/[!_]*.ssa) for target amd64_win using the
patched CLI, linking drivers with MinGW gcc and diffing expected output.
Mirrors upstream tools/test.sh (TARGET=amd64_win)."""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QBE = os.path.join(ROOT, "qotc", "third_party", "qbe")
BUILD = os.path.join(HERE, "build")
CLI = os.path.join(BUILD, "qbe_cli.exe" if sys.platform == "win32" else "qbe_cli")
CC = os.environ.get("CC", "gcc")


def extract(text, what):
    m = re.search(r"^# >>> %s\n(.*?)^# <<<" % re.escape(what), text, re.M | re.S)
    if not m:
        return ""
    out = []
    for line in m.group(1).splitlines():
        # mirrors tools/test.sh: sed -e 's/# //' -e 's/#$//'
        if line.startswith("# "):
            line = line[2:]
        if line.endswith("#"):
            line = line[:-1]
        out.append(line)
    return "\n".join(out) + ("\n" if out else "")


TARGET = "amd64_win" if sys.platform == "win32" else "amd64_sysv"


def main():
    testdir = os.path.join(QBE, "test")
    files = sorted(f for f in os.listdir(testdir)
                   if f.endswith(".ssa") and not f.startswith("_"))
    tmp = os.path.join(BUILD, "qbetest")
    os.makedirs(tmp, exist_ok=True)
    asm = os.path.join(tmp, "t.s")
    drv = os.path.join(tmp, "t.c")
    exe = os.path.join(tmp, "t.exe")
    passed = failed = skipped = 0
    fails = []
    for fn in files:
        src = os.path.join(testdir, fn)
        text = open(src, encoding="utf-8", errors="replace").read()
        first = text.splitlines()[0] if text else ""
        if re.search(r"skip.* %s( .*)?$" % TARGET, first):
            skipped += 1
            continue
        cp = subprocess.run([CLI, "-t", TARGET, "-o", asm, src],
                            capture_output=True, text=True)
        if cp.returncode != 0:
            failed += 1
            fails.append((fn, "qbe fail: " + cp.stderr.strip()[-120:]))
            continue
        driver = extract(text, "driver")
        expect = extract(text, "output")
        for f in (drv, exe):
            if os.path.exists(f):
                os.remove(f)
        srcs = []
        if driver:
            open(drv, "w", encoding="utf-8", newline="\n").write(driver)
            srcs.append(drv)
        srcs.append(asm)
        cc = subprocess.run([CC, "-g", "-o", exe] + srcs + ["-lpthread"],
                            capture_output=True, text=True)
        if cc.returncode != 0:
            failed += 1
            fails.append((fn, "cc fail: " + (cc.stderr or "").strip()[-160:]))
            continue
        rp = subprocess.run([exe, "a", "b", "c"], capture_output=True, text=True)
        out = rp.stdout.replace("\r\n", "\n")
        if expect:
            if out.strip() != expect.strip():
                failed += 1
                fails.append((fn, "output mismatch got=%r exp=%r" % (out[:80], expect[:80])))
            else:
                passed += 1
        else:
            if rp.returncode != 0:
                failed += 1
                fails.append((fn, "exit %d" % rp.returncode))
            else:
                passed += 1
    print("QBE upstream corpus on %s: pass=%d fail=%d skip=%d"
          % (TARGET, passed, failed, skipped))
    for fn, msg in fails:
        print("  FAIL %s: %s" % (fn, msg))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
