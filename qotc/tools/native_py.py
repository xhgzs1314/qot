# -*- coding: utf-8 -*-
"""native asm 对拍基线：Python lir_native.generate_asm() 的产物。

用法：
    python qotc/tools/native_py.py --in x.qot --out x.s [--inline] [--opt]

管线与 index._aot_compile / cgen_py.py 逐项对齐：
    inline_calls_v2 → promote_globals → snapshot_user_funcs → infer_f64 →
    optimize_f64 → ssa_regalloc → arena_loops → generate_asm
"""
import argparse
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, ROOT)

from error_system import get_error_handler  # noqa: E402
from grammar import parse_oning_gram, strip_line_numbers  # noqa: E402
from bytecode import Compiler  # noqa: E402
from index import _prepare_ast  # noqa: E402

_handler = get_error_handler()
_handler.set_color_output(False)


def write_text(path, text):
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', dest='out', required=True)
    ap.add_argument('--inline', action='store_true')
    ap.add_argument('--opt', action='store_true')
    args = ap.parse_args()

    target = args.inp
    tmp = None
    if args.inline:
        from require_inliner import inline_requires
        fd, tmp = tempfile.mkstemp(suffix='.qot', prefix='natv_inl_', text=True)
        os.close(fd)
        inline_requires(args.inp, tmp)
        target = tmp
    try:
        ast = parse_oning_gram(target)
        if not ast or ast == 1 or _handler.get_collector().has_errors():
            return 1
        ast = _prepare_ast(ast, args.inp)
        if not ast or ast == 1:
            return 1
        ast = strip_line_numbers(ast)
        if args.opt:
            from astcomopt import optimize_ast
            ast = optimize_ast(ast)
        compiler = Compiler()
        compiler.set_base_path(args.inp)
        code = compiler.compile_ast(ast)
        code.source_file = args.inp

        from lir_lower import lower_program, LowerError
        from lir_opt import (inline_calls_v2, promote_globals, snapshot_user_funcs,
                             infer_f64, optimize_f64, arena_loops)
        from lir_native import generate_asm, NativeError
        from lir_cgen import CgenError
        try:
            prog = lower_program(code)
            inline_calls_v2(prog)
            promote_globals(prog)
            snaps = snapshot_user_funcs(prog)
            infer_f64(prog)
            optimize_f64(prog)
            import lir_ssa
            lir_ssa.ssa_regalloc(prog)
            arena_loops(prog)
            text = generate_asm(prog, fast_snaps=snaps)
            write_text(args.out, text)
            return 0
        except (LowerError, CgenError, NativeError) as e:  # noqa: BLE001
            write_text(args.out, '#NATVFAIL\t%s\n' % type(e).__name__)
            return 3
    finally:
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


if __name__ == '__main__':
    sys.exit(main())
