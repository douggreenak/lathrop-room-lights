#!/usr/bin/env python3
"""Turn a video of a room into a colored 3D model (PLY) for the Room tab in web/index.html.

    python3 tools/scan_room.py my_room.mp4 -o scan_out

On a Mac this uses Apple's Object Capture (the same engine as Reality Composer / Object Capture apps):
it builds a dense, textured mesh from the video frames, then samples ~1.2 million colored points from it.
That is the high-quality path and needs no GPU setup.
  one-time setup:  xcode-select --install      (gives the Swift compiler)
                   brew install ffmpeg
  needs: macOS 12+, Apple Silicon (or an Intel Mac with a 4 GB+ GPU), 16 GB RAM is comfortable for 'full' detail.

Elsewhere (Linux/Windows) it falls back to COLMAP (`--engine colmap`), which gives a sparse cloud unless
you have an NVIDIA GPU for its dense step.

Output: <out>/room.ply (open it in the Room tab). On a Mac you also get <out>/model.usdz, the textured mesh.

Only the Python standard library is used.
"""
import argparse, os, platform, shutil, struct, subprocess, sys

def run(cmd):
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)

def need(tool, hint):
    if shutil.which(tool) is None:
        sys.exit(f"'{tool}' was not found. {hint}")

def extract_candidates(video, frames_dir, fps, max_candidates, width):
    """Mac engine: dump many evenly timed frames. roomscan's Vision pass (Neural Engine) then picks the final set."""
    os.makedirs(frames_dir, exist_ok=True)
    for f in os.listdir(frames_dir):
        if f.endswith('.jpg'): os.remove(os.path.join(frames_dir, f))
    run(['ffmpeg', '-v', 'error', '-y', '-i', video, '-vf', f'fps={fps},scale={width}:-2',
         '-qscale:v', '2', '-frames:v', str(max_candidates), os.path.join(frames_dir, 'cand_%05d.jpg')])
    n = len([f for f in os.listdir(frames_dir) if f.endswith('.jpg')])
    if n < 20:
        sys.exit(f'Only {n} frames came out of the video. Film a longer, slower walk-around (at least 30 seconds).')
    return n

def extract_frames(video, frames_dir, fps, max_frames, width, oversample=3):
    """Pull frames out of the video. Takes `oversample` times as many as needed, then keeps the sharpest
    of each group (a blurry frame makes a smaller JPEG), which matters for handheld video."""
    os.makedirs(frames_dir, exist_ok=True)
    for f in os.listdir(frames_dir):
        if f.endswith('.jpg'): os.remove(os.path.join(frames_dir, f))
    run(['ffmpeg', '-v', 'error', '-y', '-i', video, '-vf', f'fps={fps * oversample},scale={width}:-2',
         '-qscale:v', '2', '-frames:v', str(max_frames * oversample), os.path.join(frames_dir, 'raw_%05d.jpg')])
    n = pick_sharpest(frames_dir, oversample)
    if n < 20:
        sys.exit(f'Only {n} frames came out of the video. Film a longer, slower walk-around (at least 30 seconds) or raise --fps.')
    return n

def pick_sharpest(frames_dir, group):
    raw = sorted(f for f in os.listdir(frames_dir) if f.startswith('raw_') and f.endswith('.jpg'))
    keep = []
    for i in range(0, len(raw), group):
        grp = raw[i:i + group]
        keep.append(max(grp, key=lambda f: os.path.getsize(os.path.join(frames_dir, f))))
    for f in raw:
        if f not in keep: os.remove(os.path.join(frames_dir, f))
    for i, f in enumerate(keep):
        os.rename(os.path.join(frames_dir, f), os.path.join(frames_dir, f'{i + 1:05d}.jpg'))
    return len(keep)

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

def build_roomscan(out_dir):
    d = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mac', 'roomscan')
    srcs = sorted(os.path.join(d, f) for f in os.listdir(d) if f.endswith('.swift'))
    exe = os.path.join(out_dir, 'roomscan')
    if not os.path.isfile(exe) or os.path.getmtime(exe) < max(os.path.getmtime(f) for f in srcs):
        print('Building the Mac scanner (one time)...')
        run(['swiftc', '-O'] + srcs + ['-o', exe])
    return exe

