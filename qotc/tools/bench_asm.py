# -*- coding: utf-8 -*-
"""P5 性能基准：Python lir_native 全链 vs qotc 全链 → asm 文本；外加
「qotc → asm → 汇编 → 链接 → exe」全冷墙钟（P5 目标 < 1.5s 的等价口径，
index.py 切换在 P6）。

用法：python qotc/tools/bench_asm.py [--modules=48,120,240] [--rounds=3]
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
sys.argv = [sys.argv[0]]
from frontend_const_bench import _gen_modproj  # noqa: E402

sys.argv = _ARGV

QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
NATV_PY = os.path.join(ROOT, 'qotc', 'tools', 'native_py.py')


def _phases(stderr_text):
    agg = {}
    for line in stderr_text.splitlines():
        if not line.startswith('[time]'):
            continue
        parts = line.split()
        agg[parts[1]] = agg.get(parts[1], 0.0) + float(parts[2])
    return agg


def time_py(merged, rounds):
    out = os.path.join(tempfile.gettempdir(), '_bench_asm_py.s')
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([sys.executable, NATV_PY, '--in', merged, '--out', out],
                           capture_output=True)
        wall = (time.perf_counter() - t0) * 1000.0
        if r.returncode == 0:
            best = wall if best is None else min(best, wall)
    return best


def time_cpp(merged, rounds):
    """C++ 全链 → asm：墙钟（取最优轮）+ native 发射相位。"""
    out = os.path.join(tempfile.gettempdir(), '_bench_asm_cpp.s')
    env = dict(os.environ)
    env['QOT_DBG_TIME'] = '1'
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([QOTC, '--in=' + merged, '--emit=asm', '--out=' + out,
                            '--no-color'], capture_output=True, env=env)
        wall = (time.perf_counter() - t0) * 1000.0
        agg = _phases(r.stderr.decode('utf-8', 'replace'))
        if best is None or wall < best[0]:
            best = (wall, agg.get('native', 0.0), os.path.getsize(out))
    return best


def time_e2e_exe(merged, work, rounds=2):
    """qotc → asm → g++ -c → 链接 → exe（全冷，等价 aot --native 的生产链）。"""
    import qot_cache
    os.environ.setdefault('QOT_CACHE', 'off')
    asm = os.path.join(work, '_e2e.s')
    obj = os.path.join(work, '_e2e.o')
    exe = os.path.join(work, '_e2e.exe')
    best = None
    for _ in range(rounds):
        t0 = time.perf_counter()
        r = subprocess.run([QOTC, '--in=' + merged, '--emit=asm', '--out=' + asm,
                            '--no-color'], capture_output=True)
        if r.returncode != 0:
            return None
        asm_text = open(asm, encoding='utf-8').read()
        qot_cache.native_assemble_cached(asm_text, obj)
        netlibs = ['-lws2_32'] if os.name == 'nt' else []
        qot_cache.link_native(obj, exe, netlibs=netlibs)
        wall = time.perf_counter() - t0
        best = wall if best is None else min(best, wall)
    return best * 1000.0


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
    print('%-8s %10s %10s %7s %10s %8s %12s' %
          ('modules', 'py_to_asm', 'cpp_to_asm', 'x', 'cpp_native', 'asmKB',
           'e2e_exe_ms'))
    for n in [int(x) for x in args.modules.split(',')]:
        with tempfile.TemporaryDirectory(prefix='bencha_') as td:
            main_qot = _gen_modproj(n, td)
            merged = os.path.join(td, '_merged.qot')
            inline_requires(main_qot, merged)
            py_wall = time_py(merged, max(1, args.rounds - 1))
            cpp_wall, nat_phase, asm_size = time_cpp(merged, args.rounds)
            e2e = time_e2e_exe(merged, td)
            print('%-8d %10.1f %10.1f %6.1fx %10.1f %8d %12.1f' %
                  (n, py_wall or -1, cpp_wall,
                   (py_wall / cpp_wall) if (py_wall and cpp_wall) else 0,
                   nat_phase, asm_size // 1024, e2e or -1))
    return 0


if __name__ == '__main__':
    sys.exit(main())
