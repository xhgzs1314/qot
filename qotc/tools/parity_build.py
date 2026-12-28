# -*- coding: utf-8 -*-
"""闸门：`qotc build`（独立编排 + 内容寻址缓存）vs index.py 生产链。

用法：python qotc/tools/parity_build.py [--cases=a,b] [--verbose]

三种形态的判据（各有其物理上限，如实区分）：
  * 单 TU / native：**exe 逐字节一致**（K3 确定性：同输入同 flag 必同字节）
    + 运行输出/退出码一致 + 热编字节不变且明显更快。
  * split TU：exe 里嵌了 TU 源路径（GCC `.file`），Python 链用随机工作目录 →
    跨实现逐字节不可能；判据 = 行为一致 + **同实现冷编两次字节一致**
    （qotc 侧把编译 cwd 钉在相对名上，专为这条）。
  * dll：PE 头含真实时间戳、导出表含自身文件名 → 逐字节无意义；判据 =
    两侧都能编出、同尺寸、ctypes 可加载。
"""
import argparse
import ctypes
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import hashlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'parity_build')
CASES = os.path.join(ROOT, 'testing', 'cases', 'native')

DEFAULT = ['t01_arith', 't04_fib', 't05_float', 't07_array', 't08_dict',
           't16_inline_const_group', 'try_basic', 'try_control_flow',
           'unbox_call_numeric', 'clo_counter', 'std_text', 'expr_ternary']

ANSI_RE = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')


def normalize(text):
    text = ANSI_RE.sub('', text or '')
    text = text.replace('\r\n', '\n').replace('\r', '\n')
    return [ln.rstrip() for ln in text.split('\n') if ln.strip()]