def phone_capture(path, out_dir):
    """If `path` is a Room Capture folder or its .zip (from the iPhone app), return the folder; else None."""
    if os.path.isdir(path) and os.path.isfile(os.path.join(path, 'meta.json')): return path
    if path.lower().endswith('.zip') and os.path.isfile(path):
        import zipfile
        with zipfile.ZipFile(path) as z:
            if not any(n.endswith('meta.json') for n in z.namelist()): return None
            dest = os.path.join(out_dir, 'phone_capture')
            shutil.rmtree(dest, ignore_errors=True); z.extractall(dest)
        for root, _dirs, files in os.walk(dest):
            if 'meta.json' in files: return root
    return None

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('video'); ap.add_argument('-o', '--out', default='scan_out')
    ap.add_argument('--engine', choices=['auto', 'mac', 'colmap'], default='auto')
    ap.add_argument('--fps', type=float, default=2, help='COLMAP: frames per second to use from the video (default 2)')
    ap.add_argument('--max-frames', type=int, default=300, help='frames to give the 3D builder (default 300). On a Mac, Vision picks this many from a denser set')
    ap.add_argument('--candidates', type=int, default=1200, help='Mac only: how many evenly timed frames Vision chooses from (default 1200)')
    ap.add_argument('--candidate-fps', type=float, default=8, help='Mac only: candidate frames per second of video (default 8)')
    ap.add_argument('--width', type=int, default=0, help='frame width in pixels (default 2560 on Mac, 1600 for COLMAP)')
    ap.add_argument('--detail', choices=['medium', 'full', 'raw'], default='full', help='Mac only: model detail. Lower it if the Mac runs out of memory')
    ap.add_argument('--phone-frames', default='0', help='iPhone captures: keep this many of the best frames (0 = all). A comma list such as 1200,1000,850 tries each size until Object Capture survives')
    ap.add_argument('--points', type=int, default=1200000, help='Mac only: colored points to sample from the model')
    ap.add_argument('--quality', choices=['low', 'medium', 'high'], default='medium', help='COLMAP only')
    ap.add_argument('--dense', choices=['auto', 'yes', 'no'], default='auto', help='COLMAP only: dense step needs an NVIDIA GPU')
    ap.add_argument('--no-trim', action='store_true', help='COLMAP only: keep stray far-away points')
    a = ap.parse_args()

    cap = phone_capture(a.video, a.out)
    if cap:
        if platform.system() != 'Darwin': sys.exit('iPhone captures are processed on a Mac.')
        need('swiftc', 'Run `xcode-select --install` once to get the Swift compiler, then try again.')
        os.makedirs(a.out, exist_ok=True)
        print('iPhone capture found (from the Room Capture app): using its camera poses and depth.')
        print('Building the 3D model with Object Capture. This takes roughly 10-60 minutes.')
        exe = build_roomscan(a.out)
        # Very large captures can crash Apple's Object Capture at full detail (seen at ~1,500 frames). roomscan keeps the
        # best N frames (sharp, well exposed, even coverage). `--phone-frames 1200,1000,850` tries each size until one works.
        sizes = [int(x) for x in str(a.phone_frames).split(',') if x.strip() != ''] or [0]
        for k, n in enumerate(sizes):
            try:
                run([exe, cap, a.out, a.detail, str(a.points), str(n)]); break
            except subprocess.CalledProcessError as e:
                if e.returncode == -11 and k + 1 < len(sizes):
                    print(f'Object Capture crashed with {n or "all"} frames. Trying {sizes[k + 1]}.', flush=True); continue
                raise
        print(f'\nDone: {os.path.join(a.out, "room.ply")} (in meters, y up, floor at 0)\nOpen web/index.html, go to the Room tab, and press "Open model".')
        return
    if not os.path.isfile(a.video): sys.exit(f'No such file: {a.video}')
    need('ffmpeg', 'Install it with `brew install ffmpeg` (Mac) or `sudo apt install ffmpeg`.')
    engine = a.engine
    if engine == 'auto': engine = 'mac' if platform.system() == 'Darwin' and shutil.which('swiftc') else 'colmap'
    if engine == 'mac':
        if platform.system() != 'Darwin': sys.exit('The mac engine only runs on a Mac.')
        need('swiftc', 'Run `xcode-select --install` once to get the Swift compiler, then try again.')
    else:
        need('colmap', 'Install it with `brew install colmap` or `sudo apt install colmap` (https://colmap.github.io).')
    os.makedirs(a.out, exist_ok=True)
    frames = os.path.join(a.out, 'frames')
    width = a.width or (2560 if engine == 'mac' else 1600)

    print(f'Step 1/3: reading the video (engine: {engine})')
    if engine == 'mac':
        n = extract_candidates(a.video, frames, a.candidate_fps, a.candidates, width)
        print(f'  {n} candidate frames; the Neural Engine will pick the best {a.max_frames} next')
    else:
        n = extract_frames(a.video, frames, a.fps, a.max_frames, width)
        print(f'  {n} frames')
    out_ply = os.path.join(a.out, 'room.ply')

    if engine == 'mac':
        print('Step 2/3: building the 3D model with Object Capture. This takes roughly 10-60 minutes.')
        exe = build_roomscan(a.out)
        run([exe, frames, a.out, a.detail, str(a.points), str(a.max_frames)])
        print('Step 3/3: done')
    else:
        colmap_reconstruct(a, frames, out_ply)
    print(f'\nDone: {out_ply}\nOpen web/index.html, go to the Room tab, and press "Open model".')

def colmap_reconstruct(a, frames, out_ply):
    ws = os.path.join(a.out, 'colmap'); os.makedirs(ws, exist_ok=True)
    dense = a.dense == 'yes' or (a.dense == 'auto' and has_nvidia())
    print(f'Step 2/3: COLMAP reconstruction ({"dense" if dense else "sparse only, no NVIDIA GPU found"}). This can take a long time.')
    run(['colmap', 'automatic_reconstructor', '--workspace_path', ws, '--image_path', frames,
         '--data_type', 'video', '--quality', a.quality, '--single_camera', '1',
         '--dense', '1' if dense else '0', '--use_gpu', '1' if has_nvidia() else '0'])
    print('Step 3/3: writing room.ply')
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

if __name__ == '__main__':
    main()
