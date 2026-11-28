# -*- coding: utf-8 -*-
"""Python 侧 sema 诊断基线：parse+sema 的 stderr 输出与退出码。

用法：python qotc/tools/sema_py.py <file.qot>
退出码与 parse_oning_gram 的调用方语义一致：
  语法错误 / sema fatal → 1；成功（含软警告）→ 0。
"""
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, HERE)

from error_system import get_error_handler  # noqa: E402
from grammar import parse_oning_gram  # noqa: E402

get_error_handler().set_color_output(False)

try:
    ast = parse_oning_gram(sys.argv[1])
except SystemExit as e:
    sys.exit(e.code if isinstance(e.code, int) else 1)

sys.exit(0 if ast is not None else 1)
