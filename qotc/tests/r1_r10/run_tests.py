#!/usr/bin/env python3
"""R1–R10 最小复现回归（第 8 轮）。

- R1..R9 用例同时经默认入口 `qotc run`（MIR 直译器）与 `qotc build`（QBE AOT）
  运行，输出逐字节一致且匹配期望；R4 overflow 期望退出码 3 + 同一诊断。
- R10 编译并运行 r10_verify_malformed.cpp（verify_body 拒绝畸形 MIR）。
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc", "qotc.exe" if os.name == "nt" else "qotc")
if not os.path.exists(QOTC):
    QOTC = os.path.join(ROOT, "qotc", "qotc")
CXX = os.environ.get("CXX", "g++")
BUILD = os.path.join(HERE, "build")

EXPECT = {
    "r1_loop_guard_try.qot": "417\n1,f;3,f;5,f;E,f;9,f;\nR1-OK\n",
    "r2_slot_roles.qot": "5\nbx0:1|bx1:3|bx2:5|bx3:7|bx4:9|\n11\nv2\ntrue\n3\n6\n15\nR2-OK\n",
    "r3_not_entry.qot": "T\nF\nF\nT\nF\nT\nF\nT\nF\nF\nT\nfalse\ntrue\nfalse\ntrue\nR3-OK\n",
    "r4_typed_div_shift.qot": "-2147483648\n0\n0\n-9223372036854775808\n-1073741824\n0\n-3\n-1\nR4-OK\n",
    "r5_cross_domain.qot": "7\n7\n7.000000\n7\n4.500000\n84\n2\n3\nR5-OK\n",
    "r6_type_propagation.qot": "1\n2\na\nb\ns\n3\n0,n1,2,n3,4,n5,\nR6-OK\n",
    "r7_callback_depth_throw.qot": "5000\n300\n3,6,9,\nR7-OK\n",
    "r8_typed_globals_split.qot": "5\n12\n12\n2\n11\n13\n12\nR8-OK\n",
    "r9_runtime_link.qot": "2\n2\ntrim-me\ntrue\n1-2-5-9-\nR9-OK\n",
}
TRAPS = {
    "r4_int_div_overflow.qot": "可鉴符整数运算溢出：int_div",
}


def run(cmd, timeout=120):
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=timeout)
        return (p.returncode,
                p.stdout.decode("utf-8", "replace").replace("\r\n", "\n"),
                p.stderr.decode("utf-8", "replace").replace("\r\n", "\n"))
    except subprocess.TimeoutExpired:
        return (-99, "", "TIMEOUT")


def build_exe(name):
    os.makedirs(BUILD, exist_ok=True)
    exe = os.path.join(BUILD, os.path.splitext(name)[0] + ".exe")
    if os.path.exists(exe):
        os.remove(exe)
    r = run([QOTC, "build", os.path.join(HERE, name), "-o", exe], timeout=300)
    return r, exe


def main():
    fails = 0
    for name, want in sorted(EXPECT.items()):
        src = os.path.join(HERE, name)
        run_r = run([QOTC, "run", src])
        bld, exe = build_exe(name)
        exe_r = run([exe]) if bld[0] == 0 and os.path.exists(exe) else (bld[0], "", bld[2])
        ok = (run_r[0] == 0 and exe_r[0] == 0 and
              run_r[1] == want and exe_r[1] == want and
              run_r[1] == exe_r[1])
        print("%s %s" % ("OK  " if ok else "FAIL", name))
        if not ok:
            fails += 1
            print("  want=%r\n  run =%r rc=%d err=%r\n  qbe =%r rc=%d err=%r"
                  % (want, run_r[1], run_r[0], run_r[2][:200], exe_r[1], exe_r[0], exe_r[2][:200]))
    for name, needle in sorted(TRAPS.items()):
        src = os.path.join(HERE, name)
        run_r = run([QOTC, "run", src])
        bld, exe = build_exe(name)
        exe_r = run([exe]) if bld[0] == 0 and os.path.exists(exe) else (bld[0], "", bld[2])
        ok = (run_r[0] == 3 and exe_r[0] == 3 and run_r[1] == "" and exe_r[1] == "" and
              needle in run_r[2] and run_r[2] == exe_r[2])
        print("%s %s (trap)" % ("OK  " if ok else "FAIL", name))
        if not ok:
            fails += 1
            print("  run rc=%d out=%r err=%r\n  qbe rc=%d out=%r err=%r"
                  % (run_r[0], run_r[1], run_r[2], exe_r[0], exe_r[1], exe_r[2]))

    # R10 verify_body malformed MIR unit
    os.makedirs(BUILD, exist_ok=True)
    exe10 = os.path.join(BUILD, "r10_verify.exe")
    cpp = os.path.join(HERE, "r10_verify_malformed.cpp")
    srcdir = os.path.join(ROOT, "qotc", "src")
    cmd = [CXX, "-std=c++17", "-O2", "-I" + os.path.join(ROOT, "qotc", "include"), "-I" + ROOT,
           cpp, os.path.join(srcdir, "ops_gen.cpp"), os.path.join(srcdir, "ty.cpp"),
           os.path.join(srcdir, "mir.cpp"), os.path.join(srcdir, "verify.cpp"),
           os.path.join(srcdir, "native_types.cpp"), os.path.join(srcdir, "diag.cpp"),
           "-o", exe10]
    cc = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if cc.returncode != 0:
        print("FAIL R10 compile\n%s" % cc.stderr[-1200:])
        fails += 1
    else:
        r10 = run([exe10])
        ok = r10[0] == 0 and "R10-OK" in r10[1]
        print("%s R10 verify_body malformed" % ("OK  " if ok else "FAIL"))
        if not ok:
            fails += 1
            print("  rc=%d out=%r err=%r" % (r10[0], r10[1], r10[2]))

    print("== r1_r10: %d failures ==" % fails)
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
