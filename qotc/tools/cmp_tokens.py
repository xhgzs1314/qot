# -*- coding: utf-8 -*-
"""词法对拍驱动：Python token_char.Lexer vs qotc --emit=tokens。

用法：
    python qotc/tools/cmp_tokens.py                 # 全部语料
    python qotc/tools/cmp_tokens.py --filter=native # 路径子串过滤
    python qotc/tools/cmp_tokens.py --verbose       # 打印每个用例

退出码：0 = 全部一致；1 = 有差异；2 = 基建缺失（qotc.exe 未构建等）。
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
TOKENS_PY = os.path.join(ROOT, 'qotc', 'tools', 'tokens_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'tokcmp')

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


def first_diff(a_lines, b_lines):
    n = max(len(a_lines), len(b_lines))
    for i in range(n):
        a = a_lines[i] if i < len(a_lines) else '<EOF>'
        b = b_lines[i] if i < len(b_lines) else '<EOF>'
        if a != b:
            return i + 1, a.rstrip('\n'), b.rstrip('\n')
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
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
    skipped = 0
    failed = []
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if is_qotc_only(path):
            skipped += 1
            print('SKIP %s（qotc-only 用例：Python 前端已退场）' % rel)
            continue
        out_py = os.path.join(WORK, 'py_%05d.txt' % i)
        out_cpp = os.path.join(WORK, 'cpp_%05d.txt' % i)
        subprocess.run([sys.executable, TOKENS_PY, '--in', path, '--out', out_py],
                       capture_output=True)
        subprocess.run([QOTC, '--in=' + path, '--emit=tokens', '--out=' + out_cpp,
                        '--no-color'], capture_output=True)
        with open(out_py, 'rb') as f:
            py = f.read()
        with open(out_cpp, 'rb') as f:
            cpp = f.read()
        if py == cpp:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
        else:
            a = py.decode('utf-8', 'replace').splitlines(True)
            b = cpp.decode('utf-8', 'replace').splitlines(True)
            d = first_diff(a, b)
            failed.append((rel, d))
            print('FAIL %s' % rel)
            if d:
                print('  行 %d' % d[0])
                print('  py : %r' % d[1])
                print('  cpp: %r' % d[2])

    print()
    print('词法对拍：PASS %d / FAIL %d / SKIP %d（共 %d）'
          % (passed, len(failed), skipped, len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
