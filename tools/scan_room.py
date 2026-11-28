#!/usr/bin/env python3
"""Turn a video of a room into a colored 3D point cloud (PLY) for the Room tab in web/index.html.

    python3 tools/scan_room.py my_room.mp4 -o scan_out

What it does
  1. ffmpeg pulls still frames out of the video.
  2. COLMAP (structure-from-motion) works out where the camera was for every frame and builds a 3D
     point cloud with the real colors from the video.
  3. The result is written to <out>/room.ply. Open that file in the Room tab.

You need ffmpeg and COLMAP installed (COLMAP: `sudo apt install colmap` or `brew install colmap`).
COLMAP's dense step needs an NVIDIA GPU. Without one you get the sparse cloud: thousands of colored points
on edges and textured surfaces. That is enough to place lights, but it will not look like a solid surface.

Only the Python standard library is used.
"""
import argparse, os, shutil, struct, subprocess, sys

def run(cmd):
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)

def need(tool, hint):
    if shutil.which(tool) is None:
        sys.exit(f"'{tool}' was not found. {hint}")

def extract_frames(video, frames_dir, fps, max_frames, width):
    os.makedirs(frames_dir, exist_ok=True)
    for f in os.listdir(frames_dir):
        if f.endswith('.jpg'): os.remove(os.path.join(frames_dir, f))
    run(['ffmpeg', '-v', 'error', '-y', '-i', video, '-vf', f'fps={fps},scale={width}:-2',
         '-qscale:v', '2', '-frames:v', str(max_frames), os.path.join(frames_dir, '%05d.jpg')])
    n = len([f for f in os.listdir(frames_dir) if f.endswith('.jpg')])
    if n < 20:
        sys.exit(f'Only {n} frames came out of the video. Film a longer, slower walk-around (at least 30 seconds) or raise --fps.')
    return n

# ---- COLMAP sparse model (points3D.bin) -> list of (x, y, z, r, g, b) --------------------------------
def read_points3d_bin(path):
    pts = []
    with open(path, 'rb') as f:
        (n,) = struct.unpack('<Q', f.read(8))
        for _ in range(n):
            _id, x, y, z, r, g, b, _err, tl = struct.unpack('<QdddBBBdQ', f.read(8 + 24 + 3 + 8 + 8))
            f.seek(8 * tl, 1)           # track: tl x (int32 image_id, int32 point2D_idx)
            pts.append((x, y, z, r, g, b))
    return pts

def trim_outliers(pts, lo=0.01, hi=0.99, pad=0.25):
    """Drop stray points far outside the main body (bad matches). Keeps the 1%..99% box plus padding."""
    if len(pts) < 200: return pts
    keep_lo, keep_hi = [], []
    for a in range(3):
        v = sorted(p[a] for p in pts)
        l, h = v[int(lo * (len(v) - 1))], v[int(hi * (len(v) - 1))]
        keep_lo.append(l - pad * (h - l)); keep_hi.append(h + pad * (h - l))
    return [p for p in pts if all(keep_lo[a] <= p[a] <= keep_hi[a] for a in range(3))]

def write_ply(path, pts):
    with open(path, 'wb') as f:
        f.write(('ply\nformat binary_little_endian 1.0\nelement vertex %d\n'
                 'property float x\nproperty float y\nproperty float z\n'
                 'property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n' % len(pts)).encode())
        for x, y, z, r, g, b in pts:
            f.write(struct.pack('<fffBBB', x, y, z, r, g, b))

def largest_sparse_model(sparse_dir):
    best, best_size = None, -1
    for d in sorted(os.listdir(sparse_dir)):
        p = os.path.join(sparse_dir, d, 'points3D.bin')
        if os.path.isfile(p) and os.path.getsize(p) > best_size: best, best_size = p, os.path.getsize(p)
    return best

def has_nvidia():
    return shutil.which('nvidia-smi') is not None

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('video'); ap.add_argument('-o', '--out', default='scan_out')
    ap.add_argument('--fps', type=float, default=2, help='frames per second to take from the video (default 2)')
    ap.add_argument('--max-frames', type=int, default=400, help='stop after this many frames (default 400)')
    ap.add_argument('--width', type=int, default=1600, help='frame width in pixels (default 1600)')
    ap.add_argument('--quality', choices=['low', 'medium', 'high'], default='medium')
    ap.add_argument('--dense', choices=['auto', 'yes', 'no'], default='auto', help='dense step needs an NVIDIA GPU')
    ap.add_argument('--no-trim', action='store_true', help='keep stray far-away points')
    a = ap.parse_args()

    if not os.path.isfile(a.video): sys.exit(f'No such file: {a.video}')
    need('ffmpeg', 'Install it with `sudo apt install ffmpeg` or `brew install ffmpeg`.')
    need('colmap', 'Install it with `sudo apt install colmap` or `brew install colmap` (https://colmap.github.io).')
    os.makedirs(a.out, exist_ok=True)
    frames, ws = os.path.join(a.out, 'frames'), os.path.join(a.out, 'colmap')
    os.makedirs(ws, exist_ok=True)

    print('Step 1/3: taking frames from the video')
    n = extract_frames(a.video, frames, a.fps, a.max_frames, a.width)
    print(f'  {n} frames')

    dense = a.dense == 'yes' or (a.dense == 'auto' and has_nvidia())
    print(f'Step 2/3: COLMAP reconstruction ({"dense" if dense else "sparse only, no NVIDIA GPU found"}). This can take a long time.')
    run(['colmap', 'automatic_reconstructor', '--workspace_path', ws, '--image_path', frames,
         '--data_type', 'video', '--quality', a.quality, '--single_camera', '1',
         '--dense', '1' if dense else '0', '--use_gpu', '1' if has_nvidia() else '0'])

    print('Step 3/3: writing room.ply')
    out_ply = os.path.join(a.out, 'room.ply')
    fused = os.path.join(ws, 'dense', '0', 'fused.ply')
    if dense and os.path.isfile(fused):
        shutil.copyfile(fused, out_ply); print('  dense cloud copied')
    else:
        sparse = os.path.join(ws, 'sparse')
        model = largest_sparse_model(sparse) if os.path.isdir(sparse) else None
        if not model:
            sys.exit('COLMAP could not build a model. Common causes: moving too fast, motion blur, too little overlap, '
                     'blank walls. Film again, slowly, with lots of overlap.')
        pts = read_points3d_bin(model)
        if not a.no_trim: pts = trim_outliers(pts)
        if len(pts) < 500: print(f'  Warning: only {len(pts)} points. The result will be thin; try filming again, slower.')
        write_ply(out_ply, pts); print(f'  {len(pts)} points')
    print(f'\nDone: {out_ply}\nOpen web/index.html, go to the Room tab, and press "Open model".')

if __name__ == '__main__':
    main()
