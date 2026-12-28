# -*- coding: utf-8 -*-
"""S4（C++ 直译器）性能基准驱动 —— 直接计时 qotc run 本身。

为什么单独一套：`testing/run.py` 的 perf 套件测的是 index.py 的 Python
求值器、`bench_native.py` 的 interp 同理，两者都不是 C++ 直译器。本驱动
只测 `qotc run <src>` 这个真实交付形态。

## 计时口径

* 被测程序自己用 `time_now_ms()` 打点，**倒数第二行输出迭代计数、
  最后一行输出耗时毫秒**。驱动只解析这两行，因此程序内部的初始化不计入。
* 归一化成 **ns/迭代** 再做判定 —— 这样 `// @scale` 放大 N 不改变可比性。
* `wall_ms` 是子进程总墙钟；`wall - exec` 即编译开销（用来证明收益不是
  把成本挪到编译期）。

## 精度：总时长不足 100 ms 就自动放大 N

`time_now_ms` 只有 1 ms 分辨率（4.000000 的真实区间是 3.5–4.5 ms，±12%），
所以 s4_call200k 这种 4 ms 的基准在原分辨率下不可判。驱动会把带
`// @scale` 标记的行里的 N 放大，直到单次执行 ≥ `--min-ms`（默认 100 ms）
为止，再按迭代数归一 —— 于是 1 ms 的量化误差被摊薄到 <1%。

## 判定

`ns/迭代` 相对基线 > 阈值即 FAIL（默认 1.15×，与 perf 套件同口径）。
判定取 **最小值**（min of N repeats）：这台开发机的 median 会被后台负载
抬到 ±30%，min 才是可复现的能力值；疑似退化还会自动复测一轮再判。

基线：`testing/perf/perf_s4.json`（`--update` 重录）。
阶段对照：`--stage=lower|promote|ssa|auto`（`auto` 是 `qotc run` 的缺省档）。
"""
import argparse
import json
import os
import platform
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
S4 = os.path.join(HERE, 's4')
PY = sys.executable

# (名字, 一句话说明)。顺序即报告顺序。
BENCHES = [
    ('s4_fib30', '递归 fib(30)（166 万次调用）'),
    ('s4_loop15m', '直线循环累加'),
    ('s4_loop_nested', '嵌套循环（内层指令密度）'),
    ('s4_call200k', '非递归小函数调用'),
    ('s4_closure200k', '闭包动态调用（CALL_DYNAMIC）'),
    ('s4_method200k', '对象方法调用（CALL_OMETHOD）'),
    ('s4_array500k', '数组下标读改写'),
    ('s4_try50k', 'throw/catch（**同帧**，就地派发）'),
    ('s4_try_xframe', 'throw/catch（**跨帧**，逐层展开）'),
    ('s4_deep_error', 'D 层深递归后 throw（展开复杂度判据）'),
]

REGRESS_RATIO = 1.15
TIMEOUT_S = 900
SCALE_RE = re.compile(r'^(var N = )(\d+)(;.*//\s*@scale.*)$')


def qotc_default():
    if ROOT not in sys.path:
        sys.path.insert(0, ROOT)
    try:
        import qot_cache
        return qot_cache.qotc_path()
    except Exception:
        for nm in ('qotc.exe', 'qotc'):
            p = os.path.join(ROOT, 'qotc', nm)
            if os.path.exists(p):
                return p
        return None


def load_baseline(path):
    if not os.path.exists(path):
        return {}
    try:
        with open(path, 'r', encoding='utf-8') as f:
            return json.load(f)
    except Exception:
        return {}


def git_commit():
    try:
        r = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], cwd=ROOT,
                           capture_output=True, text=True, timeout=10)
        return r.stdout.strip() or 'unknown'
    except Exception:
        return 'unknown'


