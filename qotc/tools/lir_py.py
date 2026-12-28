# -*- coding: utf-8 -*-
"""LIR 对拍基线：Python lower_program(+passes) 的 dump/序列化。

用法：
    python qotc/tools/lir_py.py --in x.qot --out x.lir [--inline] [--stage=lower|passes|ssa]
    python qotc/tools/lir_py.py --in x.qot --out x.qlir --binary [--stage=...]

stages（与 index._aot_compile 的调用序一致）：
  lower  : lower_program 之后
  passes : + inline_calls_v2 / promote_globals / snapshot / infer_f64 / optimize_f64
  ssa    : + ssa_regalloc / arena_loops
"""
import argparse
import os
import sys
import tempfile
import time


def _tick(name, t0, on):
    """相位计时（--timing，与 qotc 的 QOT_DBG_TIME 同口径/同名）。"""
    if on:
        sys.stderr.write('[time] %-12s %8.2f ms\n' % (name, (time.perf_counter() - t0) * 1000.0))
    return time.perf_counter()

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, ROOT)

from error_system import get_error_handler  # noqa: E402
from grammar import parse_oning_gram, strip_line_numbers  # noqa: E402
from bytecode import Compiler  # noqa: E402
from index import _prepare_ast  # noqa: E402

_handler = get_error_handler()
_handler.set_color_output(False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', dest='out', required=True)
    ap.add_argument('--inline', action='store_true')
    ap.add_argument('--opt', action='store_true')
    ap.add_argument('--stage', default='lower')
    ap.add_argument('--binary', action='store_true')
    ap.add_argument('--timing', action='store_true')
    args = ap.parse_args()
    tm = args.timing
    t0 = time.perf_counter()

    target = args.inp
    tmp = None
    if args.inline:
        from require_inliner import inline_requires
        fd, tmp = tempfile.mkstemp(suffix='.qot', prefix='lir_inl_', text=True)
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
        if '--opt' in sys.argv:
            from astcomopt import optimize_ast
            ast = optimize_ast(ast)
        compiler = Compiler()
        compiler.set_base_path(args.inp)
        code = compiler.compile_ast(ast)
        code.source_file = args.inp

        from lir_lower import lower_program, LowerError
        try:
            prog = lower_program(code)
        except (LowerError, Exception) as e:  # noqa: BLE001
            with open(args.out, 'w', encoding='utf-8', newline='') as f:
                f.write('#LOWERFAIL\t%s\n' % type(e).__name__)
            return 3
        if args.stage in ('passes', 'ssa'):
            from lir_opt import (inline_calls_v2, promote_globals,
                                 snapshot_user_funcs, infer_f64, optimize_f64)
            t0 = time.perf_counter()  # 中端各 pass 的计时起点（与 qotc 同名同口径）
            inline_calls_v2(prog)
            t0 = _tick('inline_v2', t0, tm)
            promote_globals(prog)
            t0 = _tick('promote', t0, tm)
            snapshot_user_funcs(prog)
            t0 = _tick('snapshot', t0, tm)
            infer_f64(prog)
            t0 = _tick('infer_f64', t0, tm)
            optimize_f64(prog)
            t0 = _tick('optimize_f64', t0, tm)
        if args.stage in ('inline', 'promote', 'f64', 'peeph', 'unbox'):
            from lir_opt import inline_calls_v2
            inline_calls_v2(prog)
        if args.stage in ('promote', 'f64', 'peeph', 'unbox'):
            from lir_opt import promote_globals
            promote_globals(prog)
        if args.stage == 'unbox':
            from lir_opt import snapshot_user_funcs
            snapshot_user_funcs(prog)
        if args.stage in ('f64', 'peeph', 'unbox'):
            from lir_opt import infer_f64
            infer_f64(prog)
        if args.stage in ('peeph', 'unbox'):
            from lir_opt import peephole_stage
            peephole_stage(prog)
        if args.stage == 'unbox':
            from lir_opt import unbox_loops
            unbox_loops(prog)
        if args.stage == 'v2':
            from lir2 import from_v1
            with open(args.out, 'w', encoding='utf-8', newline='') as f:
                for fn in prog.all_funcs():
                    f.write(from_v1(fn).dump() + '\n')
            return 0
        if args.stage == 'v2rt':
            from lir2 import from_v1, to_v1
            for f in prog.all_funcs():
                f2 = from_v1(f)
                to_v1(f2, f)
        if args.stage == 'ssa':
            import lir_ssa
            from lir_opt import arena_loops
            lir_ssa.ssa_regalloc(prog)
            t0 = _tick('ssa', t0, tm)
            arena_loops(prog)
            t0 = _tick('arena', t0, tm)
        if args.binary:
            with open(args.out, 'wb') as f:
                f.write(prog.serialize())
        else:
            with open(args.out, 'w', encoding='utf-8', newline='') as f:
                f.write(prog.dump() + '\n')
        return 0
    finally:
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


if __name__ == '__main__':
    sys.exit(main())
