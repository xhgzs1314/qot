#!/usr/bin/env python3
"""S4 直译器（`qotc run`）专用性能基准驱动。

**为什么不复用 testing/run.py 的 perf 套件**：那套测的是 `index.py run`
（Python AST 求值器）与 VM 两条线，`perf.json` 里的 `interp_min_s` 是
Python 侧数字，不能用来验收 C++ 直译器。本驱动只测 `qotc run`，基线单独
落 `testing/perf/perf_s4.json`，与旧基线并列、互不覆盖。

计时口径（两条，缺一不可）：
  * `exec_ms` —— 程序内 `time_now_ms()` 前后相减，只含纯执行；末行输出。
  * `wall_ms` —— 子进程总墙钟，含前端 + lower + 进程启动；与 exec 之差即
                「编译开销」，用来证明优化没有把成本挪到编译期。

判定：`exec_ms` **最小值**相对基线最小值 > 1.15× 判 FAIL（阈值与 perf 套件
同口径）。用 min 而不是 median 是这台机器的实测结论：同样的确定性循环，
median 会被同机其它负载抬到 +30%，min 的波动 <5%。无基线时记 NEW
（`--update` 才落盘）。

用法：
  python testing/perf/bench_s4.py                  # 跑全部，对比基线
  python testing/perf/bench_s4.py --update         # 重录基线
  python testing/perf/bench_s4.py --repeat 7
  python testing/perf/bench_s4.py --only fib30,loop15m
  python testing/perf/bench_s4.py --stage=passes   # 换 LIR 阶段做对照
  python testing/perf/bench_s4.py --json out.json --report r.md

退出码：0 全绿 / 1 有退化 / 2 环境缺失（qotc 二进制找不到） / 3 基准缺失。
"""
from __future__ import annotations

import argparse
import json
import os
import platform
import re
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
S4DIR = os.path.join(HERE, 's4')
BASELINE = os.path.join(HERE, 'perf_s4.json')

if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

# 退化阈值：与 testing/run.py 的 perf 套件同口径（>1.15× 即 FAIL）。
REGRESS_RATIO = 1.15
TIMEOUT_S = 900

# 基准清单：name -> 说明（源文件 = s4/<name>.qot）。
BENCHES = [
    ('s4_fib30', 'fib(30) 递归调用（约 269 万次 CALL_USER）'),
    ('s4_loop15m', 'loop 150 万次累加（直线循环 / ARITH_GEN 密集）'),
    ('s4_call200k', 'call 20 万次小函数（非递归 CALL_USER）'),
    ('s4_closure200k', '闭包 20 万次动态调用（CALL_DYNAMIC + upvalue 读）'),
    ('s4_array500k', '数组 50 万次下标读改写（INDEX_GET/INDEX_SET 密集）'),
    ('s4_try50k', '异常热路径 5 万次 throw/catch（帧内 landing 点）'),
]

_NUM_RE = re.compile(r'^\s*(-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)\s*$')


def qotc_binary() -> str:
    """qotc 二进制路径；缺返回空串（Windows: qotc.exe / POSIX: qotc）。"""
    import qot_cache
    p = qot_cache.qotc_path()
    return p or ''


def git_commit() -> str:
    try:
        r = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'],
                           cwd=ROOT, capture_output=True, text=True, timeout=10)
        return r.stdout.strip() or 'unknown'
    except Exception:
        return 'unknown'


def parse_exec_ms(stdout: str):
    """取末行纯数字为程序内执行毫秒；解析失败返回 None。"""
    lines = [ln for ln in (stdout or '').replace('\r\n', '\n').split('\n') if ln.strip()]
    if not lines:
        return None
    m = _NUM_RE.match(lines[-1])
    if not m:
        return None
    try:
        return float(m.group(1))
    except ValueError:
        return None


def run_once(qotc: str, qot: str, stage: str, extra: list):
    cmd = [qotc, 'run', qot]
    if stage:
        cmd.append('--stage=' + stage)
    cmd.extend(extra)
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           encoding='utf-8', errors='replace', timeout=TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return None, 0, 'timeout(>%ds)' % TIMEOUT_S
    wall_ms = (time.perf_counter() - t0) * 1000.0
    if p.returncode != 0:
        return None, wall_ms, 'exit=%d stderr=%s' % (
            p.returncode, (p.stderr or '').strip()[-300:])
    exec_ms = parse_exec_ms(p.stdout)
    if exec_ms is None:
        return None, wall_ms, 'stdout 末行不是毫秒数字: %r' % ((p.stdout or '')[-200:],)
    return exec_ms, wall_ms, ''


