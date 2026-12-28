# -*- coding: utf-8 -*-
"""P6.5 闸门：qotc 独立产 exe（--emit=exe）vs index.py 生产链 逐字节/行为对拍。

用法：python qotc/tools/parity_exe.py [--cases=...] [--verbose]

口径：
  * 两侧同 flag（QOT_CACHE=off 全冷；静态链接；确定性链接 flags 一致）。
  * 强断言 = exe 逐字节一致（K3 确定性：同输入同 flag 必同字节）。
  * 兜底 = 行为一致（normalize 后逐行；GUI 程序只编不跑——窗口铁律）。
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'parity_exe')
CASES = os.path.join(ROOT, 'testing', 'cases', 'native')
GUI_CASES = os.path.join(ROOT, 'testing', 'gui')

DEFAULT = ['t01_arith', 't04_fib', 't05_float', 't07_array', 't08_dict',
           't16_inline_const_group', 'try_basic', 'try_control_flow',
           'unbox_call_numeric', 'clo_counter', 'std_text', 'expr_ternary']

ANSI_RE = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')


def normalize(text):
    text = ANSI_RE.sub('', text or '')
    text = text.replace('\r\n', '\n').replace('\r', '\n')
    lines = [ln.rstrip() for ln in text.split('\n')]
    return [ln for ln in lines if ln.strip()]


def file_hash(path):
    import hashlib
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def build_via_index(src, out, native):
    env = dict(os.environ)
    env['QOT_CACHE'] = 'off'
    if native:
        env['QOT_AOT_BACKEND'] = 'native'
    else:
        env.pop('QOT_AOT_BACKEND', None)
    r = subprocess.run([sys.executable, 'index.py', 'aot', src, out],
                       capture_output=True, text=True, encoding='utf-8',
                       errors='replace', cwd=ROOT, env=env)
    return r.returncode == 0 and os.path.exists(out), (r.stderr or '')[-300:]


def build_via_qotc(src, out, native):
    cmd = [QOTC, '--in=' + src, '--emit=exe', '--out=' + out, '--no-color']
    if native:
        cmd.append('--native')
    env = dict(os.environ)
    env.pop('QOT_AOT_BACKEND', None)
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', cwd=ROOT, env=env)
    return r.returncode == 0 and os.path.exists(out), (r.stderr or '')[-300:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', default=','.join(DEFAULT))
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args()
    os.makedirs(WORK, exist_ok=True)
    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2

    passed = 0
    failed = []
    names = [x for x in args.cases.split(',') if x]
    for name in names:
        src = os.path.join(CASES, name + '.qot')
        if not os.path.exists(src):
            failed.append((name, 'missing case'))
            continue
        for native in (False, True):
            tag = 'native' if native else 'cpp'
            a = os.path.join(WORK, '%s_%s_index.exe' % (name, tag))
            b = os.path.join(WORK, '%s_%s_qotc.exe' % (name, tag))
            for p in (a, b):
                if os.path.exists(p):
                    os.remove(p)
            ok_a, err_a = build_via_index(src, a, native)
            ok_b, err_b = build_via_qotc(src, b, native)
            if not (ok_a and ok_b):
                failed.append((name, '%s 构建失败 index=%s qotc=%s (%s | %s)'
                               % (tag, ok_a, ok_b, err_a, err_b)))
                continue
            byte_eq = file_hash(a) == file_hash(b)
            ra = subprocess.run([a], capture_output=True, timeout=60)
            rb = subprocess.run([b], capture_output=True, timeout=60)
            out_eq = (normalize(ra.stdout.decode('utf-8', 'replace')) ==
                      normalize(rb.stdout.decode('utf-8', 'replace'))
                      and ra.returncode == rb.returncode)
            if byte_eq and out_eq:
                passed += 1
                print('PASS %-26s %-6s 字节一致' % (name, tag))
            elif out_eq:
                print('PASS %-26s %-6s 行为一致（字节不同：%s vs %s）'
                      % (name, tag, file_hash(a)[:12], file_hash(b)[:12]))
                passed += 1
            else:
                failed.append((name, '%s 行为不一致 rc=%s/%s'
                               % (tag, ra.returncode, rb.returncode)))

    # GUI 程序：只编不跑（窗口铁律），断言两侧都能链出产物。
    for name in ('gui_smoke',):
        src = os.path.join(GUI_CASES, name + '.qot')
        if not os.path.exists(src):
            continue
        a = os.path.join(WORK, '%s_gui_index.exe' % name)
        b = os.path.join(WORK, '%s_gui_qotc.exe' % name)
        ok_a, err_a = build_via_index(src, a, True)
        ok_b, err_b = build_via_qotc(src, b, True)
        if ok_a and ok_b:
            eq = file_hash(a) == file_hash(b)
            passed += 1
            print('PASS %-26s %-6s 链接成功%s' %
                  (name, 'gui', '（字节一致）' if eq else ''))
        else:
            failed.append((name, 'GUI 链接 index=%s qotc=%s (%s | %s)'
                           % (ok_a, ok_b, err_a, err_b)))

    print()
    print('qotc --emit=exe 对拍：PASS %d / FAIL %d' % (passed, len(failed)))
    for name, why in failed:
        print('  FAIL %s: %s' % (name, why))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
