# -*- coding: utf-8 -*-
"""【M-MOD】模块契约的单元闸门（qotc 内联器面）。

三项钉住「模块系统扎实推进」的契约面（施工计划第五项）：
  1. 显式导出清单（`@-@-@ export: ...`）：清单内的符号可被 `mod##name` 访问；
  2. 越权访问清单外符号 → 响亮失败（不得静默退化成 `.` 语法错或 null）；
  3. 导出清单里写未声明的名字 / 循环依赖 → 明确诊断 + 非零退出码。

全部走 `qotc --emit=merged`（require 内联后的单文件文本）：这是 build/run/aot
三条产品路径共同经过的那一段，所以这里钉住的就是产品行为。
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')

MOD_WITH_EXPORT = '''@-@-@ export: pub_add
number_t func pub_add(a, b) {
    return a + b;
}

number_t func secret_mul(a, b) {
    return a * b;
}
'''

MOD_WITH_BAD_EXPORT = '''@-@-@ export: does_not_exist
number_t func real_one() {
    return 1;
}
'''


def _run(qotc, src, out):
    return subprocess.run([qotc, '--in=' + src, '--emit=merged', '--out=' + out,
                           '--no-color'], capture_output=True, text=True,
                          encoding='utf-8', errors='replace', timeout=120)


class ModuleContractTest(unittest.TestCase):
    def setUp(self):
        if not os.path.exists(QOTC):
            self.skipTest('缺 qotc 二进制（%s）' % QOTC)
        self.dir = tempfile.mkdtemp(prefix='qot_modfix_')

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def _write(self, name, text):
        p = os.path.join(self.dir, name)
        with open(p, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        return p

    def test_export_list_allows_member(self):
        self._write('m.qot', MOD_WITH_EXPORT)
        main = self._write('main.qot',
                           'require "m.qot";\noutput(m##pub_add(1, 2));\n')
        out = os.path.join(self.dir, 'merged.txt')
        r = _run(QOTC, main, out)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, encoding='utf-8') as f:
            text = f.read()
        self.assertIn('pub_add(1, 2)', text, '导出符号应被改写为裸函数名')
        self.assertNotIn('m##pub_add', text)

    def test_export_list_denies_private_member(self):
        self._write('m.qot', MOD_WITH_EXPORT)
        main = self._write('main.qot',
                           'require "m.qot";\noutput(m##secret_mul(3, 4));\n')
        out = os.path.join(self.dir, 'merged.txt')
        r = _run(QOTC, main, out)
        self.assertNotEqual(r.returncode, 0, '越权访问必须非零退出')
        self.assertIn("没有导出 'secret_mul'", r.stderr)

    def test_bad_export_list_is_loud(self):
        self._write('m.qot', MOD_WITH_BAD_EXPORT)
        main = self._write('main.qot', 'require "m.qot";\noutput(m##real_one());\n')
        out = os.path.join(self.dir, 'merged.txt')
        r = _run(QOTC, main, out)
        self.assertNotEqual(r.returncode, 0, '未声明的导出名必须非零退出')
        self.assertIn('未声明的符号', r.stderr)

    def test_cycle_is_reported(self):
        self._write('a.qot', 'require "b.qot";\nnumber_t func fa() { return 1; }\n')
        self._write('b.qot', 'require "a.qot";\nnumber_t func fb() { return 2; }\n')
        out = os.path.join(self.dir, 'merged.txt')
        r = _run(QOTC, os.path.join(self.dir, 'a.qot'), out)
        self.assertNotEqual(r.returncode, 0, '循环依赖必须非零退出')
        self.assertIn('循环依赖', r.stderr)

    def test_require_resolves_relative_to_requiring_file(self):
        """跨 cwd 稳定：require 的相对基准是**发起 require 的文件**所在目录。"""
        self._write('m.qot', 'number_t func ping() { return 7; }\n')
        sub = os.path.join(self.dir, 'sub')
        os.makedirs(sub, exist_ok=True)
        main = os.path.join(sub, 'main.qot')
        with open(main, 'w', encoding='utf-8', newline='\n') as f:
            f.write('require "../m.qot";\noutput(m##ping());\n')
        out = os.path.join(self.dir, 'merged.txt')
        r = subprocess.run([QOTC, '--in=' + main, '--emit=merged', '--out=' + out,
                            '--no-color'], cwd=tempfile.gettempdir(),
                           capture_output=True, text=True, encoding='utf-8',
                           errors='replace', timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, encoding='utf-8') as f:
            self.assertIn('ping()', f.read())


if __name__ == '__main__':
    unittest.main()
