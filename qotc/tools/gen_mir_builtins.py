#!/usr/bin/env python3
"""从 builtins_gen.cpp 生成 QOT-MIR 运行时的全量内建名字分派表（唯一真相源 = builtins.toml）。

输出 qotc/runtime/qotmir_builtins_gen.cpp：
  * int qotmir_builtin_exists(const char* name);       // 编译期/运行期查名
  * int qotmir_builtin_raw(const char* name, void* out, const void* args, int argc);
    // 调 qotrt_<suffix>(V16* args, int argc)，结果写入 out；返回值 1=命中 0=未命中。
所有权/采纳由 qotmir_rt.cpp 的 qotmir_builtin_by_name 统一处理。

用法：python qotc/tools/gen_mir_builtins.py [--check]
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, 'qotc', 'src', 'builtins_gen.cpp')
OUT = os.path.join(ROOT, 'qotc', 'runtime', 'qotmir_builtins_gen.cpp')
RT = os.path.join(ROOT, 'qotc', 'runtime')

ROW = re.compile(
    r'\{\s*"([^"]+)",\s*-?\d+,\s*"[^"]*",\s*"[^"]*",\s*(?:true|false),\s*\d+,\s*"([^"]*)",\s*"([^"]*)"'
)
# 与 gen_interp_dispatch.py 同口径：非 V16(V16*,int) 签名的内建手写包装
SPECIAL = {
    'output': ('qotrt_output', '  qotrt_output(a, argc); return qotrt_null_v();'),
}
# vg_* GUI 内建需链 gui_*.o，QBE 生成 exe 不含，MIR 子集暂不提供 GUI
# （明确拒绝，避免链入未定义符号）。args_get 有 qotrt_args_get 可复用。
SKIP = {}
NATIVE_ONLY = [
    ('to_i32', 'to_i32'), ('to_u32', 'to_u32'), ('to_i64', 'to_i64'),
    ('to_u64', 'to_u64'), ('to_f32', 'to_f32'), ('to_f64', 'to_f64'),
    ('to_any', 'identity'),
]

HEAD = '''// 由 qotc/tools/gen_mir_builtins.py 从 builtins_gen.cpp 生成 —— 请勿手改。
// 单一真相源 = builtins.toml；V16 布局与 qotmir_rt.cpp 逐位一致（含非平凡拷贝控制）。
#include <cstddef>
#include <cstdint>
#include <cstring>

#define QRT_V16_U_BYTES(v) \\
    (reinterpret_cast<char*>(const_cast<void*>( \\
        static_cast<const volatile void*>(&(v).u))))

struct V16 {
    uint8_t t;
    uint8_t pad[7];
    union { double d; long long i; void* p; } u;
    V16() = default;
    V16(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16& operator=(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
    V16& operator=(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
};
#undef QRT_V16_U_BYTES
static_assert(sizeof(V16) == 16, "V16 must be 16 bytes");
static_assert(offsetof(V16, u) == 8, "V16 payload at offset 8");

extern "C" {
V16 qotrt_null_v();
void qotrt_output(V16*, int);
'''


def gui_defs():
    defs = set()
    for fn in sorted(os.listdir(RT)):
        if not fn.startswith('gui_') or not fn.endswith('.o'):
            continue
        try:
            out = subprocess.check_output(['nm', '-g', os.path.join(RT, fn)],
                                          stderr=subprocess.DEVNULL,
                                          universal_newlines=True)
        except Exception:
            continue
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[1] in ('T', 'D', 'B', 'R'):
                defs.add(parts[2])
    return defs


def generate():
    gdefs = gui_defs()
    rows = []
    with open(SRC, encoding='utf-8') as f:
        for line in f:
            m = ROW.search(line)
            if not m:
                continue
            name, suffix, engines = m.groups()
            if 'native' not in engines or not suffix:
                continue
            if name in SKIP or name.startswith('vg_'):
                continue
            rows.append((name, suffix))
    rows.extend(NATIVE_ONLY)
    # 去重 + 排序（二分查找，单一真相源）
    by_name = {}
    for name, suffix in rows:
        by_name[name] = suffix
    rows = sorted(by_name.items())

    out = [HEAD]
    decl_syms = set()
    for name, suffix in rows:
        sym = 'qotrt_' + suffix
        if sym == 'qotrt_output':
            continue  # HEAD 已按真实 void 返回类型声明
        if sym not in decl_syms:
            out.append('V16 %s(V16 *, int);\n' % sym)
            decl_syms.add(sym)
    out.append('}  // extern "C"\n\n')

    for name in sorted(SPECIAL):
        sym, body = SPECIAL[name]
        cname = re.sub(r'[^A-Za-z0-9_]', '_', name)
        out.append('static V16 qmb_%s(V16* a, int argc) {\n%s\n}\n\n' % (cname, body))

    out.append('namespace {\n')
    out.append('struct MirBuiltinEntry { const char* name; V16 (*fn)(V16*, int); };\n')
    out.append('static const MirBuiltinEntry kMirBuiltins[] = {\n')
    for name, suffix in rows:
        cname = re.sub(r'[^A-Za-z0-9_]', '_', name)
        fn = ('qmb_' + cname) if name in SPECIAL else ('qotrt_' + suffix)
        out.append('    {"%s", &%s},\n' % (name, fn))
    out.append('};\n')
    out.append('static const size_t kMirBuiltinCount = sizeof(kMirBuiltins) / sizeof(kMirBuiltins[0]);\n\n')
    out.append('static char g_mir_bi_last_name[64] = "";\n'
               'static int g_mir_bi_last_idx = -1;\n'
               'static int mir_builtin_lower(const char* name) {\n'
               '    if (g_mir_bi_last_name[0] && std::strcmp(name, g_mir_bi_last_name) == 0)\n'
               '        return g_mir_bi_last_idx;\n'
               '    size_t lo = 0, hi = kMirBuiltinCount;\n'
               '    int found = -1;\n'
               '    while (lo < hi) {\n'
               '        size_t mid = lo + (hi - lo) / 2;\n'
               '        int c = std::strcmp(name, kMirBuiltins[mid].name);\n'
               '        if (c == 0) { found = static_cast<int>(mid); break; }\n'
               '        if (c < 0) hi = mid; else lo = mid + 1;\n'
               '    }\n'
               '    std::strncpy(g_mir_bi_last_name, name, sizeof(g_mir_bi_last_name) - 1);\n'
               '    g_mir_bi_last_name[sizeof(g_mir_bi_last_name) - 1] = 0;\n'
               '    g_mir_bi_last_idx = found;\n'
               '    return found;\n'
               '}\n')
    out.append('}  // namespace\n\n')
    out.append('extern "C" {\n')
    out.append('int qotmir_builtin_id(const char* name) {\n'
               '    return name ? mir_builtin_lower(name) : -1;\n'
               '}\n')
    out.append('int qotmir_builtin_exists(const char* name) {\n'
               '    return name && mir_builtin_lower(name) >= 0 ? 1 : 0;\n'
               '}\n')
    out.append('int qotmir_builtin_raw_by_id(int idx, void* out, const void* args, int argc) {\n'
               '    if (idx < 0 || static_cast<size_t>(idx) >= kMirBuiltinCount) return 0;\n'
               '    V16* a = const_cast<V16*>(reinterpret_cast<const V16*>(args));\n'
               '    if (out) *reinterpret_cast<V16*>(out) = kMirBuiltins[idx].fn(a, argc);\n'
               '    else (void)kMirBuiltins[idx].fn(a, argc);\n'
               '    return 1;\n'
               '}\n')
    out.append('int qotmir_builtin_raw(const char* name, void* out, const void* args, int argc) {\n'
               '    if (!name) return 0;\n'
               '    return qotmir_builtin_raw_by_id(mir_builtin_lower(name), out, args, argc);\n'
               '}\n')
    out.append('}  // extern "C"\n')
    return ''.join(out), len(rows)


def main():
    text, n = generate()
    if '--check' in sys.argv:
        if os.path.isfile(OUT) and open(OUT, encoding='utf-8').read() == text:
            print('gen_mir_builtins: up to date (%d builtins)' % n)
            return 0
        print('gen_mir_builtins: OUT OF DATE (run python qotc/tools/gen_mir_builtins.py)')
        return 1
    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    print('[OK] gen_mir_builtins: %d builtins -> %s' % (n, os.path.relpath(OUT, ROOT)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
