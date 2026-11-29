"""S4 直译器对拍：qotc_s4 run vs 指定 oracle（默认 AOT exe）。

用法：python qotc/tools/interp_smoke.py [--suite interp|native|all]
                                      [--oracle aot|py] [--limit N]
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
    a = ap.parse_args()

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
    for idx, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if a.oracle == 'py':
            rc2, out2 = run([PY, 'index.py', 'run', rel])
        else:
            exe = os.path.join(ART, 'case_%03d.exe' % idx)
            rc, _ = run([PY, 'index.py', 'aot', rel, exe, '--dev'])
            if rc != 0 or not os.path.exists(exe):
                skip += 1
                continue
            rc2, out2 = run([exe])
        rc1, out1 = run([QOTC, 'run', rel])
        if rc1 == rc2 and out1 == out2:
            ok += 1
            print('[ OK ] %s' % rel)
        else:
            bad += 1
            print('[FAIL] %s  rc=%s/%s' % (rel, rc1, rc2))
            for k in range(max(len(out1), len(out2))):
                x = out1[k] if k < len(out1) else '<eof>'
                y = out2[k] if k < len(out2) else '<eof>'
                if x != y:
                    print('       line %d: s4=%r  aot=%r' % (k, x, y))
                    break
    print('interp_smoke: %d ok / %d bad / %d skip (共 %d, oracle=%s)' %
          (ok, bad, skip, len(files), a.oracle))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
