"""Average the PS2_GPU_PROFILE windows of some runs over a range of fields.

gpusum.py LOW HIGH RUN...   (run folders under build/)"""
import re
import sys

NAMES = ['uploads', 'scene', 'alpha-copy', 'self-copy', 'wrap', 'occlusion', 'overlay', 'final']
lo, hi = int(sys.argv[1]), int(sys.argv[2])
print('%-14s %3s %6s | %s | %7s %9s %8s' % (
    'run', 'n', 'total', ' '.join('%10s' % n for n in NAMES), 'copies', 'Mpixels', 'gpu-speed'))
for run in sys.argv[3:]:
    rows, speed, take = [], [], False
    for line in open('build/%s/log.txt' % run, errors='replace'):
        m = re.match(r'gpu-window: field=(\d+) frames=(\d+) ms ([\d. ]+) counts (.*)', line)
        if m:
            take = lo <= int(m[1]) <= hi
            if take:
                c = dict(kv.split('=') for kv in m[4].split())
                rows.append((int(m[2]), [float(x) for x in m[3].split()],
                             float(c['date']), float(c['datepx'])))
        m = re.search(r'alive: vblank pump at field (\d+)', line)
        if m:
            take = lo <= int(m[1]) <= hi + 600
        g = re.match(r'gpu-speed: .*execution_ms avg=([\d.]+)', line)
        if g:
            speed.append(float(g[1]))
    if rows:
        n = sum(r[0] for r in rows)
        ms = [sum(r[0] * r[1][k] for r in rows) / n for k in range(len(NAMES))]
        print('%-14s %3d %6.2f | %s | %7.1f %9.1f %8s' % (
            run, len(rows), sum(ms), ' '.join('%10.2f' % v for v in ms),
            sum(r[0] * r[2] for r in rows) / n, sum(r[0] * r[3] for r in rows) / n, ''))
    else:
        print('%-14s no profile windows; last gpu-speed averages: %s' % (run, speed[-8:-1]))
