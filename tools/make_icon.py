"""Genera res/vyzua.ico: un cubo isometrico con una cara de cada color. Solo biblioteca estandar."""
import math, struct, sys, zlib

def poly(cx, cy, r, ids):
    pts = [(cx + r * math.cos(math.radians(60 * k - 90)), cy + r * math.sin(math.radians(60 * k - 90))) for k in range(6)]
    return [(cx, cy) if i < 0 else pts[i] for i in ids]

def inside(p, x, y, grow):
    s = [(b[0]-a[0])*(y-a[1]) - (b[1]-a[1])*(x-a[0]) + grow*math.dist(a, b) for a, b in zip(p, p[1:]+p[:1])]
    return all(v >= 0 for v in s)

def png(n):
    c, r = n / 2, n * 0.49
    faces = [(poly(c, c, r, i), col) for i, col in (((5, 0, 1, -1), (0x6F, 0xA8, 0xFF)), ((-1, 1, 2, 3), (0xF2, 0x90, 0x3D)), ((5, -1, 3, 4), (0x2B, 0x5F, 0xCF)))]
    gap = -max(0.012 * n, 0.25)
    S, rows = 5, bytearray()
    for y in range(n):
        rows.append(0)
        for x in range(n):
            acc, hit = [0, 0, 0], 0
            for j in range(S):
                for i in range(S):
                    for p, col in faces:
                        if inside(p, x + (i + .5) / S, y + (j + .5) / S, gap):
                            hit += 1
                            for k in range(3): acc[k] += col[k]
                            break
            rows += bytes([v // hit for v in acc] + [hit * 255 // (S * S)]) if hit else b"\0\0\0\0"
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b"")

sizes = [16, 20, 24, 32, 48, 64, 256]
imgs = [png(n) for n in sizes]
out, off = struct.pack("<HHH", 0, 1, len(sizes)), 6 + 16 * len(sizes)
for n, d in zip(sizes, imgs):
    out += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), off)
    off += len(d)
open(sys.argv[1], "wb").write(out + b"".join(imgs))
