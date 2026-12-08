# -*- coding: utf-8 -*-
"""编译管线零回归复跑器：旧 qotc vs 新 qotc，--emit=* 各阶段产物逐字节对比。

用法：
  python testing/tools/emit_diff.py --old <旧 qotc> [--new <新 qotc>]

对比面：**产物字节 + stdout + 退出码**。
不比较 stderr —— 诊断级别（`[警告]`→`[错误]`）与错误码是按
`qot_error_contract.h` 修正的，允许不同；产物与退出码不允许。

覆盖：tokens/ast/astopt/qtc/cpp/asm/merged × 4 组选项 + lir × 8 个 stage × 2 组选项
= 每个源文件 22 次对比（线程池并发，各自用独立临时文件名）。

怎么拿到旧二进制：
  git stash && 重编译 → 另存；或 `git worktree add ../old 012ea4e` 后在那边 build。

临时产物落 build/_emit/（可随时整体删掉，脚本每次用独立文件名所以不需要清理）。
"""
import argparse
import glob
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TMP = os.path.join(ROOT, 'build', '_emit')
ANSI = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')


def norm(b):
    return ANSI.sub('', b.decode('utf-8', 'replace')).replace('\r\n', '\n').replace('\\', '/')


def run(exe, args, out):
    p = subprocess.run([exe] + args, capture_output=True, cwd=ROOT)
    data = b''
    if os.path.exists(out) and os.path.isfile(out):
        data = open(out, 'rb').read()
    return (p.returncode, norm(p.stdout), data)


def default_new():
    for nm in ('qotc.exe', 'qotc'):
        p = os.path.join(ROOT, 'qotc', nm)
        if os.path.exists(p):
            return p
    return os.path.join(ROOT, 'qotc', 'qotc.exe')


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--old', required=True, help='旧 qotc 二进制（对照基线）')
    ap.add_argument('--new', default=default_new(), help='新 qotc 二进制（缺省 qotc/qotc[.exe]）')
    ap.add_argument('--jobs', type=int, default=8)
    a = ap.parse_args(argv)
    old = a.old if os.path.isabs(a.old) else os.path.join(ROOT, a.old)
    new = a.new if os.path.isabs(a.new) else os.path.join(ROOT, a.new)
    for p in (old, new):
        if not os.path.exists(p):
            print('[错误] 找不到二进制: %s' % p, file=sys.stderr)
            return 2

    os.makedirs(TMP, exist_ok=True)
    srcs = []
    for d in ('native', 'syntax', 'sema', 'interp', 'module'):
        srcs += sorted(glob.glob(os.path.join(ROOT, 'testing', 'cases', d, '*.qot')))

    plans = []
    for emit in ('tokens', 'ast', 'astopt', 'qtc', 'cpp', 'asm', 'merged'):
        for extra in ([], ['--sema'], ['--opt'], ['--opt', '--inline']):
            plans.append((emit, extra, []))
    for st in ('lower', 'inline', 'promote', 'f64', 'peeph', 'unbox', 'passes', 'ssa'):
        plans.append(('lir', [], ['--stage=' + st]))
        plans.append(('lir', ['--opt'], ['--stage=' + st]))

    tasks = []
    for si, src in enumerate(srcs):
        for pi, (emit, extra, tail) in enumerate(plans):
            tasks.append((os.path.relpath(src, ROOT), si, pi, emit, extra, tail))

    def one(t):
        rel, si, pi, emit, extra, tail = t
        tag = '%d_%d' % (si, pi)
        oa = os.path.join(TMP, 'a_%s.%s' % (tag, emit))
        ob = os.path.join(TMP, 'b_%s.%s' % (tag, emit))
        aa = ['--in=' + rel, '--emit=' + emit, '--out=' + oa] + extra + tail
        ba = ['--in=' + rel, '--emit=' + emit, '--out=' + ob] + extra + tail
        x = run(old, aa, oa)
        y = run(new, ba, ob)
        if x[0] != y[0] or x[1] != y[1] or x[2] != y[2]:
            return (rel, emit, extra + tail, x[0], y[0], len(x[2]), len(y[2]))
        return None

    diffs = []
    with ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        for k, r in enumerate(ex.map(one, tasks)):
            if r:
                diffs.append(r)
                if len(diffs) <= 12:
                    print('[DIFF] %-40s emit=%-8s %s rc=%s/%s bytes=%s/%s'
                          % (r[0], r[1], ' '.join(r[2]), r[3], r[4], r[5], r[6]),
                          flush=True)
            if (k + 1) % 800 == 0:
                print('  ... %d/%d checks' % (k + 1, len(tasks)), flush=True)
    print('cases=%d checks=%d diffs=%d' % (len(srcs), len(tasks), len(diffs)))
    return 1 if diffs else 0


if __name__ == '__main__':
    sys.exit(main())
