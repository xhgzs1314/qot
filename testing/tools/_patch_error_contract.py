# -*- coding: utf-8 -*-
"""一次性补丁：runtime 头自包含统一错误契约。

runtime 头会被单独拷到临时目录编译 AOT 产物，不能用 `#include` 引外部头。
把 qot_error_contract.h 的宏以 `#ifndef` 守卫内联进每份 runtime 头，
替换掉首次补丁误加的 `#include "qot_error_contract.h"`。

幂等：已内联则跳过。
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

BLOCK = '''// ---- QOT 统一错误契约（内联副本；与 qot_error_contract.h 数值必须一致）----
#ifndef QOT_ERR_SYNTAX
#define QOT_ERR_SYNTAX            1000
#define QOT_ERR_LEX               2000
#define QOT_ERR_RUNTIME           2000
#define QOT_ERR_UNCAUGHT          2001
#define QOT_ERR_TYPE_MISMATCH     2002
#define QOT_ERR_NOT_CALLABLE      2013
#define QOT_ERR_IO                3000
#define QOT_ERR_FILE_NOT_FOUND    3001
#define QOT_ERR_COMPILE           4000
#define QOT_ERR_COMPILE_TYPE      4001
#define QOT_ERR_QTC               4005
#define QOT_ERR_SYSTEM            9000
#define QOT_EXIT_OK               0
#define QOT_EXIT_USAGE            1
#define QOT_EXIT_COMPILE          2
#define QOT_EXIT_RUNTIME          3
#define QOT_EXIT_UNCAUGHT         4
#define QOT_EXIT_TIMEOUT          5
#define QOT_DEFAULT_MAX_DEPTH     5000
#endif
'''


def patch(path):
    with io.open(path, 'r', encoding='utf-8', newline='') as f:
        src = f.read()
    if '#ifndef QOT_ERR_SYNTAX' in src:
        print('  [SKIP] 已内联契约: %s' % path)
        return
    nl = '\r\n' if '\r\n' in src else '\n'
    inc = '#include "qot_error_contract.h"' + nl
    if inc not in src:
        print('  [FAIL] 找不到待替换 include: %s' % path)
        sys.exit(2)
    src = src.replace(inc, BLOCK.replace('\n', nl), 1)
    with io.open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(src)
    print('  [OK] %s' % path)


if __name__ == '__main__':
    print('== runtime 头内联统一错误契约 ==')
    for p in PATHS:
        patch(p)
