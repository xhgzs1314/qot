# -*- coding: utf-8 -*-
"""前端 + 中端性能基准：Python 实现 vs qotc。

用法：python qotc/tools/bench_cpp.py [--modules=48,120,240] [--rounds=3]

口径（与 docs/QOT编译器C++化重构方案.md 的相位表同源）：
  * 语料 = _gen_modproj 合成工程，**先做 require 内联**（与 AOT 主路径一致），
    再让两侧处理同一个合并文件（否则只测到 5 行 main.qot，失真）；
  * cpp_parse / py_parse：纯前端（parse+sema）；
  * **中端** = inline_v2 + promote + snapshot + infer_f64 + optimize_f64
    （Python 侧 optimize_f64 一个聚合点；C++ 侧 = peephole + unbox + coalesce_f
    三段之和——与文档 5911ms 那一列同口径）；
  * ssa = ssa_regalloc（C++ 侧含 arena 前的 ssa 段）；两侧都由 --timing /
    QOT_DBG_TIME 的逐相位打点求和，不靠墙钟差值猜。
"""
import argparse
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, 'testing', 'tools'))

_ARGV = list(sys.argv)
sys.argv = [sys.argv[0]]  # frontend_const_bench 在 import 期读 argv[1]
from frontend_const_bench import _gen_modproj  # noqa: E402

sys.argv = _ARGV

QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
LIR_PY = os.path.join(ROOT, 'qotc', 'tools', 'lir_py.py')
CGEN_PY = os.path.join(ROOT, 'qotc', 'tools', 'cgen_py.py')

MID_PARTS_CPP = ('inline_v2', 'promote', 'snapshot', 'infer_f64', 'peephole', 'unbox',
                 'coalesce_f')


def _parse_phases(stderr_text):
    agg = {}
    for line in stderr_text.splitlines():
        if not line.startswith('[time]'):
            continue
        parts = line.split()
        agg[parts[1]] = agg.get(parts[1], 0.0) + float(parts[2])
    return agg


def time_python(merged, rounds):
    from grammar import parse_oning_gram
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        parse_oning_gram(merged)
        dt = (time.perf_counter() - t0) * 1000.0
        best = dt if best is None else min(best, dt)
    return best


def time_cpp(merged, rounds, sema=True):
    best = None
    cmd = [QOTC, '--in=' + merged, '--emit=none', '--no-color']
    if sema:
        cmd.append('--sema')
    for _ in range(rounds):
        t0 = time.perf_counter()
        subprocess.run(cmd, capture_output=True)
        dt = (time.perf_counter() - t0) * 1000.0
        best = dt if best is None else min(best, dt)
    return best


def phases_cpp(merged, rounds):
    """C++ 逐相位（QOT_DBG_TIME=1，取总墙钟最优的那一轮）。"""
    env = dict(os.environ)
    env['QOT_DBG_TIME'] = '1'
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([QOTC, '--in=' + merged, '--emit=none', '--no-color',
                            '--stage=ssa'], capture_output=True, env=env)
        wall = (time.perf_counter() - t0) * 1000.0
        agg = _parse_phases(r.stderr.decode('utf-8', 'replace'))
        if best is None or wall < best[0]:
            best = (wall, agg)
    return best[1]


def phases_py(merged, rounds):
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([sys.executable, LIR_PY, '--in', merged,
                            '--out', os.path.join(tempfile.gettempdir(), '_bench_lir.txt'),
                            '--stage=ssa', '--timing'], capture_output=True)
        wall = (time.perf_counter() - t0) * 1000.0
        agg = _parse_phases(r.stderr.decode('utf-8', 'replace'))
        if best is None or wall < best[0]:
            best = (wall, agg)
    return best[1]


def cpp_to_c(merged, rounds):
    """C++ 全链到 C 文本：墙钟（整条管线：parse→…→cgen）+ cgen 相位。"""
    out = os.path.join(tempfile.gettempdir(), '_bench_cgen.cpp')
    env = dict(os.environ)
    env['QOT_DBG_TIME'] = '1'
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([QOTC, '--in=' + merged, '--emit=cpp', '--out=' + out,
                            '--no-color'], capture_output=True, env=env)
        wall = (time.perf_counter() - t0) * 1000.0
        agg = _parse_phases(r.stderr.decode('utf-8', 'replace'))
        if best is None or wall < best[0]:
            best = (wall, agg.get('cgen', 0.0))
    return best


def py_to_c(merged, rounds):
    """Python 全链到 C 文本（lir_cgen.generate），墙钟。"""
    out = os.path.join(tempfile.gettempdir(), '_bench_cgen_py.cpp')
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        subprocess.run([sys.executable, CGEN_PY, '--in', merged, '--out', out],
                       capture_output=True)
        wall = (time.perf_counter() - t0) * 1000.0
        best = wall if best is None else min(best, wall)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--modules', default='48,120,240')
    ap.add_argument('--rounds', type=int, default=3)
    args = ap.parse_args()
    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2

    from require_inliner import inline_requires

    os.environ['QOT_CACHE'] = 'off'
    hdr = ('%-8s %9s %9s %9s %8s %9s %9s %8s %8s %9s %9s %7s %8s' %
           ('modules', 'inline', 'py_parse', 'cpp_parse', 'speedup',
            'py_mid', 'cpp_mid', 'x', 'cpp_ssa', 'py_cpp', 'cpp_cpp', 'x', 'cpp_cgen'))
    print(hdr)
    for n in [int(x) for x in args.modules.split(',')]:
        with tempfile.TemporaryDirectory(prefix='benchc_') as td:
            main_qot = _gen_modproj(n, td)
            merged = os.path.join(td, '_merged.qot')
            t0 = time.perf_counter()
            inline_requires(main_qot, merged)
            inline_ms = (time.perf_counter() - t0) * 1000.0
            py_parse = time_python(merged, args.rounds)
            cc_parse = time_cpp(merged, args.rounds, sema=False)
            cfg = phases_cpp(merged, args.rounds)
            pyf = phases_py(merged, max(1, args.rounds - 1))
            cpp_mid = sum(cfg.get(k, 0.0) for k in MID_PARTS_CPP)
            py_mid = (pyf.get('inline_v2', 0.0) + pyf.get('promote', 0.0) +
                      pyf.get('snapshot', 0.0) + pyf.get('infer_f64', 0.0) +
                      pyf.get('optimize_f64', 0.0))
            cpp_ssa = cfg.get('ssa', 0.0) + cfg.get('arena', 0.0)
            # P4：全链 → C 文本（Python vs C++），并单列 cgen 相位。
            cpp_wall, cpp_cgen = cpp_to_c(merged, args.rounds)
            py_wall = py_to_c(merged, max(1, args.rounds - 1))
            print('%-8d %9.1f %9.1f %9.1f %7.1fx %9.1f %9.1f %7.1fx %8.1f '
                  '%9.1f %9.1f %6.1fx %8.1f' %
                  (n, inline_ms, py_parse, cc_parse,
                   py_parse / cc_parse if cc_parse else 0, py_mid, cpp_mid,
                   py_mid / cpp_mid if cpp_mid else 0, cpp_ssa,
                   py_wall, cpp_wall, (py_wall / cpp_wall) if cpp_wall else 0,
                   cpp_cgen))
    return 0


if __name__ == '__main__':
    sys.exit(main())
