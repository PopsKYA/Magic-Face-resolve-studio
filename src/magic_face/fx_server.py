"""Background engine for the Magic Face Resolve FX plugin.

The plugin (a small C library inside Resolve) sends a frame here and gets back the subject's mask.
Every frame is derived from a clicked frame ("anchor") by following the subject one frame at a
time, and each result is remembered on disk, so a clip only has to be tracked once.
Listens on this computer only (127.0.0.1).
"""
import os, sys, time, zlib, struct, threading, traceback
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import engine

PORT = 47631
IDLE_EXIT = 30 * 60          # quit after this long with no requests (frees the graphics card)
MAX_GAP = 8                  # how many skipped frames the follower will bridge
STORE = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~/.cache'), 'MagicFace', 'fx')
LOCK = threading.Lock()
last_use = time.time()


class Track:
    """Masks for one effect instance: frame -> (signature, zlib mask or None when the subject is lost)."""

    def __init__(self, key):
        self.path = os.path.join(STORE, key + '.mfx')
        self.frames = {}
        try:
            with open(self.path, 'rb') as f:
                while True:
                    head = f.read(12)
                    if len(head) < 12:
                        break
                    t, ls, lm = struct.unpack('<iII', head)
                    sig, blob = f.read(ls).decode(), f.read(lm)
                    self.frames[t] = (sig, blob or None)
        except OSError:
            pass

    def put(self, t, sig, mask):
        blob = zlib.compress(np.clip(np.round(mask * 4.0), -32, 32).astype(np.int8).tobytes(), 1) if mask is not None else b''
        self.frames[t] = (sig, blob or None)
        os.makedirs(STORE, exist_ok=True)
        with open(self.path, 'ab') as f:
            s = sig.encode()
            f.write(struct.pack('<iII', t, len(s), len(blob)) + s + blob)

    def clear(self):
        self.frames = {}
        try:
            os.remove(self.path)
        except OSError:
            pass


TRACKS = {}


def track(key):
    if key not in TRACKS:
        TRACKS[key] = Track(''.join(c for c in key if c.isalnum())[:40] or 'x')
    return TRACKS[key]


def parse_anchors(s):
    """'t:x:y:size;...' -> sorted [(t, x, y, size)], x,y 0..1 from the top-left."""
    out = []
    for part in (s or '').split(';'):
        p = part.split(':')
        if len(p) == 4:
            try:
                out.append((int(p[0]), float(p[1]), float(p[2]), int(p[3])))
            except ValueError:
                pass
    return sorted(out)


def plan(tr, anchors, t):
    """What is needed for frame t: ('have', blob) | ('lost',) | ('anchor', a) | ('follow', sig, blob) | ('untracked',)."""
    if not anchors:
        return ('untracked',)
    before = [a for a in anchors if a[0] <= t]
    a = before[-1] if before else anchors[0]
    sig = '%d:%.4f:%.4f:%d' % a
    got = tr.frames.get(t)
    if got and got[0] == sig:
        return ('have', got[1]) if got[1] else ('lost',)
    if t == a[0]:
        return ('anchor', a, sig)
    step = 1 if t > a[0] else -1
    for k in range(1, MAX_GAP + 1):
        n = tr.frames.get(t - step * k)
        if n and n[0] == sig:
            return ('follow', sig, n[1]) if n[1] else ('lost',)
        if t - step * k == a[0]:
            break
    return ('untracked',)


def solve(tr, anchors, t, rgb):
    """Run the model for frame t. rgb is a 1024x1024x3 uint8 picture, top row first."""
    p = plan(tr, anchors, t)
    if p[0] in ('have', 'lost', 'untracked'):
        return p
    engine.SAM.load()
    x = ((rgb.astype(np.float32) - engine.MEAN) / engine.STD).transpose(2, 0, 1)[None]
    feats = engine.SAM.enc.run(None, {'image': np.ascontiguousarray(x)})
    if p[0] == 'anchor':
        a = p[1]
        mask, _ = engine.from_clicks(feats, [(a[1], a[2], True)], None if a[3] < 0 else a[3])
        sig = p[2]
    else:
        sig = p[1]
        prev = np.frombuffer(zlib.decompress(p[2]), np.int8).reshape(256, 256).astype(np.float32) / 4.0
        mask, _ = engine.follow(feats, prev)
    tr.put(t, sig, mask)
    return plan(tr, anchors, t)


class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.0'

    def log_message(self, *a):
        pass

    def reply(self, code, body=b'', state=''):
        self.send_response(code)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('X-State', state)
        self.end_headers()
        self.wfile.write(body)

    def handle_any(self, body):
        global last_use
        last_use = time.time()
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        try:
            if u.path == '/ping':
                return self.reply(200, b'magicface', 'ok')
            if u.path == '/clear':
                with LOCK:
                    track(q.get('id', '')).clear()
                return self.reply(200, b'', 'cleared')
            if u.path == '/seg':
                with LOCK:
                    tr, anchors, t = track(q.get('id', '')), parse_anchors(q.get('a')), int(q.get('t', 0))
                    if body and len(body) == 1024 * 1024 * 3:
                        p = solve(tr, anchors, t, np.frombuffer(body, np.uint8).reshape(1024, 1024, 3))
                    else:
                        p = plan(tr, anchors, t)
                if p[0] == 'have':
                    return self.reply(200, zlib.decompress(p[1]), 'have')
                if p[0] in ('anchor', 'follow'):
                    return self.reply(409, b'', 'need-image')
                return self.reply(204, b'', p[0])
            self.reply(404)
        except Exception:
            traceback.print_exc()
            try:
                self.reply(500, b'', 'error')
            except Exception:
                pass

    def do_GET(self):
        self.handle_any(None)

    def do_POST(self):
        n = int(self.headers.get('Content-Length') or 0)
        self.handle_any(self.rfile.read(n) if n else None)


def watchdog():
    while True:
        time.sleep(30)
        if time.time() - last_use > IDLE_EXIT:
            os._exit(0)


if __name__ == '__main__':
    os.makedirs(STORE, exist_ok=True)
    try:
        sys.stdout = sys.stderr = open(os.path.join(STORE, 'engine.log'), 'a', buffering=1)
    except OSError:
        pass
    try:
        srv = ThreadingHTTPServer(('127.0.0.1', int(os.environ.get('MAGICFACE_PORT') or PORT)), H)
    except OSError:
        sys.exit(0)             # another copy is already running
    srv.daemon_threads = True
    threading.Thread(target=watchdog, daemon=True).start()
    threading.Thread(target=lambda: (LOCK.acquire(), engine.SAM.load(), LOCK.release()), daemon=True).start()
    print(time.strftime('%Y-%m-%d %H:%M:%S'), 'Magic Face FX engine started', flush=True)
    srv.serve_forever()