def file_hash(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def run_exe(path):
    try:
        r = subprocess.run([path], capture_output=True, text=True, encoding='utf-8',
                           errors='replace', timeout=120)
        return r.returncode, normalize(r.stdout)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, [str(e)]


def build_qotc(src, out, native, cache_dir, verbose, extra=None):
    cmd = [QOTC, 'build', src, '-o', out]
    if native:
        cmd.append('--native')
    if verbose:
        cmd.append('-v')
    cmd.extend(extra or [])
    env = dict(os.environ)
    env['QOT_CACHE_DIR'] = cache_dir
    env.pop('QOT_AOT_BACKEND', None)
    t0 = time.perf_counter()
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', cwd=ROOT, env=env)
    return (r.returncode == 0 and os.path.exists(out),
            (r.stderr or '')[-400:], time.perf_counter() - t0)


def build_index(src, out, native, extra=None, dll=None):
    env = dict(os.environ)
    env['QOT_CACHE'] = 'off'
    if native:
        env['QOT_AOT_BACKEND'] = 'native'
    else:
        env.pop('QOT_AOT_BACKEND', None)
    cmd = [sys.executable, 'index.py', 'aot', src, out] + list(extra or [])
    if dll:
        cmd += ['--dll', dll]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', cwd=ROOT, env=env)
    return r.returncode == 0, (r.stderr or '')[-400:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', default=','.join(DEFAULT))
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 %s（先跑 qotc\\build.bat）' % QOTC)
        return 2
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK, exist_ok=True)
    cache_dir = os.path.join(WORK, 'cache')

    jobs = []
    for name in [x for x in args.cases.split(',') if x]:
        src = os.path.join(CASES, name + '.qot')
        if not os.path.exists(src):
            print('SKIP 缺文件 %s' % src)
            continue
        jobs.append((name, src))

    passed = 0
    failed = []

    print('--- 单 TU / native：逐字节 + 行为 ---')
    for (name, src) in jobs:
        for native in (False, True):
            mode = 'native' if native else 'cpp'
            out_q = os.path.join(WORK, '%s_%s_qotc.exe' % (name, mode))
            out_i = os.path.join(WORK, '%s_%s_index.exe' % (name, mode))
            ok1, err1, _t1 = build_qotc(src, out_q, native, cache_dir, args.verbose)
            ok2, err2 = build_index(src, out_i, native)
            if not ok1 or not ok2:
                failed.append('%s/%s build(qotc=%s index=%s)' % (name, mode, ok1, ok2))
                print('FAIL %s/%s  qotc=%s %s | index=%s %s' %
                      (name, mode, ok1, err1.replace('\n', ' '),
                       ok2, err2.replace('\n', ' ')))
                continue
            hq, hi = file_hash(out_q), file_hash(out_i)
            if hq != hi:
                failed.append('%s/%s bytes' % (name, mode))
                print('FAIL %s/%s 字节不一致 qotc=%s index=%s'
                      % (name, mode, hq[:12], hi[:12]))
                continue
            rq, oq = run_exe(out_q)
            ri, oi = run_exe(out_i)
            if rq != ri or oq != oi:
                failed.append('%s/%s run' % (name, mode))
                print('FAIL %s/%s 运行不一致 rc=%s/%s' % (name, mode, rq, ri))
                continue
            passed += 1
            if args.verbose:
                print('PASS %s/%s' % (name, mode))

    print('--- 热编（缓存命中）---')
    for (name, src) in jobs[:4]:
        for native in (False, True):
            mode = 'native' if native else 'cpp'
            out_q = os.path.join(WORK, '%s_%s_warm.exe' % (name, mode))
            ok, err, dt = build_qotc(src, out_q, native, cache_dir, args.verbose)
            if not ok:
                failed.append('%s/%s warm' % (name, mode))
                print('FAIL %s/%s 热编失败 %s' % (name, mode, err.replace('\n', ' ')))
                continue
            cold = os.path.join(WORK, '%s_%s_qotc.exe' % (name, mode))
            if file_hash(out_q) != file_hash(cold):
                failed.append('%s/%s warm-bytes' % (name, mode))
                print('FAIL %s/%s 热编字节与冷编不同' % (name, mode))
                continue
            passed += 1
            if args.verbose:
                print('PASS %s/%s warm %.0fms' % (name, mode, dt * 1000))
            if dt > 3.0:
                failed.append('%s/%s warm-slow' % (name, mode))
                print('FAIL %s/%s 热编耗时 %.1fs（应远小于冷编）'
                      % (name, mode, dt))

    print('--- split TU：行为 + 确定性 ---')
    split_cases = [('logstat', os.path.join(ROOT, 'examples', 'logstat', 'main.qot'))]
    for (name, src) in split_cases:
        if not os.path.exists(src):
            print('SKIP 缺文件 %s' % src)
            continue
        a = os.path.join(WORK, 'split_a.exe')
        b = os.path.join(WORK, 'split_b.exe')
        ok, err, dt = build_qotc(src, a, False, cache_dir, args.verbose,
                                 ['--split', '--no-cache', '-j', '4'])
        if not ok:
            failed.append('split/%s build' % name)
            print('FAIL split/%s 构建失败 %s' % (name, err.replace('\n', ' ')))
            continue
        ok2, err2, _ = build_qotc(src, b, False, cache_dir, args.verbose, ['--split'])
        if not ok2 or file_hash(a) != file_hash(b):
            failed.append('split/%s determinism' % name)
            print('FAIL split/%s 冷编两次不一致（或第二次失败）' % name)
            continue
        ra, oa = run_exe(a)
        rb, ob = run_exe(b)
        if ra != rb or oa != ob:
            failed.append('split/%s run' % name)
            print('FAIL split/%s 运行不一致' % name)
            continue
        # 与 Python 链行为对齐（字节不可比：见文件头注释）
        out_i = os.path.join(WORK, 'split_index.exe')
        ok3, _ = build_index(src, out_i, False, ['--split-tu'])
        if not ok3:
            failed.append('split/%s index' % name)
            print('FAIL split/%s Python 链构建失败' % name)
            continue
        ri, oi = run_exe(out_i)
        if ri != ra or oi != oa:
            failed.append('split/%s behavior-vs-index' % name)
            print('FAIL split/%s 与 Python 链行为不一致' % name)
            continue
        passed += 2
        if args.verbose:
            print('PASS split/%s（确定性 + 行为）' % name)

    print('--- dll：可编 / 同尺寸 / 可加载 ---')
    dll_case = ('t01_arith', os.path.join(CASES, 't01_arith.qot'))
    if os.path.exists(dll_case[1]):
        name, src = dll_case
        da = os.path.join(WORK, 'dlla', 'app.dll')
        db = os.path.join(WORK, 'dllb', 'app.dll')
        ok, err, _ = build_qotc(src, da, False, cache_dir, args.verbose, ['--dll'])
        ok2, err2 = build_index(src, os.path.join(WORK, 'dllb', 'app.exe'), False,
                                dll=db)
        if not ok or not ok2:
            failed.append('dll/%s build' % name)
            print('FAIL dll/%s qotc=%s index=%s' % (name, ok, ok2))
        elif os.path.getsize(da) != os.path.getsize(db):
            failed.append('dll/%s size' % name)
            print('FAIL dll/%s 尺寸不一致 %d vs %d'
                  % (name, os.path.getsize(da), os.path.getsize(db)))
        elif da.endswith('.dll') and os.name == 'nt':
            try:
                ctypes.WinDLL(da)
                ctypes.WinDLL(db)
            except OSError as e:
                failed.append('dll/%s load' % name)
                print('FAIL dll/%s 加载失败 %s' % (name, e))
            else:
                passed += 1
                if args.verbose:
                    print('PASS dll/%s（同尺寸 + 双载）' % name)
        else:
            passed += 1

    total = passed + len(failed)
    print()
    print('build 对拍：PASS %d / FAIL %d（共 %d）' % (passed, len(failed), total))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
