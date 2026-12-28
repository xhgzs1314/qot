#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""第 6 轮性能门禁与长跑 soak（设计 §11）。

覆盖：
  1. 编译速度：http2_h2c 冷编 ≤ 2.0s；模块级 + 函数级缓存命中率与并发/IR 释放统计；
  2. 运行性能：gzip ×10、http2_h2c 相对旧 C++ -O2 AOT 裸档不退化 > 5%；
  3. 内存 soak：10k 请求闭包/对象/字符串/循环引用，RSS 稳定、无崩溃、循环引用可回收。

用法：python3 qotc/tests/mir_perf/run_gate.py [--json=<out>]
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
QOTC = os.path.join(ROOT, "qotc", "qotc.exe" if os.name == "nt" else "qotc")
CASES = os.path.join(HERE, "cases")
HTTP2 = os.path.join(ROOT, "testing", "cases", "native", "http2_h2c.qot")


def run(cmd, env=None, timeout=180, cwd=ROOT):
    t0 = time.perf_counter()
    p = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr, (time.perf_counter() - t0) * 1000.0


def decode(b):
    return b.decode("utf-8", "replace").replace("\r\n", "\n")


def parse_mir_stats(stderr):
    m = re.search(r"\[mirbuild\] funcs=(\d+) cache_hit=(\d+) compiled=(\d+) "
                  r"released_ir=(\d+) workers=(\d+) parallel=([\d.]+)ms", decode(stderr))
    if not m:
        return None
    return {
        "funcs": int(m.group(1)), "cache_hit": int(m.group(2)),
        "compiled": int(m.group(3)), "released_ir": int(m.group(4)),
        "workers": int(m.group(5)), "parallel_ms": float(m.group(6)),
    }


def rss_kb(pid):
    if not os.path.isdir("/proc/%d" % pid):
        return None
    try:
        with open("/proc/%d/status" % pid, encoding="ascii") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
    except OSError:
        return None
    return None


def bench_exe(exe, cwd, repeats=3):
    best = None
    out = None
    for _ in range(repeats):
        rc, so, se, ms = run([exe], cwd=cwd, timeout=180)
        if rc != 0:
            raise RuntimeError("exe %s failed rc=%d: %s" % (exe, rc, decode(se)[:300]))
        out = decode(so)
        best = ms if best is None else min(best, ms)
    return best, out


