# Difference map: dmap.py mine.png ref.png out.png (differences magenta, the rest dimmed)
import sys, subprocess
sys.path.insert(0, 'tools'); import png
def ld(p):
    t = '/private/tmp/claude-501/s/910443802684/t3.bmp'; subprocess.run(['sips', '-s', 'format', 'bmp', p, '--out', t], capture_output=True)
    a = open(t, 'rb').read(); o = int.from_bytes(a[10:14], 'little'); h = int.from_bytes(a[22:26], 'little', signed=True); bp = a[28] // 8; st = (320 * bp + 3) & ~3
    R = [a[o + y * st:o + y * st + 320 * bp] for y in range(240)]
    if h > 0: R.reverse()
    return [[R[y][x * bp:x * bp + 3] for x in range(320)] for y in range(240)]
A = ld(sys.argv[1]); B = ld(sys.argv[2]); out = bytearray()
for y in range(240):
    for x in range(320):
        p = B[y][x]; out += bytes([255, 0, 255]) if A[y][x] != p else bytes([p[2] // 3, p[1] // 3, p[0] // 3])
png.write(sys.argv[3], 320, 240, bytes(out))
