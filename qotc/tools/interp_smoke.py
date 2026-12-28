"""S4 直译器对拍：qotc run vs 指定 oracle（默认 AOT exe）。

用法：python qotc/tools/interp_smoke.py [--suite interp|native|all]
                                      [--oracle aot|py] [--limit N] [--dev]
                                      [--stages lower,promote,ssa,auto]

oracle 口径：默认走**生产管线**（与 testing/run.py 的 native 套件同口径：
-O2 + 静态链接）。`--dev` 的（-O1 + 动态链接）只作编译速度优化档，**不能**
当对拍基准 —— -O1 下生成的帧不收缩，err_depth_limit（dn(6000) → depth
5001）这类用例会在 Windows 1MB 主线程栈上先爆栈（0xC00000FD），把 AOT 侧
的 dev 档弱点误报成直译器回归。

`--stages`：同一份源码在**多个 --stage 档位**下都必须与 oracle 逐行一致。
这是「LIR pass 只是优化、不许改语义」的硬护栏 —— `qotc run` 的默认档是
`auto`（生产全链 + 递归函数回滚），逐档对拍能同时钉住
「回滚没有改变可观察行为」与「F64 拆分与通用路径同果」。
"""
import argparse
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
PY = sys.executable
ART = os.path.join(ROOT, 'testing', '.artifacts', 's4_smoke')


def norm(text):
    return [ln.rstrip() for ln in text.replace('\r\n', '\n').split('\n') if ln.strip()]


def run(cmd, timeout=60):
    try:
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           encoding='utf-8', errors='replace', timeout=timeout)
        return p.returncode, norm(p.stdout)
    except subprocess.TimeoutExpired:
        return -1, ['<timeout>']


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--suite', default='native')
    ap.add_argument('--oracle', default='aot', choices=['aot', 'py'])
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--dev', action='store_true',
                    help='oracle 用 R0 dev 档（-O1）编译；会放大 AOT 栈占用，'
                         '深度类用例可能假红，仅作快速自检用')
    ap.add_argument('--stages', default='',
                    help='逗号分隔的 LIR 阶段（lower/inline/promote/f64/peeph/'
                         'unbox/passes/ssa/auto）；给定时每个阶段都要与 oracle '
                         '一致。缺省只用二进制自身默认档（= 出厂口径）')
    a = ap.parse_args()

    stages = [s.strip() for s in a.stages.split(',') if s.strip()] if a.stages else ['']

    os.makedirs(ART, exist_ok=True)
    dirs = {'interp': ['testing/cases/interp'],
            'native': ['testing/cases/native'],
            'all': ['testing/cases/interp', 'testing/cases/native']}[a.suite]
    files = []
    for d in dirs:
        files += sorted(glob.glob(os.path.join(ROOT, d, '*.qot')))
    if a.limit:
        files = files[:a.limit]

    ok = bad = skip = 0
    per_stage = {s or 'default': 0 for s in stages}
    for idx, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if a.oracle == 'py':
            rc2, out2 = run([PY, 'index.py', 'run', rel])
        else:
            exe = os.path.join(ART, 'case_%03d.exe' % idx)
            if os.path.exists(exe):
                os.remove(exe)
            # §11 语义同源：默认入口双后端（MIR 直译器 qotc run vs QBE AOT qotc build）。
            cmd = [QOTC, 'build', rel, '-o', exe]
            rc, _ = run(cmd, timeout=300)
            if rc != 0 or not os.path.exists(exe):
                skip += 1
                continue
            rc2, out2 = run([exe])
        case_ok = True
        for s in stages:
            tag = s or 'default'
            cmd = [QOTC, 'run', rel] + (['--stage=' + s] if s else [])
            rc1, out1 = run(cmd)
            if rc1 == rc2 and out1 == out2:
                continue
            case_ok = False
            per_stage[tag] += 1
            print('[FAIL %s] %s  rc=%s/%s' % (tag, rel, rc1, rc2))
            for k in range(max(len(out1), len(out2))):
                x = out1[k] if k < len(out1) else '<eof>'
                y = out2[k] if k < len(out2) else '<eof>'
                if x != y:
                    print('       line %d: s4=%r  oracle=%r' % (k, x, y))
                    break
        if case_ok:
            ok += 1
            print('[ OK ] %s' % rel)
        else:
            bad += 1
    print('interp_smoke: %d ok / %d bad / %d skip (共 %d, oracle=%s%s)' %
          (ok, bad, skip, len(files), a.oracle,
           '' if not a.stages else ', stages=' + ','.join(per_stage)))
    if a.stages:
        for tag, n in per_stage.items():
            print('  stage %-8s %s' % (tag, 'OK' if n == 0 else '%d FAIL' % n))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
