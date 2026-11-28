# -*- coding: utf-8 -*-
"""Python 侧 .qtc 基线（复刻 _compile_to_qtc / AOT 前端口径）。

用法：python qotc/tools/qtc_py.py <in.qot> <out.qtc> [--inline] [--opt]
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, HERE)

from error_system import get_error_handler  # noqa: E402
from grammar import parse_oning_gram, strip_line_numbers  # noqa: E402
from bytecode import Compiler  # noqa: E402
# 注意：index 的 import 会把全局 handler 的 quit_on_error 置 False
# （error_system_integration 的副作用）——因此这里必须显式检查
# collector.has_errors()，与 _compile_to_qtc 的真实口径一致。
from index import _prepare_ast, _write_qtc, _can_aggressive_optimize  # noqa: E402

_handler = get_error_handler()
_handler.set_color_output(False)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = set(a for a in sys.argv[1:] if a.startswith('--'))
    src, out = args[0], args[1]
    orig = src
    target = src
    tmp = None
    if '--inline' in flags:
        with open(src, encoding='utf-8') as f:
            text = f.read()
        if 'require ' in text:
            from require_inliner import inline_requires
            fd, tmp = tempfile.mkstemp(suffix='.qot', prefix='qtc_inl_', text=True)
            os.close(fd)
            inline_requires(src, tmp)
            target = tmp
    try:
        ast = parse_oning_gram(target)
        ast = _prepare_ast(ast, orig)
        if not ast or ast == 1:
            return 1
        ast = strip_line_numbers(ast)
        if _handler.get_collector().has_errors():
            return 1
        if '--opt' in flags:
            from astcomopt import optimize_ast
            ast = optimize_ast(ast)
        compiler = Compiler()
        compiler.set_base_path(orig)
        code = compiler.compile_ast(ast)
        code.source_file = orig
        _write_qtc(code, out, aggressive=_can_aggressive_optimize(code))
        return 0
    finally:
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


if __name__ == '__main__':
    sys.exit(main())