def rewrite_scale(text, scale):
    """把 `var N = 123;  // @scale` 换成放大后的 N。无标记则原样返回。"""
    if scale == 1:
        return text
    out = []
    for line in text.split('\n'):
        m = SCALE_RE.match(line.strip())
        if m:
            out.append('%s%d%s' % (m.group(1), int(m.group(2)) * scale, m.group(3)))
        else:
            out.append(line)
    return '\n'.join(out)


def run_once(qotc, src, stage, extra_env, timeout=TIMEOUT_S):
    cmd = [qotc, 'run', src]
    if stage:
        cmd.append('--stage=' + stage)
    env = dict(os.environ)
    env.update(extra_env)
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           encoding='utf-8', errors='replace', timeout=timeout,
                           env=env)
    except subprocess.TimeoutExpired:
        return None, None, 'timeout'
    wall = (time.perf_counter() - t0) * 1000.0
    if p.returncode != 0:
        return None, None, (p.stderr or p.stdout or '')[-300:]
    lines = [ln.strip() for ln in (p.stdout or '').replace('\r', '').split('\n')
             if ln.strip()]
    if len(lines) < 2:
        return None, None, '输出不足两行（需要「计数」「毫秒」）'
    try:
        cnt = float(lines[-2])
        ms = float(lines[-1])
    except ValueError:
        return None, None, '末两行不是数字: %r' % lines[-2:]
    if cnt <= 0:
        return None, None, '计数非正: %r' % lines[-2]
    return ms, (wall, cnt), ''


def scale_up(qotc, name, src, stage, extra_env, min_ms, max_scale):
    """返回 (ms, cnt, wall, scale, ns_per_unit, err)。

    不足 min_ms 就把 @scale 放大重跑（最多 4 轮），用最后一次的结果。
    """
    scale = 1
    for _ in range(5):
        path = os.path.join(ROOT, 'build', '_bench_%s_s%d.qot' % (name, scale))
        text = open(src, 'r', encoding='utf-8').read()
        scaled = rewrite_scale(text, scale)
        if scale != 1:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w', encoding='utf-8', newline='\n') as f:
                f.write(scaled)
        use = path if scale != 1 else src
        ms, rest, err = run_once(qotc, os.path.relpath(use, ROOT), stage, extra_env)
        if ms is None:
            if scale != 1 and os.path.exists(path):
                os.remove(path)
            return None, None, None, scale, None, err
        wall, cnt = rest
        if scale != 1 and os.path.exists(path):
            os.remove(path)
        if ms >= min_ms or not SCALE_RE.search(text) or scale >= max_scale:
            return ms, cnt, wall, scale, (ms * 1e6 / cnt), ''
        # 目标：放大到 min_ms 的 1.3 倍，留一点余量
        need = int((min_ms * 1.3) / max(ms, 0.001)) + 1
        nxt = max(scale + 1, scale * need)
        if nxt > max_scale:
            nxt = max_scale
        if nxt == scale:
            return ms, cnt, wall, scale, (ms * 1e6 / cnt), ''
        scale = nxt
    return ms, cnt, wall, scale, (ms * 1e6 / cnt), ''


def bench_ab(qa, qb, name, src, repeat, stage, extra_env, min_ms, max_scale):
    """同机对照：A/B 两个二进制**交替**测（漂移相互抵消），返回各自最小值。

    交替很重要：本机负载在分钟级波动，先测完 A 再测 B 会把「负载差」记成
    「二进制差」。一次循环里 A、B 各跑一遍，谁先谁后也每题轮换。
    """
    ta = []
    tb = []
    for i in range(repeat):
        if i % 2 == 0:
            ma, _, _, _, na, ea = scale_up(qa, name, src, stage, extra_env, min_ms, max_scale)
            mb, _, _, _, nb, eb = scale_up(qb, name, src, stage, extra_env, min_ms, max_scale)
        else:
            mb, _, _, _, nb, eb = scale_up(qb, name, src, stage, extra_env, min_ms, max_scale)
            ma, _, _, _, na, ea = scale_up(qa, name, src, stage, extra_env, min_ms, max_scale)
        if ea or eb:
            return None, None, ea or eb
        ta.append(na)
        tb.append(nb)
    return min(ta), min(tb), ''


