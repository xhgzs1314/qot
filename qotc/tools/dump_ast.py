# -*- coding: utf-8 -*-
"""Python 侧 AST 规范 dump（qotc AST 对拍基线）。

用法：
    python qotc/tools/dump_ast.py --in x.qot --out x.ast [--no-line]

输出与 qotc --emit=ast 逐字节一致：
    (kind@line field1 field2 ...)
    [a b c]
    "str"  b"bytes"  123  1.5  true  false  null

行号判定：节点 tuple 长度 == 字段数 + 2（kind + fields + line）时末位是行号；
长度 == 字段数 + 1 时没有行号（宏展开/优化产物/内嵌 macro_call）。
注意：`('literal', 42)` 的 42 是「值」，不能当行号 —— 靠字段数表区分。
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, HERE)

from grammar import QotPlyParser  # noqa: E402

# kind -> 字段数（不含 line）；必须与 qotc/include/qotc/ast.h 一致。
NFIELDS = {
    'start': 1, 'annotation': 1, 'require_statement': 1, 'try_statement': 3,
    'throw_statement': 1, 'lambda_expr': 2, 'dict': 1, 'dict_declaration': 2,
    'var_declaration': 2, 'const_declaration': 2, 'binary_op': 3,
    'class_declaration': 2, 'field': 2, 'method': 4, 'field_access': 2,
    'field_assignment': 3, 'array_index': 2, 'array_index_chain': 2,
    'array_assignment': 2, 'assignment': 2, 'function_call_statement': 1,
    'array_declaration': 2, 'function_call': 2, 'function_ref': 2,
    'ternary_expr': 3, 'for_statement': 3, 'range_expr': 3, 'stepped_expr': 2,
    'return_statement': 1, 'func_declaration': 4, 'method_call': 3,
    'method_call_statement': 1, 'literal': 1, 'identifier': 1,
    'parenthesized': 1, 'array': 1, 'unary_op': 2, 'static_method_call': 3,
    'static_method_call_statement': 1, 'macro_declaration': 3, 'macro_call': 3,
    'macro_call_statement': 1, 'if_statement': 4, 'eif_clause': 2,
    'else_clause': 1, 'while_statement': 2, 'stop_statement': 0,
    'continue_statement': 0,
}


def esc(s):
    out = []
    for ch in s:
        o = ord(ch)
        if ch == '\\':
            out.append('\\\\')
        elif ch == '"':
            out.append('\\"')
        elif ch == '\t':
            out.append('\\t')
        elif ch == '\n':
            out.append('\\n')
        elif ch == '\r':
            out.append('\\r')
        elif o < 0x20 or o == 0x7F:
            out.append('\\x%02x' % o)
        else:
            out.append(ch)
    return ''.join(out)


def q(v):
    return '"' + esc(v) + '"'


def dump_scalar(v):
    if v is None:
        return 'null'
    if isinstance(v, bool):
        return 'true' if v else 'false'
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return repr(v)
    if isinstance(v, bytes):
        return 'b' + q(v.decode('utf-8'))
    if isinstance(v, str):
        return q(v)
    raise TypeError('unsupported scalar %r' % (v,))


def dump(node, with_line):
    if isinstance(node, list):
        return '[' + ' '.join(dump(x, with_line) for x in node) + ']'
    if isinstance(node, tuple):
        if len(node) >= 1 and isinstance(node[0], str) and node[0] in NFIELDS:
            kind = node[0]
            n = NFIELDS[kind]
            has_line = len(node) == n + 2
            line = node[-1] if has_line else 0
            fields = node[1:-1] if has_line else node[1:]
            head = '(' + kind
            if with_line and isinstance(line, int) and not isinstance(line, bool) and line > 0:
                head += '@' + str(line)
            return head + ''.join(' ' + dump(x, with_line) for x in fields) + ')'
        # dict_entry：(k, v [, line]) 无名元组
        has_line = len(node) == 3 and isinstance(node[-1], int) and not isinstance(node[-1], bool)
        line = node[-1] if has_line else 0
        fields = node[:-1] if has_line else node
        head = '(dict_entry'
        if with_line and line > 0:
            head += '@' + str(line)
        return head + ''.join(' ' + dump(x, with_line) for x in fields) + ')'
    return dump_scalar(node)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', dest='out', required=True)
    ap.add_argument('--no-line', action='store_true')
    args = ap.parse_args()

    def write(text):
        with open(args.out, 'w', encoding='utf-8', newline='') as f:
            f.write(text)

    try:
        ast = QotPlyParser().parse(args.inp)
    except SystemExit:
        write('#ERROR\n')
        return 2
    except Exception:
        write('#ERROR\n')
        return 2
    if ast is None:
        write('#ERROR\n')
        return 2
    write(dump(ast, not args.no_line) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
