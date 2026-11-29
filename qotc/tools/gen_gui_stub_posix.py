# -*- coding: utf-8 -*-
"""生成 POSIX 侧的 GUI 内建桩 TU（`qotc/src/gui_stub_posix.cpp`）。

背景：S4 直译器的分派表（interp_dispatch_gen.cpp，本身由
gen_interp_dispatch.py 从 builtins_gen.cpp 生成）对每个 `vg_*` 内建都取了
`&qotrt_vg_*` 的地址。这些符号的真实实现在 Windows 侧
（ot-asset/c/wingui/qotrt_gui.cpp → Direct2D），POSIX 无法编译。

因此 POSIX 构建需要一份同签名的桩：签名统一是 `V16 f(V16*, int)`
（runtime 的 V16 内建 ABI），桩返回 none。这不是「假装支持 GUI」——
GUI 程序在 POSIX 没有运行形态，桩只是让编译器可链接，并在被调用时
返回 none（与 runtime 的失败约定一致）。

唯一的真相源是 interp_dispatch_gen.cpp 的声明块：本脚本从中抽取
`qotrt_vg_*` 名字重生成，builtins 增减后重跑即可。

用法：python qotc/tools/gen_gui_stub_posix.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, 'qotc', 'src', 'interp_dispatch_gen.cpp')
OUT = os.path.join(ROOT, 'qotc', 'src', 'gui_stub_posix.cpp')

DECL_RE = re.compile(r'^extern "C" V16 (qotrt_vg_[A-Za-z0-9_]+)\(V16 \*, int\);$')

HEADER = '''// 由 qotc/tools/gen_gui_stub_posix.py 生成 —— 请勿手改。
// POSIX 没有 Direct2D：`vg_*` 内建的 runtime 实现在 Windows 侧
// （ot-asset/c/wingui/qotrt_gui.cpp）。这里给出同签名桩，只为让 S4 直译器
// 在 POSIX 可链接；被调用时返回 none（runtime 的失败约定）。
#include "qotc/interp.h"

'''


def main():
    if not os.path.exists(SRC):
        print('[FAIL] 缺 %s' % SRC)
        return 1
    names = []
    with open(SRC, 'r', encoding='utf-8') as f:
        for line in f:
            m = DECL_RE.match(line.strip())
            if m:
                names.append(m.group(1))
    if not names:
        print('[FAIL] 未在 %s 找到 qotrt_vg_* 声明' % SRC)
        return 1
    body = []
    for n in names:
        body.append('extern "C" V16 %s(V16 *args, int argc) {\n'
                    '    (void)args;\n    (void)argc;\n'
                    '    return qotrt_none_v();\n}\n\n' % n)
    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write(HEADER + ''.join(body))
    print('generated %s  (%d 个桩)' % (os.path.relpath(OUT, ROOT), len(names)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
