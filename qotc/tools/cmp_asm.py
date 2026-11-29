# -*- coding: utf-8 -*-
"""native asm 对拍：Python lir_native.generate_asm() vs qotc --emit=asm（逐字节）。

用法：
    python qotc/tools/cmp_asm.py [--cases=all|native|syntax|...] [--opt]
                                 [--filter=...] [--verbose] [--limit=N]

约定（与 cmp_cpp.py 同款）：
  * 两侧都失败 → PASS（错误路径一致）；
  * Python 侧 #NATVFAIL 而 qotc 也失败 → PASS；
  * --opt 时 Python astcomopt 崩溃的用例 → SKIP（D-A2 既有缺口）。
"""
import argparse
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
NATV_PY = os.path.join(ROOT, 'qotc', 'tools', 'native_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'asmcmp')

PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
    'testing/gui/**/*.qot',
    'testing/bench/**/*.qot',
]

CASE_GROUPS = {
    'syntax': ['testing/cases/syntax/**/*.qot'],
    'sema': ['testing/cases/sema/**/*.qot'],
    'interp': ['testing/cases/interp/**/*.qot'],
    'module': ['testing/cases/module/**/*.qot'],
    'native': ['testing/cases/native/**/*.qot'],
    'corpus': ['testing/corpus/**/*.qot'],
    'gui': ['testing/gui/**/*.qot'],
    'bench': ['testing/bench/**/*.qot'],
}


def collect(patterns):
    files = []
    for pat in patterns:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def read_bytes(path):
    with open(path, 'rb') as f:
        return f.read()


def diff_report(rel, a, b):
    if a == b:
        return
    n = min(len(a), len(b))
    k = 0
    while k < n and a[k] == b[k]:
        k += 1
    la = a.decode('utf-8', 'replace').splitlines()
    lb = b.decode('utf-8', 'replace').splitlines()
    line = a[:k].count(b'\n')
    print('FAIL %s (py=%dB cpp=%dB @%dB, 行 %d)' % (rel, len(a), len(b), k, line + 1))
    for ctx in range(-1, 2):
        x = la[line + ctx] if 0 <= line + ctx < len(la) else '<EOF>'
        y = lb[line + ctx] if 0 <= line + ctx < len(lb) else '<EOF>'
        print('  py %s: %s' % ('>' if ctx == 0 else ' ', x))
        print('  cp %s: %s' % ('>' if ctx == 0 else ' ', y))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', default='all')
    ap.add_argument('--opt', action='store_true')
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 %s（先跑 qotc\\build.bat）' % QOTC)
        return 2
    # 每次运行唯一子目录：并行跑 --opt 时不互相踩踏。
    mode = 'single' + ('_opt' if args.opt else '')
    work = os.path.join(WORK, '%s_run%d' % (mode, os.getpid()))
    os.makedirs(work, exist_ok=True)

    patterns = PATTERNS if args.cases == 'all' else CASE_GROUPS.get(args.cases)
    if patterns is None:
        print('[FAIL] 未知 --cases=%s（可选 all/%s）' %
              (args.cases, '/'.join(sorted(CASE_GROUPS))))
        return 2
    files = [p for p in collect(patterns) if args.filter in p.replace('\\', '/')]
    if args.limit:
        files = files[:args.limit]
    if not files:
        print('[FAIL] 没有匹配的语料')
        return 2

    passed = 0
    failed = []
    skipped = 0
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        try:
            with open(path, encoding='utf-8') as f:
                has_req = 'require ' in f.read()
        except OSError:
            has_req = False
        extra = ['--inline'] if has_req else []
        if args.opt:
            extra = extra + ['--opt']
        out_py = os.path.join(work, 'py_%05d.s' % i)
        out_cpp = os.path.join(work, 'cpp_%05d.s' % i)
        py = subprocess.run([sys.executable, NATV_PY, '--in', path, '--out', out_py] +
                            extra, capture_output=True)
        cc = subprocess.run([QOTC, '--in=' + path, '--emit=asm', '--out=' + out_cpp,
                             '--no-color'] + extra, capture_output=True)
        py_ok = py.returncode == 0
        cc_ok = cc.returncode == 0
        if not py_ok and not cc_ok:
            passed += 1
            continue
        if not py_ok and cc_ok:
            if args.opt:
                skipped += 1
                continue
            failed.append(rel)
            print('FAIL %s (py fail rc=%d, cpp ok)' % (rel, py.returncode))
            print('  py stderr: %s' %
                  py.stderr.decode('utf-8', 'replace')[-300:].replace('\n', ' | '))
            continue
        if py_ok and not cc_ok:
            failed.append(rel)
            print('FAIL %s (cpp fail rc=%d) %s' %
                  (rel, cc.returncode,
                   cc.stderr.decode('utf-8', 'replace')[:300].replace('\n', ' ')))
            continue
        a = read_bytes(out_py)
        b = read_bytes(out_cpp)
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
            continue
        failed.append(rel)
        diff_report(rel, a, b)

    print()
    print('native asm 对拍（cases=%s%s）：PASS %d / FAIL %d / SKIP %d（共 %d）' %
          (args.cases, ', --opt' if args.opt else '', passed, len(failed), skipped,
           len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
