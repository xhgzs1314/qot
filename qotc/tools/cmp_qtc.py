# -*- coding: utf-8 -*-
"""字节码对拍：Python _compile_to_qtc vs qotc --emit=qtc（逐字节）。

用法：
    python qotc/tools/cmp_qtc.py [--filter=...] [--verbose] [--all]
默认跳过含 class / macro / 协议 dunder 的用例（P2c-P2e 尚未接入）。
"""
import argparse
import glob
import io
import os
import re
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
QTC_PY = os.path.join(ROOT, 'qotc', 'tools', 'qtc_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'qtccmp')

PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
]

SKIP_PATTERNS = [
    re.compile(r'\bclass\s+\w+'),
    re.compile(r'\bmacro\s+\w+'),
    re.compile(r'\w+\!\s*\('),
    re.compile(r'__(add|eq|lt|index_get|index_set|to_str|for_keys|iter_len)__'),
]


def collect():
    files = []
    for pat in PATTERNS:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def should_skip(path):
    try:
        with open(path, encoding='utf-8') as f:
            text = f.read()
    except OSError:
        return True
    return any(p.search(text) for p in SKIP_PATTERNS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--all', action='store_true', help='不跳过 class/macro 用例')
    ap.add_argument('--opt', action='store_true', help='对拍 --opt（astcomopt）产物')
    args = ap.parse_args()
    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2
    os.makedirs(WORK, exist_ok=True)

    files = [p for p in collect() if args.filter in p.replace('\\', '/')]
    if not args.all:
        files = [p for p in files if not should_skip(p)]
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
        py_out = os.path.join(WORK, 'py_%05d.qtc' % i)
        cc_out = os.path.join(WORK, 'cpp_%05d.qtc' % i)
        has_req = False
        try:
            with open(path, encoding='utf-8') as f:
                has_req = 'require ' in f.read()
        except OSError:
            pass
        extra = ['--inline'] if has_req else []
        if args.opt:
            extra = extra + ['--opt']
        py = subprocess.run([sys.executable, QTC_PY, path, py_out] + extra,
                            capture_output=True)
        cc = subprocess.run([QOTC, '--in=' + path, '--emit=qtc', '--out=' + cc_out,
                             '--no-color'] + extra, capture_output=True)
        if py.returncode != 0 and cc.returncode != 0:
            passed += 1  # 两侧都失败：视为一致（P2 只看成功产物）
            continue
        if args.opt and py.returncode != 0 and cc.returncode == 0:
            # Python 的 astcomopt 会在「短 tuple」合法程序上崩溃（如只剩
            # `return;` 的函数、函数体被清空）—— qotc 侧按容错语义编译成功。
            # 崩溃不可复刻，记 SKIP（见 qotc/docs/deviations.md D-A2）。
            skipped += 1
            print('SKIP %s (py astcomopt crash)' % rel)
            continue
        if py.returncode != 0 or cc.returncode != 0:
            failed.append(rel)
            print('FAIL %s (py_rc=%d cpp_rc=%d) %s' %
                  (rel, py.returncode, cc.returncode,
                   cc.stderr.decode('utf-8', 'replace')[:160].replace('\n', ' ')))
            continue
        if not (os.path.exists(py_out) and os.path.exists(cc_out)):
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
            n = min(len(a), len(b))
            k = 0
            while k < n and a[k] == b[k]:
                k += 1
            lo = max(0, k - 24)
            print('FAIL %s (py=%d cpp=%d, 首个差异 @%d)' % (rel, len(a), len(b), k))
            print('  py : %r' % a[lo:k + 48])
            print('  cpp: %r' % b[lo:k + 48])

    print()
    print('.qtc 对拍：PASS %d / FAIL %d / SKIP %d（共 %d）' %
          (passed, len(failed), skipped, len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
