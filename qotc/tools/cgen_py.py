# -*- coding: utf-8 -*-
"""C 源对拍基线：Python lir_cgen.generate() 的产物。

用法：
    python qotc/tools/cgen_py.py --in x.qot --out x.cpp [--inline] [--opt] [--dll]
    python qotc/tools/cgen_py.py --in x.qot --out <dir> --split

管线与 index._aot_compile 逐项对齐：
    inline_calls_v2 → promote_globals → snapshot_user_funcs → infer_f64 →
    optimize_f64 → ssa_regalloc → arena_loops → generate/generate_split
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
    ap.add_argument('--dll', action='store_true')
    ap.add_argument('--split', action='store_true')
    args = ap.parse_args()

    target = args.inp
    tmp = None
    if args.inline:
        from require_inliner import inline_requires
        fd, tmp = tempfile.mkstemp(suffix='.qot', prefix='cgen_inl_', text=True)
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
        from lir_cgen import generate, generate_split, CgenError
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
            if args.split:
                bundle = generate_split(prog, args.inp, fast_snaps=snaps, module_of={})
                os.makedirs(args.out, exist_ok=True)
                if bundle['header']:
                    write_text(os.path.join(args.out, 'qot_parts.h'), bundle['header'])
                write_text(os.path.join(args.out, 'main_gen.cpp'), bundle['main'])
                for tu, src in bundle['tus']:
                    write_text(os.path.join(args.out, '%s_gen.cpp' % tu), src)
                return 0
            text = generate(prog, args.inp, fast_snaps=snaps, dll_exports=args.dll)
            write_text(args.out, text)
            return 0
        except (LowerError, CgenError) as e:  # noqa: BLE001
            write_text(args.out, '#CGENFAIL\t%s\n' % type(e).__name__)
            return 3
    finally:
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


if __name__ == '__main__':
    sys.exit(main())
