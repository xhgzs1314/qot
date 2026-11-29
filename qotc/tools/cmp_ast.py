# -*- coding: utf-8 -*-
"""AST 对拍驱动：Python QotPlyParser vs qotc --emit=ast。

用法：
    python qotc/tools/cmp_ast.py
    python qotc/tools/cmp_ast.py --filter=native --verbose
    python qotc/tools/cmp_ast.py --no-line      # 忽略行号（debug 用）

约定：双方解析失败都输出 #ERROR（内容归一化后比较），算 PASS。
退出码：0 全一致 / 1 有差异 / 2 基建缺失。
"""
import argparse
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
DUMP_PY = os.path.join(ROOT, 'qotc', 'tools', 'dump_ast.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'astcmp')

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


def normalize(text):
    lines = [ln for ln in text.splitlines() if ln.strip()]
    if len(lines) == 1 and lines[0].startswith('#ERROR'):
        return ['#ERROR']
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--no-line', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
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
    failed = []
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        out_py = os.path.join(WORK, 'py_%05d.txt' % i)
        out_cpp = os.path.join(WORK, 'cpp_%05d.txt' % i)
        py_cmd = [sys.executable, DUMP_PY, '--in', path, '--out', out_py]
        if args.no_line:
            py_cmd.append('--no-line')
        subprocess.run(py_cmd, capture_output=True)
        subprocess.run([QOTC, '--in=' + path, '--emit=ast', '--out=' + out_cpp,
                        '--no-color'], capture_output=True)
        if not os.path.exists(out_py) or not os.path.exists(out_cpp):
            failed.append((rel, ('<missing>', 'py=%s cpp=%s'
                                 % (os.path.exists(out_py), os.path.exists(out_cpp)))))
            print('FAIL %s (missing output)' % rel)
            continue
        with open(out_py, 'rb') as f:
            py = f.read().decode('utf-8', 'replace')
        with open(out_cpp, 'rb') as f:
            cpp = f.read().decode('utf-8', 'replace')
        a = normalize(py)
        b = normalize(cpp)
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
        else:
            # 首个差异位置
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
                # AST dump 是长单行：定位首个差异字符并打印上下文。
                x, y = d[1], d[2]
                k = 0
                while k < len(x) and k < len(y) and x[k] == y[k]:
                    k += 1
                lo = max(0, k - 120)
                print('  行 %d 字符 %d' % (d[0], k))
                print('  py : ...%s...' % x[lo:k + 160])
                print('  cpp: ...%s...' % y[lo:k + 160])

    print()
    print('AST 对拍：PASS %d / FAIL %d（共 %d）' % (passed, len(failed), len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
