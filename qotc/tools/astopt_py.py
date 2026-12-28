# -*- coding: utf-8 -*-
"""astcomopt 对拍基线：strip 后 AST + optimize_ast 的规范 dump。

用法：python qotc/tools/astopt_py.py --in x.qot --out x.ast [--inline]
输出与 `qotc --emit=astopt --out=x.ast` 逐字节一致（P2 收尾）。
"""
import argparse
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, ROOT)
sys.path.insert(0, HERE)

from dump_ast import dump  # noqa: E402
from error_system import get_error_handler  # noqa: E402
from grammar import parse_oning_gram, strip_line_numbers  # noqa: E402
from index import _prepare_ast  # noqa: E402

_handler = get_error_handler()
_handler.set_color_output(False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', dest='out', required=True)
    ap.add_argument('--inline', action='store_true')
    args = ap.parse_args()

    def write(text):
        with open(args.out, 'w', encoding='utf-8', newline='') as f:
            f.write(text)

    target = args.inp
    tmp = None
    if args.inline:
        from require_inliner import inline_requires
        fd, tmp = tempfile.mkstemp(suffix='.qot', prefix='astopt_inl_', text=True)
        os.close(fd)
        inline_requires(args.inp, tmp)
        target = tmp
    try:
        try:
            ast = parse_oning_gram(target)
        except SystemExit:
            write('#ERROR\n')
            return 2
        if not ast or ast == 1 or _handler.get_collector().has_errors():
            write('#ERROR\n')
            return 2
        try:
            ast = _prepare_ast(ast, args.inp)
        except SystemExit:
            write('#ERROR\n')
            return 2
        if not ast or ast == 1 or _handler.get_collector().has_errors():
            write('#ERROR\n')
            return 2
        ast = strip_line_numbers(ast)
        from astcomopt import optimize_ast
        try:
            ast = optimize_ast(ast)
        except Exception as e:  # astcomopt 自身异常：记成 #OPTFAIL
            write('#OPTFAIL\t%s\n' % (type(e).__name__,))
            return 3
        try:
            write(dump(ast, False) + '\n')
        except Exception as e:
            write('#DUMPFAIL\t%s\n' % (type(e).__name__,))
            return 4
        return 0
    finally:
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


if __name__ == '__main__':
    sys.exit(main())