def bench_one(qotc: str, name: str, repeat: int, stage: str, extra: list):
    """返回 (exec 中位数, wall 中位数, exec 最小值, 错误串)。错误串非空即失败。"""
    qot = os.path.join(S4DIR, name + '.qot')
    if not os.path.exists(qot):
        return None, None, None, '基准源缺失: %s' % qot
    # 预热 1 次（文件系统缓存 / 进程冷启动 / 分配器预热）
    e0, _, err = run_once(qotc, qot, stage, extra)
    if e0 is None:
        return None, None, None, '预热失败: ' + err
    execs, walls = [], []
    for _ in range(repeat):
        e, w, err = run_once(qotc, qot, stage, extra)
        if e is None:
            return None, None, None, err
        execs.append(e)
        walls.append(w)
    return (statistics.median(execs), statistics.median(walls), min(execs), '')


def load_baseline(path: str):
    if not os.path.exists(path):
        return {}
    try:
        with open(path, 'r', encoding='utf-8') as f:
            return json.load(f)
    except Exception:
        return {}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description='S4 直译器性能基准')
    # 默认 15：判定取 min，样本越多越能躲开 Windows 的调度抢占（本机实测
    # 同负载 min 会从 88ms 跳到 113ms，取样 21 次才稳定命中干净窗口）。
    ap.add_argument('--repeat', type=int, default=15,
                    help='每基准重复次数（报告取中位数，判定取最小值）')
    ap.add_argument('--update', action='store_true', help='重录基线 perf_s4.json')
    ap.add_argument('--only', help='只跑指定基准（逗号分隔）')
    ap.add_argument('--stage', default='',
                    help='显式指定 qotc run 的 LIR 阶段（lower/inline/promote/f64/'
                         'peeph/unbox/passes/ssa/auto）。缺省**不传** --stage：'
                         '测的是该二进制自己的默认档（= 出厂口径，正是验收面）')
    ap.add_argument('--extra', default='', help='附加给 qotc run 的参数（空格分隔）')
    ap.add_argument('--json', default=BASELINE, help='基线/结果 JSON 路径')
    ap.add_argument('--report', help='Markdown 报告输出路径')
    ap.add_argument('--no-fail', action='store_true', help='退化也返回 0（仅观测）')
    ap.add_argument('--regress-ratio', type=float, default=REGRESS_RATIO,
                    help='退化判定阈值（默认 %.2f）。共享开发机的 ambient 噪声可达 '
                         '±30%%，判 FAIL 时请先复测；独占机器/CI 上保持默认。'
                         % REGRESS_RATIO)
    ap.add_argument('--qotc', help='显式指定 qotc 二进制（缺省按 qot_cache 解析；'
                                  '用于「旧二进制 vs 新二进制」同机对照）')
    args = ap.parse_args(argv)

    qotc = os.path.abspath(args.qotc) if args.qotc else qotc_binary()
    if not qotc or not os.path.exists(qotc):
        print('[错误] 找不到 qotc 二进制（qotc/qotc.exe 或 qotc/qotc，或用 --qotc 指定）：'
              '先跑 qotc/build.bat 或 bash qotc/build.sh', file=sys.stderr)
        return 2

    want = None
    if args.only:
        want = {s.strip() for s in args.only.split(',') if s.strip()}
        # 允许只写短名（fib30 / loop15m / call200k）
        want = {w if w.startswith('s4_') else 's4_' + w for w in want}

    extra = args.extra.split() if args.extra else []
    baseline = load_baseline(args.json)
    stage_tag = args.stage or 'default'

    # 基线按 stage 分桶：不传 --stage（默认档 = 出厂口径）落顶层，显式
    # --stage=* 落 stages.<stage>，互不覆盖（对照实验不污染验收基线）。
    bucket = dict(baseline)
    if stage_tag != 'default':
        bucket.setdefault('stages', {})
        if args.update:
            bucket['stages'][stage_tag] = {}

    def base_for(name: str):
        """返回基线记录（dict）或 None。"""
        if stage_tag == 'default':
            rec = baseline.get(name)
        else:
            st = (baseline.get('stages') or {}).get(stage_tag) or {}
            rec = st.get(name)
        return rec if isinstance(rec, dict) else None

    meta = {
        'cpu': platform.processor() or platform.machine(),
        'os': platform.platform(),
        'python': sys.version.split()[0],
        'commit': git_commit(),
        'date': time.strftime('%Y-%m-%d %H:%M:%S'),
        'qotc': os.path.relpath(qotc, ROOT),
    }

    rows = []
    bad = 0
    for name, desc in BENCHES:
        if want and name not in want:
            continue
        exec_ms, wall_ms, min_ms, err = bench_one(qotc, name, args.repeat,
                                                  args.stage, extra)
        if exec_ms is None:
            print('[FAIL] %-12s %s' % (name, err))
            rows.append((name, desc, None, None, None, None, 'FAIL: ' + err))
            bad += 1
            continue
        # 退化判据取 **min** 而不是 median：本套件全是确定性 CPU 密集循环，
        # min 对「机器上同时还跑着别的活」不敏感（median 实测能到 ±30%）。
        # 基线缺 min 时退回 median（老基线兼容）。
        oldrec = base_for(name)
        old = None
        if oldrec is not None:
            old = oldrec.get('exec_ms_min') or oldrec.get('exec_ms_median')
        ratio = (min_ms / old) if old else None
        if old is None:
            status = 'NEW'
        elif ratio > args.regress_ratio:
            # 疑似退化先复测一轮：Windows 上的调度抢占/后台扫描会让整轮 min
            # 一起抬高（实测同一二进制同一负载 104~308ms），复测取更小 min。
            e2, w2, m2, err2 = bench_one(qotc, name, args.repeat, args.stage, extra)
            if e2 is not None and m2 < min_ms:
                exec_ms, wall_ms, min_ms = e2, w2, m2
                ratio = min_ms / old
            if ratio > args.regress_ratio:
                status = 'FAIL'
                bad += 1
            else:
                status = 'OK'
        else:
            status = 'OK'
        rows.append((name, desc, exec_ms, wall_ms, min_ms, ratio, status))
        rec = {
            'exec_ms_median': round(exec_ms, 3),
            'exec_ms_min': round(min_ms, 3),
            'wall_ms_median': round(wall_ms, 3),
            'repeat': args.repeat,
            'stage': stage_tag,
            'meta': meta,
        }
        if stage_tag == 'default':
            bucket[name] = rec
        else:
            bucket['stages'].setdefault(stage_tag, {})[name] = rec

    if not rows:
        print('[错误] 没有匹配的基准（--only=%s）' % args.only, file=sys.stderr)
        return 3

    # 报告
    hdr = ('| 基准 | exec 中位数 | exec 最小 | wall 中位数 | 编译开销 | 最小/基线 | 判定 |\n'
           '|---|---|---|---|---|---|---|\n')
    body = ''
    for name, desc, exec_ms, wall_ms, min_ms, ratio, status in rows:
        if exec_ms is None:
            body += '| %s | - | - | - | - | - | %s |\n' % (name, status)
            continue
        body += '| %s | %.1f ms | %.1f ms | %.1f ms | %.1f ms | %s | %s |\n' % (
            name, exec_ms, min_ms, wall_ms, wall_ms - exec_ms,
            ('%.2fx' % ratio) if ratio else '-', status)
    table = hdr + body
    print('\nS4 直译器基准（stage=%s, repeat=%d）\n' % (stage_tag, args.repeat))
    print(table)
    print('机器: %s / %s' % (meta['cpu'], meta['os']))
    print('commit: %s' % meta['commit'])

    if args.report:
        with open(args.report, 'w', encoding='utf-8') as f:
            f.write('# S4 直译器性能报告\n\n')
            f.write('- 机器: %s / %s\n- Python: %s\n- commit: %s\n- 时间: %s\n'
                    '- stage: %s / repeat: %d\n- qotc: %s\n\n'
                    % (meta['cpu'], meta['os'], meta['python'], meta['commit'],
                       meta['date'], stage_tag, args.repeat, meta['qotc']))
            f.write(table)
            f.write('\n> exec = 程序内 `time_now_ms()` 差值（纯执行）；'
                    'wall = 子进程总墙钟；编译开销 = wall − exec。\n'
                    '> 退化判定：exec **最小值** 相对基线最小值 > %.2fx。'
                    '用 min 是因为本机 median 会被后台负载抬到 ±30%%；'
                    '共享开发机上偶发假红请复测。\n'
                    % args.regress_ratio)

    if args.update or not os.path.exists(args.json):
        os.makedirs(os.path.dirname(args.json) or '.', exist_ok=True)
        with open(args.json, 'w', encoding='utf-8') as f:
            json.dump(bucket, f, indent=1, ensure_ascii=False)
        print('\n[基线] 已写入 %s' % os.path.relpath(args.json, ROOT))

    return 0 if (bad == 0 or args.no_fail) else 1


if __name__ == '__main__':
    sys.exit(main())