def bench_one(qotc, name, src, repeat, stage, extra_env, min_ms, max_scale):
    """重复 repeat 次，返回 (min_ms, med_ms, min_ns, wall_med, scale)。"""
    mins = []
    meds = []
    walls = []
    scale_used = 1
    for _ in range(repeat):
        ms, cnt, wall, scale, ns, err = scale_up(qotc, name, src, stage,
                                                 extra_env, min_ms, max_scale)
        if ms is None:
            return None, None, None, None, scale, err
        mins.append((ms, cnt))
        meds.append(ms)
        walls.append(wall)
        scale_used = max(scale_used, scale)
    best_ms, best_cnt = min(mins, key=lambda t: t[0])
    meds.sort()
    walls.sort()
    med = meds[len(meds) // 2]
    return best_ms, med, best_ms * 1e6 / best_cnt, walls[len(walls) // 2], scale_used, ''


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--json', default=os.path.join(HERE, 'perf_s4.json'))
    ap.add_argument('--report', help='Markdown 报告输出路径')
    ap.add_argument('--no-fail', action='store_true', help='退化也返回 0（仅观测）')
    ap.add_argument('--regress-ratio', type=float, default=REGRESS_RATIO,
                    help='退化判定阈值（默认 %.2f）。共享开发机的 ambient 噪声可达 '
                         '±30%%%%（argparse 转义），判 FAIL 时请先复测；独占机器/CI 上保持默认。'
                         % REGRESS_RATIO)
    ap.add_argument('--qotc', help='显式指定 qotc 二进制（缺省按 qot_cache 解析；'
                                   '用于「旧二进制 vs 新二进制」同机对照）')
    ap.add_argument('--ab', metavar='OTHER_QOTC',
                    help='对照模式：与本驱动默认二进制**交替**测量，只打印两列 '
                         'ns/迭代 与比值（不写基线）。用于「优化前 vs 优化后」同机对照')
    ap.add_argument('--repeat', type=int, default=5,
                    help='每基准重复次数（报告取中位数，判定取最小值）')
    ap.add_argument('--stage', help='透传给 qotc run 的 --stage（lower/promote/ssa/auto…）')
    ap.add_argument('--only', help='只跑这些（逗号分隔，可写短名）')
    ap.add_argument('--min-ms', type=float, default=100.0,
                    help='单次执行低于该毫秒数就放大 N（默认 100；0 = 不放大）')
    ap.add_argument('--max-scale', type=int, default=64, help='N 放大上限倍数')
    ap.add_argument('--env', action='append', default=[],
                    help='额外环境变量 K=V（可重复；如 --env QOT_S4_NOFUSE=1）')
    ap.add_argument('--update', action='store_true', help='把本次结果写成新基线')
    a = ap.parse_args(argv)

    qotc = a.qotc or qotc_default()
    if not qotc or not os.path.exists(qotc):
        print('[错误] 找不到 qotc 二进制（先跑 qotc/build.bat 或 qotc/build.sh）',
              file=sys.stderr)
        return 2
    if not os.path.isabs(qotc):
        qotc = os.path.join(ROOT, qotc)

    extra_env = {}
    for kv in a.env:
        if '=' in kv:
            k, v = kv.split('=', 1)
            extra_env[k] = v

    # ---- 对照模式（优化前 vs 优化后）----
    if a.ab:
        other = a.ab if os.path.isabs(a.ab) else os.path.join(ROOT, a.ab)
        if not os.path.exists(other):
            print('[错误] --ab 指定的二进制不存在: %s' % other, file=sys.stderr)
            return 2
        print('\nS4 直译器 A/B 对照（交替测量，repeat=%d）\n' % a.repeat)
        print('A = %s' % os.path.relpath(other, ROOT))
        print('B = %s\n' % os.path.relpath(qotc, ROOT))
        print('| 基准 | A ns/迭代 | B ns/迭代 | B/A |')
        print('|---|---|---|---|')
        worst = 0.0
        for name, desc in BENCHES:
            if a.only and name not in {w if w.startswith('s4_') else 's4_' + w
                                       for w in a.only.split(',')}:
                continue
            src = os.path.join(S4, name + '.qot')
            na, nb, err = bench_ab(other, qotc, name, src, a.repeat, a.stage,
                                   extra_env, a.min_ms, a.max_scale)
            if err:
                print('| %s | - | - | %s |' % (name, err[:40]))
                continue
            ratio = nb / na if na else 0.0
            worst = max(worst, ratio)
            print('| %s | %.2f | %.2f | %.3fx |' % (name, na, nb, ratio))
        print('\n（B/A < 1 = B 更快；交替测量让本机负载漂移落在两侧）')
        return 0

    want = set()
    if a.only:
        for w in a.only.split(','):
            w = w.strip()
            if w:
                want.add(w if w.startswith('s4_') else 's4_' + w)

    stage_tag = a.stage or 'default'
    baseline = load_baseline(a.json)
    bucket = dict(baseline)
    ns_key = 'ns_per_unit'
    if stage_tag != 'default':
        bucket.setdefault('stages', {})
        if a.update:
            bucket['stages'][stage_tag] = {}

    def base_for(name):
        if stage_tag == 'default':
            rec = baseline.get(name)
        else:
            rec = ((baseline.get('stages') or {}).get(stage_tag) or {}).get(name)
        return rec if isinstance(rec, dict) else None

    meta = {
        'cpu': platform.processor() or platform.machine(),
        'os': platform.platform(),
        'python': sys.version.split()[0],
        'commit': git_commit(),
        'date': time.strftime('%Y-%m-%d %H:%M:%S'),
        'qotc': os.path.relpath(qotc, ROOT),
        'stage': stage_tag,
        'env': extra_env,
    }

    rows = []
    bad = 0
    for name, desc in BENCHES:
        if want and name not in want:
            continue
        src = os.path.join(S4, name + '.qot')
        if not os.path.exists(src):
            print('[FAIL] %-14s 缺少源文件 %s' % (name, src))
            rows.append((name, desc, None, None, None, None, None, 1, 'FAIL: 缺源文件'))
            bad += 1
            continue
        out = bench_one(qotc, name, src, a.repeat, a.stage, extra_env,
                        a.min_ms, a.max_scale)
        min_ms, med_ms, ns, wall_med, scale, err = out
        if err or ns is None:
            print('[FAIL] %-14s %s' % (name, err))
            rows.append((name, desc, None, None, None, None, None, scale, 'FAIL: ' + err))
            bad += 1
            continue

        oldrec = base_for(name)
        old = oldrec.get(ns_key) if oldrec else None
        ratio = (ns / old) if old else None
        if old is None:
            status = 'NEW'
        elif ratio > a.regress_ratio:
            # 疑似退化先复测一轮：Windows 的调度抢占/后台扫描会把整轮抬高
            # （实测同一二进制同一负载 min 76↔115 ms），复测取更小 min。
            out2 = bench_one(qotc, name, src, a.repeat, a.stage, extra_env,
                             a.min_ms, a.max_scale)
            if out2[2] is not None and out2[2] < ns:
                min_ms, med_ms, ns, wall_med, scale, _e = out2
                ratio = ns / old
            status = 'FAIL' if ratio > a.regress_ratio else 'OK'
            if status == 'FAIL':
                bad += 1
        else:
            status = 'OK'
        rows.append((name, desc, min_ms, med_ms, ns, wall_med, ratio, scale, status))

        rec = {
            ns_key: round(ns, 4),
            'exec_ms_min': round(min_ms, 3),
            'exec_ms_median': round(med_ms, 3),
            'wall_ms_median': round(wall_med, 3),
            'scale': scale,
            'repeat': a.repeat,
            'stage': stage_tag,
            'meta': meta,
        }
        if stage_tag == 'default':
            bucket[name] = rec
        else:
            bucket['stages'].setdefault(stage_tag, {})[name] = rec

    if not rows:
        print('[错误] 没有匹配的基准（--only=%s）' % a.only, file=sys.stderr)
        return 3

    hdr = ('| 基准 | ns/迭代 | 中位 ms | 墙钟中位 | 编译开销 | 放大 | 相对基线 | 判定 |\n'
           '|---|---|---|---|---|---|---|---|\n')

    def fmt_row(r):
        name, desc, min_ms, med_ms, ns, wall_med, ratio, scale, status = r
        if ns is None:
            return '| %s | - | - | - | - | - | - | %s |\n' % (name, status)
        return '| %s | %.2f | %.1f | %.1f | %.1f | x%s | %s | %s |\n' % (
            name, ns, med_ms, wall_med, wall_med - med_ms, scale,
            ('%.2fx' % ratio) if ratio else '-', status)

    table = hdr + ''.join(fmt_row(r) for r in rows)
    print('\nS4 直译器基准（stage=%s, repeat=%d, qotc=%s）\n'
          % (stage_tag, a.repeat, os.path.relpath(qotc, ROOT)))
    print(table)
    print('机器: %s / %s' % (meta['cpu'], meta['os']))
    print('commit: %s' % meta['commit'])
    if extra_env:
        print('env: %s' % ' '.join('%s=%s' % kv for kv in extra_env.items()))
    print('口径: 程序内 time_now_ms 打点 → ns/迭代（N 不足 %g ms 时自动放大）；'
          '判定取最小值的 %.2fx' % (a.min_ms, a.regress_ratio))

    if a.report:
        with open(a.report, 'w', encoding='utf-8', newline='\n') as f:
            f.write('# S4 直译器性能报告\n\n')
            f.write('- 机器: %s / %s\n' % (meta['cpu'], meta['os']))
            f.write('- qotc: %s（stage=%s）\n' % (meta['qotc'], stage_tag))
            f.write('- 重复: %d 次取最小；放大: N 不足 %g ms 时自动放大\n'
                    % (a.repeat, a.min_ms))
            f.write('- commit: %s / 时间: %s\n' % (meta['commit'], meta['date']))
            if extra_env:
                f.write('- env: %s\n' % ' '.join('%s=%s' % kv for kv in extra_env.items()))
            f.write('\n')
            f.write('| 基准 | ns/迭代 | 中位 ms | 墙钟中位 | 编译开销 | 相对基线 | 判定 |\n')
            f.write('|---|---|---|---|---|---|---|\n')
            for name, desc, min_ms, med_ms, ns, wall_med, ratio, scale, status in rows:
                if ns is None:
                    f.write('| %s | - | - | - | - | - | %s |\n' % (name, status))
                    continue
                f.write('| %s | %.2f | %.1f | %.1f | %.1f | %s | %s |\n' % (
                    name, ns, med_ms, wall_med, wall_med - med_ms,
                    ('%.2fx' % ratio) if ratio else '-', status))
            f.write('\n> ns/迭代 = 执行毫秒 × 1e6 / 迭代计数（计数由程序自己打印）；'
                    '墙钟 − 中位 = 编译开销。\n')
            f.write('> 退化判定：ns/迭代 相对基线 > %.2fx。判定用最小值是因为'
                    '本机 median 会被后台负载抬到 ±30%%。\n' % a.regress_ratio)

    if a.update or not os.path.exists(a.json):
        with open(a.json, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(bucket, f, ensure_ascii=False, indent=1)
        print('\n[完成] 已写入 %s' % os.path.relpath(a.json, ROOT))

    if a.no_fail:
        return 0
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
