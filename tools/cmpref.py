# Compare Mac frames with MAME's (ref/superchsu_<n>.png): python3 tools/cmpref.py <dir with shot_<n>.png> [frames]
import sys, subprocess, os
d = sys.argv[1]; S = os.environ.get('TMPDIR', '/tmp')
def ld(p):
    b = p + '.bmp'; subprocess.run(['sips', '-s', 'format', 'bmp', p, '--out', b], capture_output=True)
    a = open(b, 'rb').read(); o = int.from_bytes(a[10:14], 'little'); h = int.from_bytes(a[22:26], 'little', signed=True); bp = a[28] // 8
    st = (320 * bp + 3) & ~3; rows = [a[o + y * st:o + y * st + 320 * bp] for y in range(240)]
    if h > 0: rows.reverse()
    return [[r[x * bp:x * bp + 3] for x in range(320)] for r in rows]
frames = [int(x) for x in sys.argv[2].split(',')] if len(sys.argv) > 2 else range(300, 6001, 300)
for f in frames:
    A = ld(f'{d}/shot_{f}.png'); B = ld(os.environ.get('REF', 'ref') + f'/superchsu_{f}.png')
    bad = [(x, y) for y in range(240) for x in range(320) if A[y][x] != B[y][x]]
    if bad:
        xs = [p[0] for p in bad]; ys = [p[1] for p in bad]
        print(f, len(bad), 'box', min(xs), min(ys), max(xs), max(ys))
    else: print(f, 0)
