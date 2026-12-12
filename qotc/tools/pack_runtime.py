# -*- coding: utf-8 -*-
"""把运行时资源打进 qotc/runtime/（对外分发用）。

`qotc --emit=exe` 的资源解析顺序：--rt-dir= → <qotc>/runtime/ → 仓库开发树
兜底。本脚本生成 <qotc>/runtime/，之后整个 qotc/ 目录（qotc.exe + runtime/）
即可脱离仓库工作——不需要 Python。

用法：python qotc/tools/pack_runtime.py
产出：qotc/runtime/qot_aot_runtime.h / qotrt.lib / gui_*.o（4 个）
"""
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)
os.chdir(ROOT)

import qot_cache  # noqa: E402

RT_DIR = os.path.join(ROOT, 'qotc', 'runtime')


def main():
    os.makedirs(RT_DIR, exist_ok=True)
    ok = True

    # 1) runtime 头（qot_aot_runtime.h + 它 #include 的 qot_tls.h）
    header = os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_aot_runtime.h')
    if not os.path.exists(header):
        print('[FAIL] 缺 runtime 头: %s' % header)
        return 1
    shutil.copyfile(header, os.path.join(RT_DIR, 'qot_aot_runtime.h'))
    print('header  -> qotc/runtime/qot_aot_runtime.h')
    tls_header = os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_tls.h')
    if not os.path.exists(tls_header):
        print('[FAIL] 缺 TLS 后端头: %s' % tls_header)
        return 1
    shutil.copyfile(tls_header, os.path.join(RT_DIR, 'qot_tls.h'))
    print('header  -> qotc/runtime/qot_tls.h')

    # 2) qotrt.lib（native 链接必需；缺则用 Python 管线现编一次）
    try:
        lib = qot_cache.ensure_runtime_lib()
        shutil.copyfile(lib, os.path.join(RT_DIR, 'qotrt.lib'))
        print('qotrt   -> qotc/runtime/qotrt.lib (%d KB)'
              % (os.path.getsize(lib) // 1024))
    except Exception as e:  # noqa: BLE001
        print('[FAIL] qotrt.lib 生成/拷贝失败: %s' % e)
        ok = False

    # 3) GUI 目标文件（vg_* 程序链接必需；缺则现编一次）
    try:
        objs = qot_cache.gui_objects()
        if len(objs) != 4:
            raise RuntimeError('wingui 目标文件构建失败')
        for o in objs:
            dst = os.path.join(RT_DIR,
                               'gui_' + os.path.basename(o)[len('gui_'):])
            shutil.copyfile(o, dst)
        print('gui objs -> qotc/runtime/gui_*.o × 4')
    except Exception as e:  # noqa: BLE001
        print('[WARN] GUI 目标文件未打包（GUI 程序将无法用 runtime/ 链接）: %s' % e)

    print()
    print('分发形态：qotc\\qotc.exe + qotc\\runtime\\* → 独立编译器（无需 Python）')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
