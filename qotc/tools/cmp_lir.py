# -*- coding: utf-8 -*-
"""LIR 对拍：Python lower_program(+passes) vs qotc --emit=lir（dump 逐行）。

用法：
    python qotc/tools/cmp_lir.py [--stage=lower|passes|ssa] [--opt]
                                 [--filter=...] [--verbose] [--limit=N]
    python qotc/tools/cmp_lir.py --bin     # QLIR 二进制逐字节

约定：
  * 两侧都 LowerError/失败 → PASS（错误路径一致）；
  * Python 侧 #LOWERFAIL（LowerError）而 qotc 也失败 → PASS；
  * --opt 时 Python astcomopt 崩溃的用例 → SKIP。
"""
import argparse
import glob
import io
import os
import subprocess
import sys


# ---------------------------------------------------------------- qotc-only 用例
# 首行注释含 `qotc-only` 的用例：新语言特性只在 qotc 落地（Python 前端已退场），
# 与退休前端的逐字节对拍对它没有判据意义 → 显式 SKIP（计数可见，不静默吞掉）。
QOTC_ONLY_MARK = 'qotc-only'


def is_qotc_only(path):
    try:
        with io.open(path, encoding='utf-8') as f:
            head = f.read(4096)
    except OSError:
        return False
    return QOTC_ONLY_MARK in head


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
LIR_PY = os.path.join(ROOT, 'qotc', 'tools', 'lir_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'lircmp')

PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
    'testing/gui/**/*.qot',
    'testing/bench/**/*.qot',
]


def collect():
    files = []
    for pat in PATTERNS:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def read(path, binary=False):
    mode = 'rb'
    with open(path, mode) as f:
        data = f.read()
    return data if binary else data.decode('utf-8', 'replace')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--stage', default='lower')
    ap.add_argument('--opt', action='store_true')
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--bin', action='store_true', help='QLIR 二进制对拍')
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 %s（先跑 qotc\\build.bat）' % QOTC)
        return 2
    os.makedirs(WORK, exist_ok=True)

    files = [p for p in collect() if args.filter in p.replace('\\', '/')]
    if args.limit:
        files = files[:args.limit]
    if not files:
        print('[FAIL] 没有匹配的语料')
        return 2

    passed = 0
    skipped = 0
    failed = []
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if is_qotc_only(path):
            skipped += 1
            print('SKIP %s（qotc-only 用例：Python 前端已退场）' % rel)
            continue
        ext = 'qlir' if args.bin else 'txt'
        out_py = os.path.join(WORK, 'py_%05d.%s' % (i, ext))
        out_cpp = os.path.join(WORK, 'cpp_%05d.%s' % (i, ext))
        has_req = False
        try:
            with open(path, encoding='utf-8') as f:
                has_req = 'require ' in f.read()
        except OSError:
            pass
        extra = ['--inline'] if has_req else []
        if args.opt:
            extra = extra + ['--opt']
        # 同一 WORK 目录下不同 stage 复用同名文件：先清，避免读到上一 stage 的产物
        for stale in (out_py, out_cpp):
            try:
                os.remove(stale)
            except OSError:
                pass
        py = subprocess.run([sys.executable, LIR_PY, '--in', path, '--out', out_py,
                             '--stage', args.stage] +
                            (['--binary'] if args.bin else []) + extra,
                            capture_output=True)
        cc = subprocess.run([QOTC, '--in=' + path,
                             '--emit=' + ('qlir' if args.bin else 'lir'),
                             '--out=' + out_cpp, '--no-color',
                             '--stage=' + args.stage] + extra, capture_output=True)
        py_ok = os.path.exists(out_py) and py.returncode == 0
        cc_ok = os.path.exists(out_cpp) and cc.returncode == 0
        if not py_ok and not cc_ok:
            passed += 1
            continue
        if not py_ok and cc_ok:
            if args.opt:
                skipped += 1
                continue
            failed.append(rel)
            print('FAIL %s (py fail rc=%d, cpp ok)' % (rel, py.returncode))
            continue
        if py_ok and not cc_ok:
            failed.append(rel)
            print('FAIL %s (cpp fail rc=%d) %s' %
                  (rel, cc.returncode, cc.stderr.decode('utf-8', 'replace')[:160].
                   replace('\n', ' ')))
            continue
        a = read(out_py, args.bin)
        b = read(out_cpp, args.bin)
        if args.bin:
            same = a == b
        else:
            same = a.strip('\n') == b.strip('\n')
        if same:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
            continue
        failed.append(rel)
        if args.bin:
            k = 0
            n = min(len(a), len(b))
            while k < n and a[k] == b[k]:
                k += 1
            print('FAIL %s (bin py=%d cpp=%d @%d)' % (rel, len(a), len(b), k))
            continue
        la = a.strip('\n').splitlines()
        lb = b.strip('\n').splitlines()
        for k in range(max(len(la), len(lb))):
            x = la[k] if k < len(la) else '<EOF>'
            y = lb[k] if k < len(lb) else '<EOF>'
            if x != y:
                print('FAIL %s 行 %d' % (rel, k + 1))
                print('  py : %s' % x)
                print('  cpp: %s' % y)
                break

    print()
    print('LIR 对拍（stage=%s%s）：PASS %d / FAIL %d / SKIP %d（共 %d）' %
          (args.stage, ', --opt' if args.opt else '', passed, len(failed),
           skipped, len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
