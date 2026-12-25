import glob, os, subprocess, json, collections, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
q = os.path.join(ROOT, "qotc", "qotc.exe")
os.chdir(ROOT)
sk = []
ok = 0
for f in sorted(glob.glob('testing/cases/**/*.qot', recursive=True)):
    jp = os.path.splitext(f)[0] + '.json'
    if not os.path.isfile(jp):
        continue
    try:
        j = json.load(open(jp, encoding='utf-8'))
    except Exception:
        continue
    if j.get('compile', {}).get('expect_ok') is False:
        continue
    e = j.get('expect', {})
    if ('exit' in e and e['exit'] != 0) or ('exit_not' in e and e['exit_not'] == 0):
        continue
    p = subprocess.run([q, 'mirrun', f], capture_output=True)
    if p.returncode == 0:
        ok += 1
    else:
        err = p.stderr.decode('utf-8', 'replace').replace('\x1b', '')
        err = ' | '.join(x.strip() for x in err.strip().splitlines())
        sk.append((f.replace('\\', '/'), err))
print('ok', ok, 'skip', len(sk))
c = collections.Counter(m.split(']', 2)[-1].strip()[:60] for _, m in sk)
for m, n in c.most_common():
    print(n, m)
print('---')
for f, m in sk:
    print(f, '::', m)
