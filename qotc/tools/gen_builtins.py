# -*- coding: utf-8 -*-
"""builtins.toml -> qotc/src/builtins_gen.cpp（静态表，构建期生成一次）。

用法：python qotc/tools/gen_builtins.py

为什么生成而不是运行期读 toml：
  * 编译器零外部依赖（单 exe 可分发）；
  * 语义面与 Python 侧同一份清单（qot_builtins 的 entries/aliases），不漂移；
  * 生成物入库，构建可复现。
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)

import qot_builtins as bm  # noqa: E402


def cstr(s):
    out = []
    for ch in s:
        if ch == '\\':
            out.append('\\\\')
        elif ch == '"':
            out.append('\\"')
        elif ch == '\n':
            out.append('\\n')
        elif ch == '\t':
            out.append('\\t')
        elif ord(ch) < 0x20:
            out.append('\\x%02x' % ord(ch))
        else:
            out.append(ch)
    return '"' + ''.join(out) + '"'


def flags_of(e):
    """位掩码（与 qotc/builtins.h 的 kGenFlag* 一致）。"""
    f = 0
    if 'native' in e['engines']:
        f |= 1  # native/AOT 支持
    if e['numeric']:
        f |= 2
    if e['alloc_free']:
        f |= 4
    if e['mutates_container']:
        f |= 8
    if e['calls_back']:
        f |= 16
    return f


def main():
    entries = bm.entries()
    rows = []
    for e in entries:
        args = '|'.join(e['args']) if e['args'] else 'any'
        flags = flags_of(e)
        native = e['native'] if ('native' in e['engines'] and e['native']) else ''
        engines = '|'.join(e['engines'])
        rows.append((e['name'], e['argc'], args, e['ret'], False, flags,
                     native, engines))
        for a in e['aliases']:
            rows.append((a, e['argc'], args, e['ret'], True, flags,
                         native, engines))

    lines = []
    lines.append('// 由 qotc/tools/gen_builtins.py 从 builtins.toml 生成 —— 请勿手改。')
    lines.append('#include "qotc/builtins.h"')
    lines.append('')
    lines.append('namespace qotc {')
    lines.append('')
    lines.append('const GenBuiltin kGenBuiltins[] = {')
    for name, argc, args, ret, alias, flags, native, engines in rows:
        lines.append('    {%s, %d, %s, %s, %s, %d, %s, %s},' % (
            cstr(name), argc, cstr(args), cstr(ret), 'true' if alias else 'false',
            flags, cstr(native), cstr(engines)))
    lines.append('};')
    lines.append('')
    lines.append('const int kGenBuiltinCount = %d;' % len(rows))
    lines.append('')
    lines.append('}  // namespace qotc')
    lines.append('')

    out = os.path.join(ROOT, 'qotc', 'src', 'builtins_gen.cpp')
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))
    print('[OK] %s (%d 条，含别名)' % (out, len(rows)))


if __name__ == '__main__':
    main()
