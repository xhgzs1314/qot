# -*- coding: utf-8 -*-
"""Python 侧 token 基线输出（qotc 词法对拍用）。

输出格式（与 qotc --emit=tokens 逐字节一致）：
    TYPE<TAB>line<TAB>col<TAB>value

value 编码：
    NUMBER  int   -> i:<decimal>
    NUMBER  float -> f:<Python repr>
    STRING  str   -> s:<escaped>
    STRING  bytes -> b:<escaped>        (U"..." 形态)
    BOOLEAN       -> bool:true|false
    NULL / EOF    -> 空
    其它          -> <escaped text>

escaped: 反斜杠 / 制表 / 换行 / 回车，以及 <0x20 与 0x7F 的 \\xHH 形态
（与 qotc.escapeForDump 一致）。

词法硬错误写一行 `#ERROR<TAB>code<TAB>message`，进程 exit 2（与 qotc 一致）。
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, HERE)

from token_char import Lexer, TokenType, LexerError  # noqa: E402


def esc(value):
    if isinstance(value, bytes):
        value = value.decode('utf-8')
    out = []
    for ch in value:
        o = ord(ch)
        if ch == '\\':
            out.append('\\\\')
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


def token_value(t):
    if t.type == TokenType.NUMBER:
        if isinstance(t.value, float):
            return 'f:' + repr(t.value)
        return 'i:' + str(t.value)
    if t.type == TokenType.STRING:
        if isinstance(t.value, bytes):
            return 'b:' + esc(t.value)
        return 's:' + esc(t.value)
    if t.type == TokenType.BOOLEAN:
        return 'bool:' + t.value
    if t.type == 'NULL':
        return ''
    if t.type == TokenType.EOF_TOKEN:
        return ''
    return esc(t.value)


def run(path, out_path):
    try:
        with open(path, 'r', encoding='utf-8') as f:
            data = f.read()
    except UnicodeDecodeError:
        msg = '文件编码错误，无法以UTF-8编码读取: ' + path
        _write_error(out_path, 3000, msg)
        return 2
    except OSError as e:
        _write_error(out_path, 3001, '文件不存在: ' + path if isinstance(e, FileNotFoundError)
                     else '无法读取文件: ' + path)
        return 2

    if not data:
        _write_error(out_path, 4000, '脚本内容为空')
        return 2

    lines = []
    lexer = Lexer()
    lexer.input(data, path)
    try:
        while True:
            t = lexer.token()
            lines.append('%s\t%d\t%d\t%s\n' % (
                t.type, t.line, t.column, token_value(t)))
            if t.type == TokenType.EOF_TOKEN:
                break
    except LexerError as e:
        lines.append('#ERROR\t%d\t%s\n' % (e.code, esc(str(e.msg))))
        _flush(out_path, lines)
        return 2

    _flush(out_path, lines)
    return 0


def _flush(out_path, lines):
    with open(out_path, 'w', encoding='utf-8', newline='') as f:
        f.writelines(lines)


def _write_error(out_path, code, msg):
    _flush(out_path, ['#ERROR\t%d\t%s\n' % (code, esc(msg))])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', dest='out', required=True)
    args = ap.parse_args()
    return run(args.inp, args.out)


if __name__ == '__main__':
    sys.exit(main())
