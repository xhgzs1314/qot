# -*- coding: utf-8 -*-
"""require 内联对拍：Python inline_requires vs qotc --emit=merged（逐字节）。

用法：python qotc/tools/cmp_inline.py [--filter=...] [--verbose]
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
INLINE_PY = os.path.join(ROOT, 'qotc', 'tools', 'inline_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'inlinecmp')

# 只跑含 require 的文件（其余为恒等变换，已由 AST/诊断对拍覆盖）；
# 另加 std/ 与 examples/ 的全量。
PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
    'testing/modules/**/*.qot',
]


def collect():
    files = []
    for pat in PATTERNS:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def has_require(path):
    try:
        with open(path, encoding='utf-8') as f:
            return 'require ' in f.read()
    except OSError:
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--all', action='store_true', help='不过滤 require（全量）')
    args = ap.parse_args()
    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2
    os.makedirs(WORK, exist_ok=True)

    files = [p for p in collect() if args.filter in p.replace('\\', '/')]
    if not args.all:
        files = [p for p in files if has_require(p)]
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
        py_out = os.path.join(WORK, 'py_%05d.txt' % i)
        cc_out = os.path.join(WORK, 'cpp_%05d.txt' % i)
        subprocess.run([sys.executable, INLINE_PY, path, py_out], capture_output=True)
        subprocess.run([QOTC, '--in=' + path, '--emit=merged', '--out=' + cc_out],
                       capture_output=True)
        if not os.path.exists(py_out) or not os.path.exists(cc_out):
            failed.append(rel)
            print('FAIL %s (missing output)' % rel)
            continue
        with open(py_out, 'rb') as f:
            a = f.read()
        with open(cc_out, 'rb') as f:
            b = f.read()
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
        else:
            failed.append(rel)
            print('FAIL %s (py=%d cpp=%d bytes)' % (rel, len(a), len(b)))
            # 首个差异
            n = min(len(a), len(b))
            k = 0
            while k < n and a[k] == b[k]:
                k += 1
            lo = max(0, k - 80)
            print('  字符偏移 %d' % k)
            print('  py : %r' % a[lo:k + 160])
            print('  cpp: %r' % b[lo:k + 160])

    print()
    print('内联对拍：PASS %d / FAIL %d（共 %d）' % (passed, len(failed), len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
