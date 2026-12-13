#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""从 qot_aot_runtime.h 生成「只含声明」的运行时头（P0 extern 化）。

生成物 qot_aot_runtime_decl.h：
  * 保留全部类型定义 / 宏 / 常量 / 注释；
  * 所有 `static [inline] RET NAME(...) { body }` 变成 `extern RET NAME(...);`；
  * 全局变量：QOT_RT_SPLIT 已经把大表改成 extern，其余 `static const` 常量
    保留为定义（编译期常量用）；`static` 非 const 变量改为 extern 声明。
生成的头供 AOT 生成代码 include；实际定义来自预编译 libqotrt.a。

用法：python3 qotc/tools/gen_runtime_decl.py
"""
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "qotc", "runtime", "qot_aot_runtime.h")
DST = os.path.join(ROOT, "qotc", "runtime", "qot_aot_runtime_decl.h")

FN_RE = re.compile(r"^static\s+(?:inline\s+)?[A-Za-z_].*\b([A-Za-z_]\w*)\s*\(")


def mask_line(line: str, in_block: bool):
    """把字符串/字符字面量与注释里的字符替换为空格，返回 (masked, new_in_block)。
    保留换行位置不变，便于按行比对。"""
    out = []
    i = 0
    n = len(line)
    while i < n:
        if in_block:
            if line.startswith("*/", i):
                out.extend("  ")
                i += 2
                in_block = False
            else:
                out.append(" ")
                i += 1
            continue
        if line.startswith("//", i):
            out.extend(" " * (n - i))
            break
        if line.startswith("/*", i):
            out.extend("  ")
            i += 2
            in_block = True
            continue
        c = line[i]
        if c in ('"', "'"):
            quote = c
            out.append(" ")
            i += 1
            while i < n:
                ch = line[i]
                out.append(" ")
                if ch == "\\" and i + 1 < n:
                    out.append(" ")
                    i += 2
                    continue
                i += 1
                if ch == quote:
                    break
            continue
        out.append(c)
        i += 1
    return "".join(out), in_block


def generate(src: str) -> str:
    lines = src.split("\n")
    out = []
    i = 0
    in_block = False
    n = len(lines)
    while i < n:
        line = lines[i]
        masked, in_block = mask_line(line, in_block)
        m = FN_RE.match(masked)
        # 模板函数/模板返回类型不能 extern "C"，且需要在本 TU 实例化 → 保留原样。
        is_template = bool(m) and ("<" in masked[:m.start(1)] or
                                   masked.lstrip().startswith("template"))
        if m and not is_template and "{" in masked and not masked.rstrip().endswith(";"):
            # 单行函数体（如 static inline bool f(...) { return ...; }）
            brace = masked.index("{")
            sig = line[:brace].rstrip()
            sig = re.sub(r"^static\s+(?:inline\s+)?", "extern ", sig)
            out.append(sig + ";")
            i += 1
            continue
        if m and not is_template and "{" not in masked and not masked.rstrip().endswith(";"):
            # 多行签名：收集到 '{' 为止
            sig_lines = [line]
            sig_masked = masked
            j = i + 1
            while j < n and "{" not in sig_masked:
                ml, in_block = mask_line(lines[j], in_block)
                sig_lines.append(lines[j])
                sig_masked += "\n" + ml
                j += 1
            if j < n and "{" in sig_masked:
                brace = sig_masked.index("{")
                prefix = sig_masked[:brace]
                # 按 masked 的字符位置切原始文本
                raw = "\n".join(sig_lines)
                sig = raw[:brace].rstrip()
                sig = re.sub(r"^static\s+(?:inline\s+)?", "extern ", sig)
                out.append(sig + ";")
                # 跳过函数体（含后续行）
                depth = sig_masked.count("{") - sig_masked.count("}")
                k = j + 1
                while k < n and depth > 0:
                    mk, in_block = mask_line(lines[k], in_block)
                    depth += mk.count("{") - mk.count("}")
                    k += 1
                i = k
                continue
        out.append(line)
        i += 1

    text = "\n".join(out)
    header = (
        "// GENERATED FILE — DO NOT EDIT.\n"
        "// 由 qotc/tools/gen_runtime_decl.py 从 qot_aot_runtime.h 生成。\n"
        "#pragma once\n"
        "#ifndef QOT_RT_SPLIT\n"
        "#define QOT_RT_SPLIT 1\n"
        "#endif\n"
    )
    # 原始头已有 #pragma once，去掉避免重复（无害但保持干净）
    text = text.replace("#pragma once\n", "", 1)
    return header + text


def main():
    if not os.path.isfile(SRC):
        print("missing " + SRC, file=sys.stderr)
        return 1
    with open(SRC, "r", encoding="utf-8") as f:
        src = f.read()
    dst = generate(src)
    with open(DST, "w", encoding="utf-8", newline="\n") as f:
        f.write(dst)
    print("generated %s" % DST)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
