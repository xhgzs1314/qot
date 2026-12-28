# -*- coding: utf-8 -*-
"""一次性补丁：str_to_num 保留整数形态（纯整数字面量 → VT_INT）。

对四份 runtime 头做同一组精确替换，保留各自换行风格。幂等。
"""
import io
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PATHS = [
    os.path.join(ROOT, 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'qotc', 'runtime', 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'build', 'qot_aot_runtime.h'),
]

OLD = '''static V16 qotrt_str_to_num(V16 *args, int argc)
{
    if (argc < 1)
        return qotrt_num(-1.0);
    QrtBytes b;
    qotrt_prim_bytes(&args[0], &b);
    bool ok;
    double d = qrt_parse_num(b.p, b.len, &ok);
    qotrt_prim_bytes_free(&b);
    return ok ? qotrt_num(d) : qotrt_num(-1.0);
}'''

NEW = '''// 【整数形态保留】纯整数字面量（可含 +/-，无小数点与指数）且在 i64 域内
// → VT_INT，打印为 "1" 而非 "1.000000"；其余仍 VT_NUM。失败哨兵保持 -1.0。
static bool qrt_is_plain_int(const char *p, int32_t n)
{
    int32_t i = 0;
    if (i < n && (p[i] == '+' || p[i] == '-')) i++;
    if (i >= n) return false;
    for (; i < n; i++)
        if (p[i] < '0' || p[i] > '9') return false;
    return true;
}

static V16 qotrt_str_to_num(V16 *args, int argc)
{
    if (argc < 1)
        return qotrt_num(-1.0);
    QrtBytes b;
    qotrt_prim_bytes(&args[0], &b);
    // 裁空白（与 qrt_parse_num 同口径），用于判定纯整数形态。
    int32_t i = 0, j = b.len;
    while (i < j && qrt_is_ws(b.p[i])) i++;
    while (j > i && qrt_is_ws(b.p[j - 1])) j--;
    const bool plain = qrt_is_plain_int(b.p + i, j - i);
    bool ok;
    double d = qrt_parse_num(b.p, b.len, &ok);
    if (ok && plain && d >= -9223372036854775808.0 && d < 9223372036854775808.0)
    {
        long long iv = (long long)d;
        qotrt_prim_bytes_free(&b);
        return qotrt_int(iv);
    }
    qotrt_prim_bytes_free(&b);
    return ok ? qotrt_num(d) : qotrt_num(-1.0);
}'''

MARK = 'qrt_is_plain_int'


def patch(path):
    with io.open(path, 'r', encoding='utf-8', newline='') as f:
        src = f.read()
    if MARK in src:
        print('  [SKIP] 已打补丁: %s' % path)
        return
    nl = '\r\n' if '\r\n' in src else '\n'
    o = OLD.replace('\n', nl)
    n = NEW.replace('\n', nl)
    cnt = src.count(o)
    if cnt != 1:
        print('  [FAIL] %s 命中 %d 次' % (path, cnt))
        sys.exit(2)
    src = src.replace(o, n, 1)
    with io.open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(src)
    print('  [OK] %s' % path)


if __name__ == '__main__':
    print('== str_to_num 整数形态保留 ==')
    for p in PATHS:
        patch(p)
