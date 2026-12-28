# -*- coding: utf-8 -*-
"""astcomopt 对拍：Python optimize_ast vs qotc --emit=astopt（规范 dump）。

用法：
    python qotc/tools/cmp_astopt.py [--filter=...] [--verbose] [--limit=N]

约定：
  * Python 侧 #ERROR（解析失败）/ qotc 失败 → 都算「两侧失败」PASS；
  * Python 侧 #OPTFAIL / #DUMPFAIL（astcomopt 自身崩溃）→ 记入 skipped
    （qotc 侧不复制崩溃，见 qotc/docs/deviations.md）；
  * dump 逐字节一致才算 PASS。
退出码：0 全一致 / 1 有差异 / 2 基建缺失。
"""
import argparse
import glob
import io
import os
import subprocess
import sys


# ---------------------------------------------------------------- qotc-only 用例
# 首行注释含 `qotc-only` 的用例：新语言特性只在 qotc 落地（Python 前端已退场），
# 与退休前端的逐字节对拍对它没有判据意义 → 显式 SKIP（计数可见，不静默吞掉）。
QOTC_ONLY_MARK = 'qotc-only'


def is_qotc_only(path):
    try:
        with io.open(path, encoding='utf-8') as f:
            head = f.read(4096)
    except OSError:
        return False
    return QOTC_ONLY_MARK in head


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QOTC = os.path.join(ROOT, 'qotc', 'qotc.exe' if os.name == 'nt' else 'qotc')
ASTOPT_PY = os.path.join(ROOT, 'qotc', 'tools', 'astopt_py.py')
WORK = os.path.join(ROOT, 'testing', '.artifacts', 'astoptcmp')

PATTERNS = [
    'testing/cases/**/*.qot',
    'testing/corpus/**/*.qot',
    'examples/**/*.qot',
    'std/**/*.qot',
    'testing/gui/**/*.qot',
    'testing/bench/**/*.qot',
]


def collect():
    files = []
    for pat in PATTERNS:
        files += glob.glob(os.path.join(ROOT, pat), recursive=True)
    return sorted(set(os.path.normpath(p) for p in files))


def read(path):
    with open(path, 'rb') as f:
        return f.read().decode('utf-8', 'replace')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--filter', default='')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--limit', type=int, default=0)
    args = ap.parse_args()

    if not os.path.exists(QOTC):
        print('[FAIL] 缺少 %s（先跑 qotc\\build.bat）' % QOTC)
        return 2
    os.makedirs(WORK, exist_ok=True)

    files = [p for p in collect() if args.filter in p.replace('\\', '/')]
    if args.limit:
        files = files[:args.limit]
    if not files:
        print('[FAIL] 没有匹配的语料')
        return 2

    passed = 0
    failed = []
    skipped = []
    for i, path in enumerate(files):
        rel = os.path.relpath(path, ROOT)
        if is_qotc_only(path):
            skipped.append((rel, 'qotc-only 用例：Python 前端已退场'))
            print('SKIP %s（qotc-only 用例：Python 前端已退场）' % rel)
            continue
        out_py = os.path.join(WORK, 'py_%05d.txt' % i)
        out_cpp = os.path.join(WORK, 'cpp_%05d.txt' % i)
        has_req = False
        try:
            with open(path, encoding='utf-8') as f:
                has_req = 'require ' in f.read()
        except OSError:
            pass
        extra = ['--inline'] if has_req else []
        # 上一轮的同名产物必须清掉：否则"本侧失败"会被旧文件伪装成成功
        # （err_unterminated_string 曾因此报出假 FAIL）。
        for stale in (out_py, out_cpp):
            try:
                os.remove(stale)
            except OSError:
                pass
        py = subprocess.run([sys.executable, ASTOPT_PY, '--in', path,
                             '--out', out_py] + extra, capture_output=True)
        cc = subprocess.run([QOTC, '--in=' + path, '--emit=astopt',
                             '--out=' + out_cpp, '--no-color'] + extra,
                            capture_output=True)
        if not (os.path.exists(out_py) and os.path.exists(out_cpp)):
            # 缺产物 = 该侧失败（Python 侧 error_system 会直接 sys.exit 不落
            # 文件）；两侧都失败算 PASS。
            a_missing = not os.path.exists(out_py)
            b_missing = not os.path.exists(out_cpp)
            if a_missing and b_missing:
                passed += 1
                if args.verbose:
                    print('PASS %s (both failed rc=%d/%d)' %
                          (rel, py.returncode, cc.returncode))
                continue
            if a_missing and b_missing is False and read(out_cpp).strip().startswith('#ERROR'):
                passed += 1
                continue
            failed.append(rel)
            print('FAIL %s (missing output, py_rc=%d cpp_rc=%d py=%s cpp=%s)' %
                  (rel, py.returncode, cc.returncode, a_missing, b_missing))
            continue
        a = read(out_py).strip()
        b = read(out_cpp).strip()
        if a.startswith('#OPTFAIL') or a.startswith('#DUMPFAIL'):
            skipped.append((rel, a))
            if args.verbose:
                print('SKIP %s (%s)' % (rel, a))
            continue
        if a.startswith('#ERROR') or b.startswith('#ERROR'):
            if a.startswith('#ERROR') and b.startswith('#ERROR'):
                passed += 1
                if args.verbose:
                    print('PASS %s (both error)' % rel)
            else:
                failed.append(rel)
                print('FAIL %s (one side error: py=%s cpp=%s)' %
                      (rel, a[:40], b[:40]))
            continue
        if a == b:
            passed += 1
            if args.verbose:
                print('PASS %s' % rel)
        else:
            failed.append(rel)
            k = 0
            while k < len(a) and k < len(b) and a[k] == b[k]:
                k += 1
            lo = max(0, k - 120)
            print('FAIL %s (首差 @%d)' % (rel, k))
            print('  py : ...%s...' % a[lo:k + 200])
            print('  cpp: ...%s...' % b[lo:k + 200])

    print()
    print('astopt 对拍：PASS %d / FAIL %d / SKIP %d（共 %d）' %
          (passed, len(failed), len(skipped), len(files)))
    for rel, why in skipped[:20]:
        print('  SKIP %s %s' % (rel, why))
    return 0 if not failed else 1


if __name__ == '__main__':
    sys.exit(main())
