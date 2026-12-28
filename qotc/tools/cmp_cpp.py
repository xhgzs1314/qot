# -*- coding: utf-8 -*-
"""C 源对拍：Python lir_cgen.generate() vs qotc --emit=cpp（逐字节）。

用法：
    python qotc/tools/cmp_cpp.py [--cases=all|native|syntax|...] [--opt] [--dll]
                                 [--filter=...] [--verbose] [--limit=N]
    python qotc/tools/cmp_cpp.py --split        :: 切分 TU 包（多文件逐字节）

约定：
  * 两侧都失败 → PASS（错误路径一致）；
  * Python 侧 #CGENFAIL 而 qotc 也失败 → PASS；
  * --opt 时 Python astcomopt 崩溃的用例 → SKIP（D-A2 既有缺口）。
"""
import argparse
import glob
import io
import os
import shutil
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
CGEN_PY = os.path.join(ROOT, 'qotc', 'tools', 'cgen_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'cppcmp')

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


# ---------------------------------------------------------------- F-EXDEPTH 偏差
# 着陆点摘除层数口径：qotc 用 min(线性深度差, 运行期深度差)（lir.runtimeDepths），
# 退休的 Python 发射器只用线性深度差。差别只在「冷块被块布局排到 TRY_POP 之后」
# 的形态上出现 —— 旧口径会多摘一层着陆点（把本不该摘的外层 handler 摘掉）。
# 这些文件的输出与 golden 逐行一致（多摘的那层在语料形态下恰好幂等），所以对拍
# 只允许「qotc 少摘若干层」这一种差异，**其他任何字节差异仍然 FAIL**。
EXDEPTH_FILES = (
    'testing/cases/native/try_basic.qot',
    'testing/cases/native/try_control_flow.qot',
)

_LANDING_LINE_RE = None


def strip_landing_lines(data, rel):
    """仅对登记文件：去掉 `qotrt_landings = X.prev;` 整行后再比对。"""
    global _LANDING_LINE_RE
    import re
    if _LANDING_LINE_RE is None:
        _LANDING_LINE_RE = re.compile(rb'^[ \t]*qotrt_landings = [A-Za-z0-9_]+\.prev;[ \t]*\r?\n',
                                      re.MULTILINE)
    return _LANDING_LINE_RE.sub(b'', data)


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
    x = la[line] if line < len(la) else '<EOF>'
    y = lb[line] if line < len(lb) else '<EOF>'
    print('  py : %s' % x)
    print('  cpp: %s' % y)


def compare_split(rel, dir_py, dir_cpp):
    names_py = sorted(os.listdir(dir_py))
    names_cpp = sorted(os.listdir(dir_cpp))
    if names_py != names_cpp:
        print('FAIL %s (TU 集合不同: py=%r cpp=%r)' % (rel, names_py, names_cpp))
        return False
    for nm in names_py:
        a = read_bytes(os.path.join(dir_py, nm))
        b = read_bytes(os.path.join(dir_cpp, nm))
        if a != b:
            diff_report('%s/%s' % (rel, nm), a, b)
            return False
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', default='all')
    ap.add_argument('--opt', action='store_true')
    ap.add_argument('--dll', action='store_true')
    ap.add_argument('--split', action='store_true')
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 %s（先跑 qotc\\build.bat）' % QOTC)
        return 2
    # 每个模式独立工作区 + 每次运行唯一子目录：并行跑 --opt/--dll/--split 时不
    # 互相踩踏；也不做整树删除（几百个文件会触发环境的批量删除护栏并挂住）。
    mode = ('split' if args.split else 'single') + ('_opt' if args.opt else '') + \
           ('_dll' if args.dll else '')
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
    skipped = 0
    failed = []
    skipped = 0
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if is_qotc_only(path):
            skipped += 1
            print('SKIP %s（qotc-only 用例：Python 前端已退场）' % rel)
            continue
        try:
            with open(path, encoding='utf-8') as f:
                has_req = 'require ' in f.read()
        except OSError:
            has_req = False
        extra = ['--inline'] if has_req else []
        if args.opt:
            extra = extra + ['--opt']
        if args.dll:
            extra = extra + ['--dll']
        if args.split:
            out_py = os.path.join(work, 'py_%05d' % i)
            out_cpp = os.path.join(work, 'cpp_%05d' % i)
            for d in (out_py, out_cpp):
                if os.path.isdir(d):
                    shutil.rmtree(d, ignore_errors=True)
            os.makedirs(out_py, exist_ok=True)
            py = subprocess.run([sys.executable, CGEN_PY, '--in', path, '--out', out_py,
                                 '--split'] + extra, capture_output=True)
            cc = subprocess.run([QOTC, '--in=' + path, '--emit=cppsplit',
                                 '--out=' + out_cpp, '--no-color'] + extra,
                                capture_output=True)
        else:
            out_py = os.path.join(work, 'py_%05d.cpp' % i)
            out_cpp = os.path.join(work, 'cpp_%05d.cpp' % i)
            py = subprocess.run([sys.executable, CGEN_PY, '--in', path, '--out', out_py] +
                                extra, capture_output=True)
            cc = subprocess.run([QOTC, '--in=' + path, '--emit=cpp', '--out=' + out_cpp,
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
            continue
        if py_ok and not cc_ok:
            failed.append(rel)
            print('FAIL %s (cpp fail rc=%d) %s' %
                  (rel, cc.returncode,
                   cc.stderr.decode('utf-8', 'replace')[:200].replace('\n', ' ')))
            continue
        if args.split:
            if compare_split(rel, out_py, out_cpp):
                passed += 1
                if args.verbose:
                    print('PASS %s' % rel)
            else:
                failed.append(rel)
            continue
        a = read_bytes(out_py)
        b = read_bytes(out_cpp)
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
            continue
        if rel.replace('\\', '/') in EXDEPTH_FILES:
            if strip_landing_lines(a, rel) == strip_landing_lines(b, rel):
                passed += 1
                print('PASS %s（F-EXDEPTH 偏差：qotc 少摘着陆点，其余逐字节一致）' % rel)
                continue
        failed.append(rel)
        diff_report(rel, a, b)

    print()
    print('C 源对拍（cases=%s%s%s%s）：PASS %d / FAIL %d / SKIP %d（共 %d）' %
          (args.cases, ', --opt' if args.opt else '', ', --dll' if args.dll else '',
           ', split' if args.split else '', passed, len(failed), skipped, len(files)))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
