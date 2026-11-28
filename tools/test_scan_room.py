#!/usr/bin/env python3
"""Checks the parts of scan_room.py that do not need COLMAP: points3D.bin reader, trimming, PLY writer."""
import os, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scan_room as s

def fake_points3d(path, pts):
    with open(path, 'wb') as f:
        f.write(struct.pack('<Q', len(pts)))
        for i, (x, y, z, r, g, b) in enumerate(pts):
            f.write(struct.pack('<QdddBBBdQ', i + 1, x, y, z, r, g, b, 0.5, 2))
            f.write(struct.pack('<iiii', 1, i, 2, i))        # 2 track entries

ok = True
def check(name, c):
    global ok; ok &= bool(c); print(('PASS ' if c else 'FAIL ') + name)

with tempfile.TemporaryDirectory() as d:
    pts = [(i * 0.01, (i % 7) * 0.1, (i % 11) * 0.1, i % 256, (i * 3) % 256, (i * 7) % 256) for i in range(1000)]
    pts.append((500.0, 500.0, 500.0, 1, 2, 3))              # a stray far-off point
    bin_path = os.path.join(d, 'points3D.bin'); fake_points3d(bin_path, pts)
    got = s.read_points3d_bin(bin_path)
    check('reads every point', len(got) == len(pts))
    check('xyz + color survive', got[5] == pts[5] and got[999][3:] == pts[999][3:])
    trimmed = s.trim_outliers(got)
    check('stray point removed', len(trimmed) == len(got) - 1 and all(p[0] < 100 for p in trimmed))
    ply = os.path.join(d, 'room.ply'); s.write_ply(ply, trimmed)
    raw = open(ply, 'rb').read(); end = raw.index(b'end_header\n') + len(b'end_header\n')
    check('ply size = header + 15 bytes/point', len(raw) - end == 15 * len(trimmed))
    x, y, z, r, g, b = struct.unpack('<fffBBB', raw[end + 15 * 5:end + 15 * 6])
    check('ply point 5 matches', abs(x - pts[5][0]) < 1e-5 and (r, g, b) == pts[5][3:])
    # frame extraction against a generated test video
    vid = os.path.join(d, 't.mp4')
    subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc=size=640x360:rate=10:duration=15', vid], check=True)
    n = s.extract_frames(vid, os.path.join(d, 'frames'), 2, 400, 320)
    check('ffmpeg frame extraction (15 s at 2 fps = 30)', n == 30)
    check('frames renumbered 00001..', sorted(os.listdir(os.path.join(d, 'frames')))[0] == '00001.jpg' and not any(f.startswith('raw_') for f in os.listdir(os.path.join(d, 'frames'))))
    fd = os.path.join(d, 'sharp'); os.makedirs(fd)
    for i, size in enumerate([100, 900, 300, 50, 60, 70]):            # two groups of three; the biggest file wins
        open(os.path.join(fd, f'raw_{i+1:05d}.jpg'), 'wb').write(b'x' * size)
    kept = s.pick_sharpest(fd, 3)
    check('keeps the sharpest frame of each group', kept == 2 and os.path.getsize(os.path.join(fd, '00001.jpg')) == 900 and os.path.getsize(os.path.join(fd, '00002.jpg')) == 70)
sys.exit(0 if ok else 1)
