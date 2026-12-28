# -*- coding: utf-8 -*-
"""浮点 repr 对拍：Python repr(float) vs qotc pyReprDouble。

用法：python qotc/tools/cmp_pyfmt.py [count]

背景：C 源发射（_cd 用 %.17g）与 .qtc 常量都依赖浮点格式化；这里先钉死
Python repr 的 shortest + 定点/指数切换规则，后续阶段才有逐字节基础。
"""
import os
import random
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'pyfmt')


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 20000
    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 qotc.exe')
        return 2
    os.makedirs(WORK, exist_ok=True)

    vals = [0.0, -0.0, 1.0, -1.0, 0.5, 1.5, 100.0, 0.0001, 0.00001, 1e15, 1e16,
            1e17, 1e-3, 1e-4, 3.141592653589793, 2.2250738585072014e-308,
            5e-324, 1.7976931348623157e308, float('inf'), float('-inf'),
            float('nan')]
    rng = random.Random(20261122)
    for _ in range(count):
        bits = rng.getrandbits(64)
        vals.append(struct.unpack('<d', struct.pack('<Q', bits))[0])

    bits_lines = []
    for v in vals:
        bits = struct.unpack('<Q', struct.pack('<d', v))[0]
        bits_lines.append('%016x\n' % bits)
    in_path = os.path.join(WORK, 'bits.txt')
    out_path = os.path.join(WORK, 'out.txt')
    with open(in_path, 'w', encoding='ascii', newline='') as f:
        f.writelines(bits_lines)

    rc = subprocess.run([QOTC, '--selftest=pyfmt', '--in=' + in_path,
                         '--out=' + out_path], capture_output=True)
    if rc.returncode != 0:
        print('[FAIL] qotc selftest rc=%d stderr=%s'
              % (rc.returncode, rc.stderr.decode('utf-8', 'replace')))
        return 2

    with open(out_path, 'r', encoding='utf-8') as f:
        got = [line.rstrip('\n').split('\t', 1) for line in f if line.strip()]

    bad = 0
    for i, (hexbits, repr_cpp) in enumerate(got):
        v = struct.unpack('<d', struct.pack('<Q', int(hexbits, 16)))[0]
        want = repr(v)
        if repr_cpp != want:
            bad += 1
            if bad <= 10:
                print('DIFF bits=%s py=%r cpp=%r' % (hexbits, want, repr_cpp))
    print('浮点 repr 对拍：PASS %d / FAIL %d（共 %d）'
          % (len(got) - bad, bad, len(got)))
    return 0 if bad == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
