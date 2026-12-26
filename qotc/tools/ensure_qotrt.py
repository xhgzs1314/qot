#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""按需重编 qotc/runtime/qotrt.lib（--native 链接必需）。

为什么需要：qotrt.lib 是 qot_aot_runtime.h + qot_tls.h 的一次性预编产物，
`qotc build --native` 把它和生成的 .s 一起链接。**改了运行时头却没重编这个库**
时，--native 产物会链接到旧符号/旧逻辑 —— 症状是「C++ 后端对、--native 不对」
（或者直接 undefined reference）。build.bat 以前不做这一步，这里按内容 hash
补上：头没变就秒过，变了才重编（与 qot_cache.ensure_runtime_lib 同一组 flags）。

用法：python qotc/tools/ensure_qotrt.py [--force]
退出码：0 = 库已就绪；非 0 = 工具链失败（build.bat 应当停）。
"""
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RT_DIR = os.path.join(ROOT, 'qotc', 'runtime')
WIN = sys.platform == 'win32'
LIB = os.path.join(RT_DIR, 'qotrt.lib' if WIN else 'libqotrt.a')
OBJ = os.path.join(RT_DIR, 'qotrt_lib.o')
STAMP = os.path.join(RT_DIR, 'qotrt_lib.stamp')
CPP = os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qotrt_lib.cpp')
HDRS = [
    os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_tls.h'),
]
FLAGS = ['-std=c++17', '-O2', '-finput-charset=utf-8', '-w']
if not WIN:
    # Linux 运行时链接系统 OpenSSL（见 qot_aot_runtime.h 的 POSIX TLS 分支）
    FLAGS += ['-I/usr/include']


def digest():
    h = hashlib.sha256()
    h.update('|'.join(FLAGS).encode('utf-8'))
    for p in [CPP] + HDRS:
        with open(p, 'rb') as f:
            h.update(f.read())
    return h.hexdigest()[:32]


def find_ar(gxx):
    cand = os.path.join(os.path.dirname(gxx), 'ar.exe')
    if os.path.exists(cand):
        return cand
    cand = os.path.join(os.path.dirname(gxx), 'ar')
    if os.path.exists(cand):
        return cand
    return 'ar'


def main():
    force = '--force' in sys.argv
    os.makedirs(RT_DIR, exist_ok=True)
    want = digest()
    if not force and os.path.exists(LIB) and os.path.exists(STAMP):
        try:
            with open(STAMP, encoding='utf-8') as f:
                have = f.read().strip()
        except OSError:
            have = ''
        if have == want:
            print('qotrt.lib 已是最新（%s）' % want[:12])
            return 0

    gxx = shutil.which('g++') or 'g++'
    print('重编 qotrt.lib（运行时头已变更）…')
    r = subprocess.run([gxx] + FLAGS + ['-c', CPP, '-o', OBJ],
                       cwd=ROOT, capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    if r.returncode != 0 or not os.path.exists(OBJ):
        sys.stderr.write('qotrt.lib 编译失败(rc=%s):\n%s\n'
                         % (r.returncode, (r.stderr or '')[-2000:]))
        return 1
    if os.path.exists(LIB):
        os.remove(LIB)
    ar = find_ar(gxx)
    r = subprocess.run([ar, 'rcs', LIB, OBJ], cwd=ROOT, capture_output=True,
                       text=True, encoding='utf-8', errors='replace')
    if r.returncode != 0 or not os.path.exists(LIB):
        sys.stderr.write('qotrt.lib 打包失败(rc=%s):\n%s\n'
                         % (r.returncode, (r.stderr or '')[-800:]))
        return 1
    with open(STAMP, 'w', encoding='utf-8', newline='\n') as f:
        f.write(want + '\n')
    print('[OK] %s（%d KB）' % (LIB, os.path.getsize(LIB) // 1024))
    return 0


if __name__ == '__main__':
    sys.exit(main())