def soak_with_rss(exe, cwd):
    p = subprocess.Popen([exe], cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    samples = []
    while p.poll() is None:
        v = rss_kb(p.pid)
        if v is not None:
            samples.append(v)
        time.sleep(0.02)
    so, se = p.communicate()
    if p.returncode != 0:
        raise RuntimeError("soak exe failed rc=%d: %s" % (p.returncode, decode(se)[:300]))
    return decode(so), samples


def main():
    out_path = os.path.join(HERE, "gate_results.json")
    for a in sys.argv[1:]:
        if a.startswith("--json="):
            out_path = a.split("=", 1)[1]
    if not os.path.exists(QOTC):
        print("qotc 不存在:", QOTC)
        return 2

    cache = tempfile.mkdtemp(prefix="qot_gate_cache_")
    art = tempfile.mkdtemp(prefix="qot_gate_art_")
    env = dict(os.environ)
    env["QOT_CACHE_DIR"] = cache
    results = {}
    fails = []

    try:
        # 1) 编译速度：http2_h2c 冷编 + 缓存复编
        cold_exe = os.path.join(art, "http2_cold.exe")
        rc, so, se, cold_ms = run(
            [QOTC, "mirbuild", HTTP2, "-o", cold_exe, "--mir-stats"], env=env)
        cold_stats = parse_mir_stats(se)
        if rc != 0:
            fails.append("http2 cold mirbuild rc=%d: %s" % (rc, decode(se)[:300]))
        warm_exe = os.path.join(art, "http2_warm.exe")
        rc2, _, se2, warm_ms = run(
            [QOTC, "mirbuild", HTTP2, "-o", warm_exe, "--mir-stats"], env=env)
        warm_stats = parse_mir_stats(se2)
        if rc2 != 0:
            fails.append("http2 warm mirbuild rc=%d: %s" % (rc2, decode(se2)[:300]))
        results["compile_http2_h2c"] = {
            "cold_ms": round(cold_ms, 1), "warm_ms": round(warm_ms, 1),
            "cold_stats": cold_stats, "warm_stats": warm_stats,
            "gate_cold_le_2000ms": cold_ms <= 2000.0,
        }
        if cold_ms > 2000.0:
            fails.append("http2_h2c 冷编 %.1fms > 2000ms" % cold_ms)
        if not warm_stats or warm_stats["cache_hit"] == 0:
            fails.append("函数级缓存未命中（warm stats=%r）" % (warm_stats,))

        # 2) 运行性能：gzip ×10 / http2_h2c（新 QBE AOT vs 旧 C++ -O2 AOT）
        for name, src in (("gzip_x10", os.path.join(CASES, "gzip_x10.qot")),
                          ("http2_h2c", HTTP2)):
            new_exe = os.path.join(art, name + "_new.exe")
            old_exe = os.path.join(art, name + "_old.exe")
            r1, _, e1, _ = run([QOTC, "mirbuild", src, "-o", new_exe], env=env)
            # 旧对照 = 冻结 C++ -O2 AOT（--emit=exe 保留旧后端，不受默认入口切换影响）
            r2, _, e2, _ = run([QOTC, "--in=" + src, "--emit=exe", "--out=" + old_exe], env=env)
            if r1 != 0:
                fails.append("%s mirbuild 失败: %s" % (name, decode(e1)[:200]))
                continue
            if r2 != 0:
                fails.append("%s 旧 C++ AOT (--emit=exe) 失败: %s" % (name, decode(e2)[:200]))
                continue
            try:
                new_ms, new_out = bench_exe(new_exe, ROOT)
                old_ms, old_out = bench_exe(old_exe, ROOT)
            except RuntimeError as e:
                fails.append("%s: %s" % (name, e))
                continue
            ratio = new_ms / max(old_ms, 0.001)
            stable_new = "\n".join(l for l in new_out.splitlines()
                                   if not l.startswith("gzip_x10_ms="))
            stable_old = "\n".join(l for l in old_out.splitlines()
                                   if not l.startswith("gzip_x10_ms="))
            results["runtime_" + name] = {
                "new_ms": round(new_ms, 2), "old_ms": round(old_ms, 2),
                "ratio": round(ratio, 4), "outputs_equal": stable_new == stable_old,
            }
            if stable_new != stable_old:
                fails.append("%s 新旧 AOT 输出不一致: %r vs %r" %
                             (name, stable_new[:120], stable_old[:120]))
            results["runtime_" + name]["gate_le_5pct"] = ratio <= 1.05
            if ratio > 1.05 and name == "gzip_x10":
                # 如实记为已知边界：std/gzip 的 57 万次短串拼接 + 880 万次动态算术
                # 走 qotmir_arith/qotmir_builtin_by_name 与托管 RC/采纳，相对旧
                # C++ -O2 的 qotrt_str_ipappend + 直接内建分派仍有显著差距。
                fails.append("gzip_x10 运行性能退化 %.1f%% > 5%%（已知边界，见进度文档）" %
                             ((ratio - 1) * 100))
            elif ratio > 1.05:
                fails.append("%s 新 AOT 退化 %.1f%% > 5%%" % (name, (ratio - 1) * 100))

        # 3) 内存 soak：10k 请求闭包/对象/字符串/双环
        soak_src = os.path.join(CASES, "soak_10k.qot")
        soak_exe = os.path.join(art, "soak.exe")
        rc, _, se, _ = run([QOTC, "mirbuild", soak_src, "-o", soak_exe], env=env)
        if rc != 0:
            fails.append("soak mirbuild 失败: %s" % decode(se)[:200])
        else:
            out, samples = soak_with_rss(soak_exe, ROOT)
            base = samples[0] if samples else 0
            peak = max(samples) if samples else 0
            growth_mb = (peak - base) / 1024.0
            results["soak_10k"] = {
                "output": out.strip(), "rss_start_kb": base,
                "rss_peak_kb": peak, "rss_growth_mb": round(growth_mb, 2),
                "samples": len(samples),
            }
            if "soak_acc=" not in out:
                fails.append("soak 输出异常: %r" % out[:200])
            if growth_mb > 32.0:
                fails.append("soak RSS 增长 %.1fMB > 32MB" % growth_mb)

        results["PASS"] = len(fails) == 0
        results["FAILS"] = fails
    finally:
        shutil.rmtree(cache, ignore_errors=True)
        shutil.rmtree(art, ignore_errors=True)

    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(results, f, ensure_ascii=False, indent=2)
    print(json.dumps(results, ensure_ascii=False, indent=2))
    return 0 if results["PASS"] else 1


if __name__ == "__main__":
    sys.exit(main())
