# -*- coding: utf-8 -*-
"""诊断对拍：Python parse+sema vs qotc --emit=ast --sema（比较 stderr 与退出码）。

用法：
    python qotc/tools/cmp_diag.py
    python qotc/tools/cmp_diag.py --filter=cases/syntax --verbose

归一化：去 ANSI、CRLF→LF、rstrip 行尾。路径两侧相同（同一 --in 参数）。
"""
import argparse
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
SEMA_PY = os.path.join(ROOT, 'qotc', 'tools', 'sema_py.py')

PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
]

ANSI = re.compile(r'\x1b\[[0-9;]*m')


def norm(text):
    text = ANSI.sub('', text)
    text = text.replace('\r\n', '\n').replace('\r', '\n')
    return [ln.rstrip() for ln in text.split('\n') if ln.strip()]


def collect():
    files = []
    for pat in PATTERNS:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2

    files = [p for p in collect() if args.filter in p.replace('\\', '/')]
    if args.limit:
        files = files[:args.limit]
    if not files:
        print('[FAIL] 没有匹配的语料')
        return 2

    passed = 0
    failed = []
    for path in files:
        rel = os.path.relpath(path, ROOT)
        py = subprocess.run([sys.executable, SEMA_PY, path], capture_output=True)
        cc = subprocess.run([QOTC, '--in=' + path, '--emit=ast', '--sema',
                             '--out=nul', '--no-color'], capture_output=True)
        a = norm(py.stderr.decode('utf-8', 'replace'))
        b = norm(cc.stderr.decode('utf-8', 'replace'))
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
        else:
            n = max(len(a), len(b))
            d = None
            for k in range(n):
                x = a[k] if k < len(a) else '<EOF>'
                y = b[k] if k < len(b) else '<EOF>'
                if x != y:
                    d = (k + 1, x, y)
                    break
            failed.append((rel, d))
            print('FAIL %s' % rel)
            if d:
                print('  stderr 行 %d' % d[0])
                print('  py : %s' % d[1][:300])
                print('  cpp: %s' % d[2][:300])

    print()
    print('诊断对拍：PASS %d / FAIL %d（共 %d）' % (passed, len(failed), len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
