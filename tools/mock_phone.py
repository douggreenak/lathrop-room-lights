#!/usr/bin/env python3
"""Pretend to be the Room Capture phone app, for testing the Mac app (RoomLive) without a phone.

    python3 tools/mock_phone.py Scan-2026-11-28_125225.zip [--fps 6] [--max 150]
    open the Mac app with:  RoomLive -tcp 127.0.0.1:5760

Listens on port 5760 and streams the frames of a saved capture using the same wire format as the phone.
Feature points are made up (a few points in front of each camera), since saved captures do not have them.
"""
import argparse, json, random, socket, struct, sys, time, zipfile

def msg(t, payload): return struct.pack('>IB', len(payload) + 1, t) + payload

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('zip'); ap.add_argument('--fps', type=float, default=6)
    ap.add_argument('--max', type=int, default=150); ap.add_argument('--port', type=int, default=5760); ap.add_argument('--scan-name'); ap.add_argument('--skip', type=int, default=0); ap.add_argument('--no-size', action='store_true'); a = ap.parse_args()
    z = zipfile.ZipFile(a.zip); names = z.namelist()
    root = next(n for n in names if n.endswith('meta.json'))[:-len('meta.json')]
    meta = json.loads(z.read(root + 'meta.json'))
    srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); srv.bind(('127.0.0.1', a.port)); srv.listen(1)
    print('waiting for the Mac app on port', a.port, flush=True)
    c, _ = srv.accept(); print('Mac connected', flush=True)
    ps = [(f['transform'][12], f['transform'][13], f['transform'][14]) for f in meta['frames'][:a.max]]
    box = ([min(p[i] for p in ps) - 2.5 for i in range(3)], [max(p[i] for p in ps) + 2.5 for i in range(3)])
    box[0][1] -= 0.3; box[1][1] -= 0.3
    scan = a.scan_name or root.strip('/').split('/')[-1] or 'Scan-mock'
    c.sendall(msg(1, json.dumps(dict(scan=scan, device='iPhone', hasLiDAR=meta['hasLiDAR'],
                                     imageWidth=0 if a.no_size else meta['imageWidth'], imageHeight=0 if a.no_size else meta['imageHeight'])).encode()))
    # The Mac answers a hello with the ids it already holds completely.
    have = set(); c.settimeout(5)
    try:
        h = c.recv(5)
        if len(h) == 5:
            n = struct.unpack('>I', h[:4])[0] - 1; body = b''
            while len(body) < n: body += c.recv(n - len(body))
            have = set(json.loads(body).get('have', [])); print('Mac already has', len(have), 'frames', flush=True)
    except OSError: pass
    todo = [f for f in meta['frames'][a.skip:a.skip + a.max] if f['id'] not in have]
    for f in todo:
        jpeg = z.read(root + f['image'])
        t = f['transform']; pos = (t[12], t[13], t[14])
        pts = []
        for _ in range(250):                       # rays from the camera into an imaginary box room; hits become points
            r = [random.uniform(-.6, .6), random.uniform(-.45, .45), -1.0]
            d = [t[0]*r[0] + t[4]*r[1] + t[8]*r[2], t[1]*r[0] + t[5]*r[1] + t[9]*r[2], t[2]*r[0] + t[6]*r[1] + t[10]*r[2]]
            best = None
            for ax in range(3):
                if abs(d[ax]) < 1e-6: continue
                for lim in (box[0][ax], box[1][ax]):
                    k = (lim - pos[ax]) / d[ax]
                    if k > 0.3 and (best is None or k < best): best = k
            if best: pts += [pos[i] + d[i] * best + random.gauss(0, .004) for i in range(3)]
        pb = struct.pack('<%df' % len(pts), *pts)
        depth = z.read(root + f['depth']) if f.get('depth') else b''
        j = json.dumps(dict(frame=f, jpegBytes=len(jpeg), depthBytes=len(depth), pointBytes=len(pb))).encode()
        try: c.sendall(msg(2, struct.pack('>I', len(j)) + j + jpeg + depth + pb))
        except OSError: print('Mac disconnected'); return
        time.sleep(1 / a.fps)
    for f in todo:                                 # full-size photos follow once the live data is out
        try: c.sendall(msg(3, struct.pack('>I', f['id']) + z.read(root + f['image'])))
        except OSError: print('Mac disconnected'); return
    print('sent', len(todo), 'frames (live + full); keeping the connection open', flush=True)
    time.sleep(3600)

if __name__ == '__main__': main()
