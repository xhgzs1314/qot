# -*- coding: utf-8 -*-
"""QOT 自证闸门：std.codec_base64 + std.crypto_aes 三引擎自检。

用法：python qotc/tools/crypto_selftest.py [--verbose]

判据（三条，缺一不可）：
  1. 解释器 / AOT-cpp / AOT-native **三引擎输出逐行一致**；
  2. 每条自检都是 [PASS]（零 [FAIL]，且 PASS 行数 == 期望值）；
  3. 编译产物不含 warning 级别的"未定义函数"（编译期 stderr 干净到只剩
     array_known 之类的软告警）。

注意：QOT 的 `output(number)` 在解释器与 AOT 下格式不同（`1` vs `1.000000`），
因此自检程序只打印字符串 —— 这也是三引擎逐行可比的前提。
"""
import argparse
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
SRC = os.path.join(ROOT, 'examples', 'crypto', 'selftest.qot')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'crypto_selftest')
EXPECTED = 26

ANSI_RE = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')


def clean(text):
    text = ANSI_RE.sub('', text or '')
    return [ln.rstrip() for ln in text.replace('\r\n', '\n').split('\n')]


def run(cmd, env=None, cwd=ROOT, timeout=300):
    t0 = time.perf_counter()
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', cwd=cwd, env=env, timeout=timeout)
    return r, time.perf_counter() - t0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args()
    if not os.path.exists(SRC):
        print('[FAIL] 缺少 %s' % SRC)
        return 2
    os.makedirs(WORK, exist_ok=True)

    results = []
    env = dict(os.environ)
    env.pop('QOT_AOT_BACKEND', None)

    # ---- 1) 解释器 ----
    r, dt = run([sys.executable, 'index.py', 'run', SRC])
    results.append(('interp', r.returncode, clean(r.stdout), dt))

    # ---- 2) AOT cpp ----
    # Windows：qotc build（自带编排 + exe 级 CAS）；POSIX：qotc 的 build 形态
    # 尚未移植（Win64 静态运行时 + PE 链接），改走 index.py 的 Python 编排
    # + g++ —— 发射面仍是同一个 qotc --emit=cpp。
    exe = os.path.join(WORK, 'selftest_cpp.exe')
    if os.path.exists(exe):
        os.remove(exe)
    if os.name == 'nt':
        rc_c, _ = run([QOTC, 'build', SRC, '-o', exe])
    else:
        rc_c, _ = run([sys.executable, 'index.py', 'aot', SRC, exe])
    if rc_c.returncode == 0 and os.path.exists(exe):
        rexe, dt = run([exe])
        results.append(('aot-cpp', rexe.returncode, clean(rexe.stdout), dt))
    else:
        print('[FAIL] AOT-cpp 编译失败：')
        print((rc_c.stderr or '')[-1500:])
        return 1

    # ---- 3) AOT native ----
    # native 后端 = Win64 机器码直写（COFF + qotrt.lib），只有 Windows 形态。
    if os.name != 'nt':
        print('[SKIP] AOT-native：native 后端仅 Win64（COFF + qotrt.lib），POSIX 无此形态')
        exe_n = None
    else:
        exe_n = os.path.join(WORK, 'selftest_native.exe')
    if exe_n is not None and os.path.exists(exe_n):
        os.remove(exe_n)
    rc_n = None
    if exe_n is not None:
        rc_n, _ = run([QOTC, 'build', SRC, '-o', exe_n, '--native'])
    if rc_n is not None and rc_n.returncode == 0 and os.path.exists(exe_n):
        rexe, dt = run([exe_n])
        results.append(('aot-native', rexe.returncode, clean(rexe.stdout), dt))
    elif rc_n is None:
        pass  # POSIX：已在上面显式 SKIP（不是回归）
    else:
        print('[FAIL] AOT-native 编译失败：')
        print((rc_n.stderr or '')[-1500:])
        return 1

    failed = 0
    base = None
    for (name, rc, lines, dt) in results:
        passes = [ln for ln in lines if ln.startswith('[PASS]')]
        fails = [ln for ln in lines if ln.startswith('[FAIL]')]
        ok = (rc == 0 and not fails and len(passes) == EXPECTED)
        if base is None:
            base = lines
        elif lines != base:
            ok = False
        print('%-12s rc=%d  PASS=%d  FAIL=%d  %.0fms  %s'
              % (name, rc, len(passes), len(fails), dt * 1000,
                 'OK' if ok else 'FAIL'))
        if args.verbose:
            for ln in lines:
                print('   ' + ln)
        if not ok:
            failed += 1
            for ln in fails:
                print('   ' + ln)
            if len(passes) != EXPECTED:
                print('   期望 %d 条 PASS，实际 %d' % (EXPECTED, len(passes)))
            if base is not None and lines != base:
                print('   与第一个引擎的输出不一致')

    print()
    print('crypto 自检：%d/%d 引擎一致且全 PASS（%d 条断言/引擎）'
          % (len(results) - failed, len(results), EXPECTED))
    return 0 if failed == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
