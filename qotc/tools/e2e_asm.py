# -*- coding: utf-8 -*-
"""P5 端到端：qotc --emit=asm → g++ 汇编 → 链 qotrt.lib → 运行 vs golden。

用法：python qotc/tools/e2e_asm.py [--cases=t01_arith,t04_fib,...]

qotc 的 asm 与 Python generate_asm 已逐字节一致（cmp_asm 214/214），本工具
是行为面的最后闸门：证明 C++ 侧产物能走完整工具链产出正确 exe。
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'asme2e')
sys.path.insert(0, ROOT)

DEFAULT_CASES = ['t01_arith', 't04_fib', 't05_float', 't08_dict',
                 'try_basic', 't16_inline_const_group', 't07_array',
                 'try_control_flow', 'unbox_call_numeric', 'clo_counter']

ANSI_RE = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')


def normalize(text):
    """与 testing/run.py normalize 同款（native 口径 golden 的比较基准）。"""
    text = ANSI_RE.sub('', text or '')
    text = text.replace('\r\n', '\n').replace('\r', '\n')
    lines = [ln.rstrip() for ln in text.split('\n')]
    return [ln for ln in lines if ln.strip()]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', default=','.join(DEFAULT_CASES))
    args = ap.parse_args()
    os.environ.setdefault('QOT_CACHE', 'off')  # 全冷直通（K5 口径）

    import qot_cache

    os.makedirs(WORK, exist_ok=True)
    names = [x for x in args.cases.split(',') if x]
    passed = 0
    failed = []
    for name in names:
        qot = os.path.join(ROOT, 'testing', 'cases', 'native', name + '.qot')
        golden = os.path.join(ROOT, 'testing', 'golden', name + '.out')
        if not os.path.exists(qot):
            failed.append((name, 'missing case'))
            continue
        asm = os.path.join(WORK, name + '_native.s')
        obj = os.path.join(WORK, name + '_native.obj')
        exe = os.path.join(WORK, name + '_native.exe')
        # 1) qotc 全链 → asm
        r = subprocess.run([QOTC, '--in=' + qot, '--emit=asm', '--out=' + asm,
                            '--no-color'], capture_output=True)
        if r.returncode != 0:
            failed.append((name, 'qotc rc=%d %s' %
                           (r.returncode, r.stderr.decode('utf-8', 'replace')[:200])))
            continue
        # 2) 汇编 + 链接（qot_cache 冷路径，与生产同一工具链）
        asm_text = open(asm, encoding='utf-8').read()
        try:
            qot_cache.native_assemble_cached(asm_text, obj)
            # -lsecur32 -lcrypt32：TLS 客户端走 SChannel（与 cli_main 的 native
            # 链接参数同源；缺了它们 qotrt.lib 里的 qotrt_tls_* 就链接不过）。
            netlibs = ['-lws2_32', '-lsecur32', '-lcrypt32'] if os.name == 'nt' else []
            qot_cache.link_native(obj, exe, netlibs=netlibs)
        except Exception as e:  # noqa: BLE001
            failed.append((name, 'toolchain: %s' % e))
            continue
        # 3) 运行 vs golden（native 口径：normalize 后逐行）
        if not os.path.exists(golden):
            print('SKIP %s（无 golden）' % name)
            continue
        run = subprocess.run([exe], capture_output=True, timeout=60)
        want = normalize(open(golden, encoding='utf-8', errors='replace').read())
        got = normalize(run.stdout.decode('utf-8', 'replace'))
        if run.returncode == 0 and got == want:
            passed += 1
            print('PASS %s (%d 行)' % (name, len(got)))
        else:
            first_diff = next((i for i in range(max(len(got), len(want)))
                               if i >= len(got) or i >= len(want) or
                               got[i] != want[i]), -1)
            failed.append((name, 'rc=%d 行数 %d vs %d，首差行 %d' %
                           (run.returncode, len(got), len(want), first_diff)))
    print()
    print('端到端（qotc asm → exe vs golden）：PASS %d / FAIL %d' %
          (passed, len(failed)))
    for name, why in failed:
        print('  FAIL %s: %s' % (name, why))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
