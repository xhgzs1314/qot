"""从 builtins_gen.cpp 生成 S4 直译器的内建分派表（单一真相源 = builtins.toml）。

用法：python qotc/tools/gen_interp_dispatch.py
输出：qotc/src/interp_dispatch_gen.cpp

每条登记形如 {"builtin_name", &qotrt_<native_suffix>}；非标准签名（例如
`output` 的 qotrt_output1(V16*)）在 SPECIAL 表里给手写包装。
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, 'qotc', 'src', 'builtins_gen.cpp')
OUT = os.path.join(ROOT, 'qotc', 'src', 'interp_dispatch_gen.cpp')

# 非 V16(V16*, int) 签名的内建：手写包装（名字 → C 符号 + 包装体）
SPECIAL = {
    'output': ('qotrt_output1', '  qotrt_output1(&a[0]); return qotrt_null_v();'),
    'args_get': ('qotrt_args_get', '  return s4ArgsGet();'),
}

ROW = re.compile(r'\{\s*"([^"]+)",\s*-?\d+,\s*"[^"]*",\s*"[^"]*",\s*(?:true|false),\s*\d+,\s*"([^"]*)",\s*"([^"]*)"')

# 【可鉴符】显式转换内建（to_i32/.../to_any）是 qotc-only 的：
# 它们不在 builtins.toml 生成表里（builtins.cpp 的 aotBuiltinSymbol 特判），
# 但直译器必须能执行 —— 否则 sema 让用户「必须写 to_i64」，`qotc run` 却报
# unsupported builtin。名字 → runtime 符号后缀。
NATIVE_ONLY = [
    ('to_i32', 'to_i32'),
    ('to_u32', 'to_u32'),
    ('to_i64', 'to_i64'),
    ('to_u64', 'to_u64'),
    ('to_f32', 'to_f32'),
    ('to_f64', 'to_f64'),
    ('to_any', 'identity'),
]


def main():
    
    gui_defs = set()
    rt = os.path.join(ROOT, 'qotc', 'runtime')
    for fn in sorted(os.listdir(rt)):
        if not fn.startswith('gui_') or not fn.endswith('.o'):
            continue
        try:
            out = subprocess.check_output(['nm', '-g', os.path.join(rt, fn)],
                                          stderr=subprocess.DEVNULL,
                                          universal_newlines=True)
        except Exception:
            continue
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[1] in ('T', 'D', 'B', 'R'):
                gui_defs.add(parts[2])

    rows = []
    with open(SRC, encoding='utf-8') as f:
        for line in f:
            m = ROW.search(line)
            if not m:
                continue
            name, suffix, engines = m.groups()
            if 'native' not in engines or not suffix:
                continue
            # GUI 原语：只登记 runtime/gui_*.o 里真实存在的包装符号
            if name.startswith('vg_') and ('qotrt_' + suffix) not in gui_defs:
                continue
            rows.append((name, suffix))
    rows.extend(NATIVE_ONLY)

    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write('// 由 qotc/tools/gen_interp_dispatch.py 从 builtins_gen.cpp 生成 —— 请勿手改。\n')
        f.write('// S4 直译器的内建分派表：名字 → qotrt_*（语义单一真相源 = runtime）。\n')
        f.write('#include "qotc/interp.h"\n\n')
        seen_sym = set()
        for _name, cname in sorted(rows):
            sym = 'qotrt_' + cname
            if sym.startswith('qotrt_vg_') and sym not in seen_sym:
                seen_sym.add(sym)
                f.write('extern "C" V16 %s(V16 *, int);\n' % sym)
        f.write('\nnamespace qotc {\n\n')
        # 非标准签名的包装必须先于表体（不能写在数组初始化器里）
        for name in sorted(SPECIAL):
            sym, body = SPECIAL[name]
            f.write('static V16 bi_%s(V16 *a, int argc) {\n%s\n}\n\n' %
                    (re.sub(r'[^A-Za-z0-9_]', '_', name), body))
        f.write('const BuiltinEntry kBuiltinDispatch[] = {\n')
        for name, cname in sorted(rows):
            if name in SPECIAL:
                f.write('  { "%s", &bi_%s },\n' %
                        (name, re.sub(r'[^A-Za-z0-9_]', '_', name)))
            else:
                f.write('  { "%s", &qotrt_%s },\n' % (name, cname))
        f.write('};\n')
        f.write('const int kBuiltinDispatchCount =\n'
                '    (int)(sizeof(kBuiltinDispatch) / sizeof(kBuiltinDispatch[0]));\n\n')
        f.write('}  // namespace qotc\n')
    print('generated %d builtins -> %s' % (len(rows), OUT))
    return 0


if __name__ == '__main__':
    sys.exit(main())
