# -*- coding: utf-8 -*-
"""统一错误契约的静态一致性钉：qot_error_contract.h 与四份 runtime 头副本。

背景：runtime 头会被单独拷到临时目录编译 AOT 产物，不能 `#include` 外部头，
所以契约宏以内联副本形式存在于每份 runtime 头。本测试钉住**所有副本数值
逐位一致**，防止「三个字面量写三遍」的旧病复发。
"""
import io
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TESTING = os.path.dirname(HERE)
ROOT = os.path.dirname(TESTING)

CONTRACT = os.path.join(ROOT, 'qot_error_contract.h')
RUNTIME_HEADERS = [
    os.path.join(ROOT, 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'ot-asset', 'c', 'aot', 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'qotc', 'runtime', 'qot_aot_runtime.h'),
    os.path.join(ROOT, 'build', 'qot_aot_runtime.h'),
]

# (宏名, 期望值) —— 数值冻结；改这里等于改全系统契约。
EXPECTED = {
    'QOT_ERR_SYNTAX': 1000,
    'QOT_ERR_RUNTIME': 2000,
    'QOT_ERR_UNCAUGHT': 2001,
    'QOT_ERR_NOT_CALLABLE': 2013,
    'QOT_ERR_IO': 3000,
    'QOT_ERR_COMPILE': 4000,
    'QOT_ERR_QTC': 4005,
    'QOT_ERR_SYSTEM': 9000,
    'QOT_EXIT_OK': 0,
    'QOT_EXIT_USAGE': 1,
    'QOT_EXIT_COMPILE': 2,
    'QOT_EXIT_RUNTIME': 3,
    'QOT_EXIT_UNCAUGHT': 4,
    'QOT_EXIT_TIMEOUT': 5,
    'QOT_DEFAULT_MAX_DEPTH': 5000,
}


def _read(path):
    with io.open(path, 'r', encoding='utf-8', errors='replace') as f:
        return f.read()


def _defines(text):
    out = {}
    for m in re.finditer(r'^#define\s+(QOT_[A-Z0-9_]+)\s+(\d+)(?:\s|//|/\*|$)',
                         text, re.M):
        out[m.group(1)] = int(m.group(2))
    return out


class ErrorContractStaticTest(unittest.TestCase):

    def test_contract_header_values(self):
        got = _defines(_read(CONTRACT))
        for name, expected in EXPECTED.items():
            self.assertIn(name, got, '契约头缺宏 %s' % name)
            self.assertEqual(got[name], expected, '契约头 %s 数值漂移' % name)

    def test_runtime_headers_inline_contract_matches(self):
        for path in RUNTIME_HEADERS:
            if not os.path.exists(path):
                continue
            got = _defines(_read(path))
            for name, expected in EXPECTED.items():
                self.assertEqual(got.get(name), expected,
                                 '%s 中 %s 与契约不一致' % (path, name))

    def test_no_legacy_exit_124_in_runtime(self):
        """运行期程序错误不再用 124（GNU timeout 专用码）。"""
        for path in RUNTIME_HEADERS:
            if not os.path.exists(path):
                continue
            text = _read(path)
            self.assertNotIn('std::exit(124)', text,
                             '%s 仍存在 exit(124)' % path)

    def test_no_legacy_depth_literal(self):
        """深度上限 5000 只能出现在契约宏定义里，不能在代码里裸写。"""
        for path in RUNTIME_HEADERS:
            if not os.path.exists(path):
                continue
            text = _read(path)
            self.assertNotIn('qotrt_max_depth = 5000', text,
                             '%s 仍存在裸 5000 深度字面量' % path)


if __name__ == '__main__':
    unittest.main()
