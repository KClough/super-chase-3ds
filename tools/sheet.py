# sheet.py out.png cols img... : half-size contact sheet
import sys, os; sys.path.insert(0, os.path.dirname(__file__)); import png
out, cols, files = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
W, H = 160, 120; rows = (len(files) + cols - 1) // cols
o = bytearray(W * cols * H * rows * 3)
for i, f in enumerate(files):
    w, h, a = png.read(f); cx, cy = i % cols, i // cols
    for y in range(H):
        for x in range(W):
            s = ((y * 2) * w + x * 2) * 3; d = ((cy * H + y) * W * cols + cx * W + x) * 3
            o[d:d + 3] = a[s:s + 3]
png.write(out, W * cols, H * rows, bytes(o))
