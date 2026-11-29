# -*- coding: utf-8 -*-
"""QOTNative · prog CAS 的 K1 断言：pickle 往返后发射产物逐字节一致。

前端管线产出的 prog/snaps 携带大量非序列化字段（name_table/objmeta/
_src_op/_jt_cache/闭包标志……）——pickle 按对象图完整保真；本测试用真实
前端产物做往返，断言 generate_asm 逐字节一致（K1：缓存命中 = 冷编产物）。
"""
import os
import pickle
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

SRC = os.path.join(ROOT, 'testing', 'cases', 'native', 'expr_ternary.qot')

# QOTNative 的 x64 发射面是 Win64 ABI + COFF（GNU as 的 .scl/.def 段指令
# 只有 PE 目标才认）。POSIX 的 ELF 汇编器直接报 unknown pseudo-op，属未移植
# 面 —— 在这条后端落地前，本测试在非 Windows 平台跳过而不是伪装失败。
NATIVE_ASM_SUPPORTED = sys.platform == 'win32'


@unittest.skipUnless(NATIVE_ASM_SUPPORTED,
                     'native x64 后端仅 COFF/Win64（POSIX 未移植）')
class TestNativeProgPickle(unittest.TestCase):
    """prog CAS 命中路径的 K1：往返后 asm 逐字节一致。"""

    def test_pickle_roundtrip_asm_identical(self):
        # 环境自恢复（--suite all 同进程跑全套件：这里泄漏的
        # QOT_CACHE=off / QOT_AOT_BACKEND=native 曾把后续 ci 套件的
        # 缓存断言打歪 —— ci_cache_equivalence「toolchain hits=0」假失败）。
        old_env = {k: os.environ.get(k)
                   for k in ('QOT_AOT_BACKEND', 'QOT_COMPILER', 'QOT_CACHE')}
        os.environ['QOT_AOT_BACKEND'] = 'native'
        # 【P6】本测试专测 Python 链的 prog CAS 往返（pickle 保真）——
        # 生产默认 QOT_COMPILER=cpp 下 native 走 qotc 全链、无 prog 对象
        # 可 pickle，必须显式钉回 Python 链。
        os.environ['QOT_COMPILER'] = 'py'
        import index
        import lir_native
        import qot_cache as qc

        captured = {}
        _orig = lir_native.generate_asm

        def _spy(prog, fast_snaps=None):
            captured['prog'] = prog
            captured['snaps'] = fast_snaps
            return _orig(prog, fast_snaps)

        lir_native.generate_asm = _spy
        try:
            os.environ['QOT_CACHE'] = 'off'
            index._aot_compile(SRC,
                               os.path.join(HERE, '.artifacts',
                                            'k1_probe.exe'), True)
        finally:
            lir_native.generate_asm = _orig
            for k, v in old_env.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
        self.assertIn('prog', captured)
        prog, snaps = captured['prog'], captured['snaps']

        asm_cold = _orig(prog, snaps)
        bundle = pickle.loads(pickle.dumps({'prog': prog, 'snaps': snaps},
                                           protocol=pickle.HIGHEST_PROTOCOL))
        asm_warm = lir_native.generate_asm(bundle['prog'], bundle['snaps'])
        self.assertEqual(asm_cold, asm_warm,
                         'prog CAS 往返后发射产物不一致 —— pickle 丢字段'
                         '（K1：命中必须等于冷编）')


if __name__ == '__main__':
    unittest.main()
