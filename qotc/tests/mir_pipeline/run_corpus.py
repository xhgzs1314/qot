#!/usr/bin/env python3
"""QOT-MIR 新管线对拍语料扫描（设计 §11 语义同源判据的定向子集）。

遍历 testing/cases/**/*.qot，对旧管线 qotc run 能成功产出的用例，逐一比对：
  qotc run <case>   vs   qotc mirrun <case>   vs   qotc mirbuild <case> 生成 exe
- stdout 逐字节一致 + exit 0 → PASS
- 新管线明确报「子集暂不支持 / 未支持函数/内建」 → SKIP（未覆盖构造，诚实记录）
- 其余任何差异或编译失败 → FAIL（真实缺陷）
用法：python qotc/tests/mir_pipeline/run_corpus.py [--build-all] [--limit=N]
"""
import glob
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc", "qotc.exe" if os.name == "nt" else "qotc")
if not os.path.exists(QOTC):
    QOTC = os.path.join(ROOT, "qotc", "qotc")
BUILD = os.path.join(HERE, "build")
CASES = os.path.join(ROOT, "testing", "cases")

SKIP_MARKERS = ("子集暂不支持", "未支持函数/内建", "未支持表达式节点",
                "未支持语句节点", "未支持二元运算符", "未支持一元运算符",
                "require 需先内联", "实参数量不匹配", "遇到意外的符号",
                "by 步长必须是编译期整数字面量", "暂不支持类型")


def run(cmd, timeout=30):
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=timeout)
        return (p.returncode,
                p.stdout.decode("utf-8", "replace").replace("\r\n", "\n"),
                p.stderr.decode("utf-8", "replace").replace("\r\n", "\n"))
    except subprocess.TimeoutExpired:
        return (-99, "", "TIMEOUT")


def is_expected_ok(path):
    jp = os.path.splitext(path)[0] + ".json"
    if not os.path.isfile(jp):
        return False
    try:
        with open(jp, encoding="utf-8") as f:
            j = json.load(f)
    except Exception:
        return False
    if j.get("compile", {}).get("expect_ok") is False:
        return False
    exp = j.get("expect", {})
    if "exit" in exp and exp["exit"] != 0:
        return False
    if "exit_not" in exp and exp["exit_not"] == 0:
        return False
    return True


# 已知语义差异（旧管线宽松警告 vs 新管线显式编译错误 / 常量池 tag 细节），
# 逐条登记而非静默忽略。
KNOWN_DIFF = {
    "testing/cases/sema/bound_func_redefine.qot": "旧管线后定义覆盖先定义；新管线显式拒绝函数重复定义",
    "testing/cases/sema/bound_undefined_var.qot": "旧管线未定义变量返回 null；新管线显式拒绝未定义变量",
    "testing/cases/native/unbox_call_numeric.qot": "旧管线负数字面量常量池 tag 使 pick(0-7) 返回 VT_NUM；新管线返回 VT_INT",
    "testing/cases/native/feat_finally.qot": "旧管线常量池 tag 随前文状态使 for(0..4) 步进保 VT_INT；新管线统一 RangeExpr VT_NUM 口径（与独立用例一致）",
}


def main():
    build_all = "--build-all" in sys.argv
    limit = None
    for a in sys.argv[1:]:
        if a.startswith("--limit="):
            limit = int(a.split("=", 1)[1])
    os.makedirs(BUILD, exist_ok=True)
    files = sorted(glob.glob(os.path.join(CASES, "**", "*.qot"), recursive=True))
    files = [f for f in files if is_expected_ok(f)]
    if limit:
        files = files[:limit]
    passed, skipped, failed, known = [], [], [], []
    for i, f in enumerate(files):
        rel = os.path.relpath(f, ROOT).replace("\\", "/")
        old = run([QOTC, "run", f])
        if old[0] != 0:
            continue  # 旧管线本身失败的用例不计入（不属于新管线对拍范围）
        mir = run([QOTC, "mirrun", f])
        if mir[0] != 0 and any(m in mir[2] for m in SKIP_MARKERS):
            skipped.append(rel)
            continue
        ok = mir[0] == 0 and mir[1] == old[1]
        if ok and (build_all or i % 8 == 0):
            exe = os.path.join(BUILD, "corpus_" + str(i) + ".exe")
            if os.path.exists(exe):
                os.remove(exe)
            bld = run([QOTC, "mirbuild", f, "-o", exe])
            qbe = run([exe]) if bld[0] == 0 and os.path.exists(exe) else (bld[0], "", bld[2])
            ok = qbe[0] == 0 and qbe[1] == old[1]
            if not ok:
                failed.append((rel, "qbe", qbe[0], qbe[1][:200], qbe[2][:200]))
                continue
        if ok:
            passed.append(rel)
        elif rel in KNOWN_DIFF:
            known.append((rel, KNOWN_DIFF[rel]))
        else:
            failed.append((rel, "mirrun", mir[0], mir[1][:200], mir[2][:200]))
    print("== corpus: %d candidates, PASS=%d SKIP=%d KNOWN-DIFF=%d FAIL=%d ==" %
          (len(files), len(passed), len(skipped), len(known), len(failed)))
    for x in known:
        print("  KNOWN-DIFF", x[0], "::", x[1])
    for x in failed[:25]:
        print("  FAIL", x)
    if failed:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
