# -*- coding: utf-8 -*-
"""生成 TLS 大响应用例的载荷（确定性、位置相关，便于 sha256 对账）。

用法：
    python testing/tools/gen_tls_bulk.py <输出路径> [字节数]

载荷是「行号 + 固定串」的行序列：任何搬移/截断/重排都会让 sha256 不同，
因此能钉住 TLS 记录层的「一缓冲多记录」处理（EXTRA 前移不得覆盖已解明文）。
"""
import io
import os
import sys


def main():
    out = sys.argv[1]
    target = int(sys.argv[2]) if len(sys.argv) > 2 else 131072
    parts = []
    total = 0
    i = 0
    while total < target:
        line = '%06d|%s\n' % (i, 'qot' * 8)
        parts.append(line)
        total += len(line)
        i += 1
    data = ''.join(parts).encode('ascii')
    d = os.path.dirname(out)
    if d:
        os.makedirs(d, exist_ok=True)
    io.open(out, 'wb').write(data)
    print('[OK] %s (%d bytes)' % (out, len(data)))


if __name__ == '__main__':
    main()
