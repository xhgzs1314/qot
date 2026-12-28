# -*- coding: utf-8 -*-
"""Python 侧 require 内联合并基线（逐字节对拍用）。

用法：python qotc/tools/inline_py.py <in.qot> <out.txt>
"""
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, HERE)

from require_inliner import inline_requires  # noqa: E402


def main():
    text = inline_requires(sys.argv[1])
    with open(sys.argv[2], 'w', encoding='utf-8', newline='') as f:
        f.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
