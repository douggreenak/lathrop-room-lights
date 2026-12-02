# Draws the app icons (a light bulb on the page's blue) as PNGs with only the standard library.
import zlib, struct, math, sys
def png(path, n, maskable):
    S = 2; rows = []
    bg = (0x00, 0x66, 0x8B); fg = (0xC4, 0xE7, 0xFF); amber = (0xFF, 0xD5, 0x4F)
    k = 0.62 if maskable else 0.86          # maskable icons keep content inside the central safe zone
    def px(x, y):                            # x,y in 0..1
        r = 0.22
        if not maskable:                     # rounded square, transparent corners
            dx = max(abs(x - .5) - (.5 - r), 0); dy = max(abs(y - .5) - (.5 - r), 0)
            if math.hypot(dx, dy) > r: return (0, 0, 0, 0)
        u = (x - .5) / k + .5; v = (y - .5) / k + .5
        c = bg
        if math.hypot(u - .5, v - .40) < .25: c = amber
        elif .5 - .12 < u < .5 + .12 and .62 < v < .80: c = fg                      # base
        elif .5 - .10 < u < .5 + .10 and .80 <= v < .85: c = fg
        elif .5 - .10 < u < .5 + .10 and .55 < v <= .62: c = amber                  # neck
        return c + (255,)
    for j in range(n):
        row = bytearray([0])
        for i in range(n):
            a = [px((i + (sx + .5) / S) / n, (j + (sy + .5) / S) / n) for sx in range(S) for sy in range(S)]
            al = sum(p[3] for p in a)
            if al == 0: row += bytes(4); continue
            row += bytes([sum(p[c] * p[3] for p in a) // al for c in range(3)] + [al // len(a)])
        rows.append(bytes(row))
    def ch(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 6, 0, 0, 0)) + ch(b'IDAT', zlib.compress(b''.join(rows), 9)) + ch(b'IEND', b''))
png('icon-192.png', 192, False); png('icon-512.png', 512, False); png('icon-maskable-512.png', 512, True); png('apple-touch-icon.png', 180, True)
