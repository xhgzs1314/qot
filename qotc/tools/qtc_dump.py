# -*- coding: utf-8 -*-
"""解析 .qtc 并打印指令序列（对拍定位用）。

用法：python qotc/tools/qtc_dump.py <a.qtc> [<b.qtc>] [--limit=40]
"""
import struct
import sys

OPNAME = {
    0: 'NOP', 1: 'PUSH_CONST', 2: 'PUSH_VAR', 3: 'STORE_VAR', 4: 'STORE_CONST',
    5: 'POP', 10: 'BINARY_OP', 11: 'UNARY_OP', 20: 'JUMP', 21: 'JUMP_IF_FALSE',
    22: 'JUMP_IF_TRUE', 30: 'CALL', 31: 'CALL_METHOD', 32: 'RETURN',
    33: 'CALL_STATIC', 40: 'MAKE_ARRAY', 41: 'MAKE_DICT', 42: 'INDEX_GET',
    43: 'INDEX_SET', 50: 'POP_STMT', 51: 'STOP', 52: 'BREAK', 60: 'REQUIRE',
    61: 'ENV_NEW', 62: 'MAKE_CLOSURE', 63: 'CALL_VALUE', 64: 'TRY_PUSH',
    65: 'TRY_POP', 66: 'CATCH_BIND', 67: 'THROW', 68: 'FIELD_GET',
    69: 'FIELD_SET', 70: 'CALL_OMETHOD',
}


def u32(d, o):
    return struct.unpack_from('<I', d, o)[0]


def parse_arg(a):
    if len(a) == 4:
        return struct.unpack('<i', a)[0]
    if len(a) == 8:
        return struct.unpack('<ii', a)
    if len(a) >= 4:
        n = struct.unpack_from('<I', a, 0)[0]
        if n + 4 == len(a):
            return a[4:].decode('utf-8', 'replace')
        if n + 8 == len(a):
            v = struct.unpack_from('<i', a, 4 + n)[0]
            return (a[4:4 + n].decode('utf-8', 'replace'), v)
    return a


def parse(path):
    data = open(path, 'rb').read()
    assert data[:4] == b'QTC\x00', path
    ver = u32(data, 4)
    n = u32(data, 8)
    off = 12
    instrs = []
    for _ in range(n):
        op = data[off]
        off += 1
        alen = u32(data, off)
        off += 4
        arg = data[off:off + alen]
        off += alen
        instrs.append((op, parse_arg(arg)))
    return ver, instrs


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    limit = 40
    for a in sys.argv[1:]:
        if a.startswith('--limit='):
            limit = int(a.split('=')[1])
    va, ia = parse(args[0])
    print('== %s  ver=%d n=%d' % (args[0], va, len(ia)))
    for i, (op, arg) in enumerate(ia[:limit]):
        print('%4d %-14s %r' % (i, OPNAME.get(op, '?%d' % op), arg))
    if len(args) > 1:
        vb, ib = parse(args[1])
        print('== %s  ver=%d n=%d' % (args[1], vb, len(ib)))
        for i, (op, arg) in enumerate(ib[:limit]):
            print('%4d %-14s %r' % (i, OPNAME.get(op, '?%d' % op), arg))
        print('---- diff ----')
        n = max(len(ia), len(ib))
        shown = 0
        for i in range(n):
            x = ia[i] if i < len(ia) else None
            y = ib[i] if i < len(ib) else None
            if x != y:
                print('@%d  py=%r  cpp=%r' % (i, x, y))
                shown += 1
                if shown >= 10:
                    break
    return 0


if __name__ == '__main__':
    sys.exit(main())
