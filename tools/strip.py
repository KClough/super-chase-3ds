# Crop the same box from several pictures into one strip: strip.py out.png x y w h pic...
import sys, subprocess
sys.path.insert(0, 'tools'); import png
out, x0, y0, w, h = sys.argv[1], *map(int, sys.argv[2:6]); pics = sys.argv[6:]
cols = 4; rows = (len(pics) + cols - 1) // cols; W = cols * (w + 2); H = rows * (h + 2); buf = bytearray(W * H * 3)
for k, p in enumerate(pics):
    t = '/private/tmp/claude-501/s/910443802684/t.bmp'; subprocess.run(['sips', '-s', 'format', 'bmp', p, '--out', t], capture_output=True)
    a = open(t, 'rb').read(); o = int.from_bytes(a[10:14], 'little'); pw = int.from_bytes(a[18:22], 'little'); ph = int.from_bytes(a[22:26], 'little', signed=True); bp = a[28] // 8; st = (pw * bp + 3) & ~3
    ox = (k % cols) * (w + 2); oy = (k // cols) * (h + 2)
    for y in range(h):
        sy = y0 + y; ry = (ph - 1 - sy) if ph > 0 else sy
        for x in range(w):
            i = o + ry * st + (x0 + x) * bp; j = ((oy + y) * W + ox + x) * 3; buf[j:j + 3] = bytes([a[i + 2], a[i + 1], a[i]])
png.write(out, W, H, bytes(buf))
