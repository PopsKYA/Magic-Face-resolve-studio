"""appkit: the small shared base of the three companion apps.

Runs a private web page on this computer only (127.0.0.1), one background job
at a time, and a few ffmpeg helpers. Standard library only, so each app folder
stays self-contained.
"""
import json, os, re, sys, time, shutil, secrets, tempfile, threading, traceback, subprocess, mimetypes, webbrowser, atexit
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs, quote

APP_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(APP_DIR)
WIN = os.name == 'nt'
QUIET = dict(creationflags=0x08000000) if WIN else {}
PIPE = subprocess.PIPE
TMP = tempfile.mkdtemp(prefix='companion_app_')
atexit.register(lambda: shutil.rmtree(TMP, ignore_errors=True))


def tool(name):
    p = os.path.join(ROOT, 'tools', name + ('.exe' if WIN else ''))
    return p if os.path.exists(p) else (shutil.which(name) or p)


def model(*parts):
    return os.path.join(ROOT, 'models', *parts)


FFMPEG = tool('ffmpeg')


class Cancelled(Exception):
    pass


class Job:
    """One background task with progress the page can poll."""

    def __init__(self):
        self.state, self.pct, self.msg, self.result, self.error = 'idle', 0, '', None, None
        self._cancel = False

    def start(self, fn, *args):
        if self.state == 'running':
            raise RuntimeError('Still working on the last task. Wait for it to finish or press Cancel.')
        self.state, self.pct, self.msg, self.result, self.error, self._cancel = 'running', 0, 'Starting', None, None, False

        def run():
            try:
                self.result = fn(self, *args)
                self.state, self.pct = 'done', 100
            except Cancelled:
                self.state, self.msg = 'idle', 'Cancelled'
            except Exception as e:
                traceback.print_exc()
                self.error, self.state = friendly(e), 'error'
        threading.Thread(target=run, daemon=True).start()

    def step(self, pct, msg=None):
        if self._cancel:
            raise Cancelled()
        self.pct = max(0.0, min(99.0, float(pct)))
        if msg:
            self.msg = msg

    def info(self):
        return dict(state=self.state, pct=round(self.pct, 1), msg=self.msg, result=self.result, error=self.error)


def friendly(e):
    s = str(e) or e.__class__.__name__
    if isinstance(e, MemoryError) or 'bad allocation' in s:
        return 'This computer ran out of memory. Try a shorter clip.'
    if isinstance(e, FileNotFoundError):
        return 'File not found: ' + s
    if isinstance(e, PermissionError):
        return 'Windows would not let the app write there. Close the file if it is open in another program, then try again.'
    return s[-700:]


# ---------- ffmpeg helpers ----------

def run(cmd, **kw):
    p = subprocess.run(cmd, stdout=PIPE, stderr=PIPE, **QUIET, **kw)
    if p.returncode:
        raise RuntimeError('ffmpeg could not finish: ' + p.stderr.decode('utf8', 'replace').strip()[-500:])
    return p


def probe(path):
    """Duration, picture size, frame rate and audio tracks of a media file."""
    if not os.path.isfile(path):
        raise FileNotFoundError(path)
    t = subprocess.run([FFMPEG, '-hide_banner', '-i', path], stdout=PIPE, stderr=PIPE, **QUIET).stderr.decode('utf8', 'replace')
    d = re.search(r'Duration: (\d+):(\d+):([\d.]+)', t)
    v = re.search(r'Stream #.*Video:.*?[ ,](\d{2,5})x(\d{2,5})[ ,\[]', t)
    f = re.search(r'Stream #.*Video:.*?([\d.]+) fps', t)
    rot = re.search(r'rotation of (-?[\d.]+) degrees', t)
    audio = [re.sub(r'\s+', ' ', a).strip() for a in re.findall(r'Stream #\S+ Audio: ([^\n]*)', t)]
    w, h = (int(v.group(1)), int(v.group(2))) if v else (0, 0)
    if rot and abs(round(float(rot.group(1)))) % 180 == 90:
        w, h = h, w
    if not d and not v and not audio:
        raise RuntimeError('This file does not look like a video or audio file the app can read.')
    return dict(duration=(int(d.group(1)) * 3600 + int(d.group(2)) * 60 + float(d.group(3))) if d else 0.0,
                width=w, height=h, fps=float(f.group(1)) if f else 0.0,
                audio=[a.split(',')[0] + ',' + ','.join(a.split(',')[1:3]) for a in audio], name=os.path.basename(path))


def fps_arg(fps):
    for num, den in ((24000, 1001), (30000, 1001), (60000, 1001), (120000, 1001)):
        if abs(fps - num / den) < 0.01:
            return '%d/%d' % (num, den)
    return ('%.3f' % fps).rstrip('0').rstrip('.')


def read_audio(path, sr, channels, track=0):
    import numpy as np
    p = run([FFMPEG, '-v', 'error', '-i', path, '-map', '0:a:%d' % track, '-vn', '-ac', str(channels), '-ar', str(sr), '-f', 'f32le', '-'])
    return np.frombuffer(p.stdout, '<f4').reshape(-1, channels).T.copy()


def write_wav(path, y, sr, out_sr=48000, bits=24, af=None):
    """y is [channels, samples] float. Written through a temp name so a stopped run leaves no half file."""
    import numpy as np
    tmp = path + '.part.wav'
    cmd = [FFMPEG, '-v', 'error', '-y', '-f', 'f32le', '-ar', str(sr), '-ac', str(y.shape[0]), '-i', '-']
    cmd += (['-af', af] if af else []) + ['-ar', str(out_sr), '-c:a', 'pcm_s%dle' % bits, tmp]
    run(cmd, input=np.ascontiguousarray(y.T, '<f4').tobytes())
    os.replace(tmp, path)


def out_path(src, tag, ext):
    """A new file name next to the source: 'clip - tag.ext', never overwriting."""
    d, stem = os.path.dirname(os.path.abspath(src)), os.path.splitext(os.path.basename(src))[0]
    try:
        probe_file = os.path.join(d, '.write_test_%s' % secrets.token_hex(4))
        open(probe_file, 'w').close()
        os.remove(probe_file)
    except OSError:
        d = os.path.join(os.path.expanduser('~'), 'Videos')
        os.makedirs(d, exist_ok=True)
    p, n = os.path.join(d, '%s - %s%s' % (stem, tag, ext)), 2
    while os.path.exists(p):
        p, n = os.path.join(d, '%s - %s (%d)%s' % (stem, tag, n, ext)), n + 1
    return p


def part(path):
    """Temp name that keeps the extension, so ffmpeg still picks the right format."""
    b, e = os.path.splitext(path)
    return b + '.part' + e


def onnx_session(path, test=None, gpu=True):
    """Open a model on the graphics card when one works, otherwise on the processor."""
    import onnxruntime as ort
    if not os.path.isfile(path):
        raise FileNotFoundError('Missing model file: ' + path)
    so = ort.SessionOptions()
    so.log_severity_level = 3
    if gpu and 'DmlExecutionProvider' in ort.get_available_providers() and not os.environ.get('COMPANION_CPU'):
        try:
            g = ort.SessionOptions()
            g.log_severity_level, g.enable_mem_pattern, g.execution_mode = 3, False, ort.ExecutionMode.ORT_SEQUENTIAL
            s = ort.InferenceSession(path, g, providers=['DmlExecutionProvider', 'CPUExecutionProvider'])
            if test:
                test(s)
            return s, 'graphics card'
        except Exception:
            traceback.print_exc()
    return ort.InferenceSession(path, so, providers=['CPUExecutionProvider']), 'processor'


# ---------- file picker and Explorer ----------

_PICK = r'''
import sys, tkinter as tk
from tkinter import filedialog
r = tk.Tk(); r.withdraw(); r.attributes('-topmost', True)
p = filedialog.askopenfilename(title=sys.argv[1], filetypes=[(sys.argv[2], sys.argv[3]), ('All files', '*.*')])
sys.stdout.buffer.write(p.encode('utf8'))
'''
MEDIA = '*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.ts *.flv *.wav *.mp3 *.m4a *.aac *.flac *.ogg'
VIDEO = '*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.ts *.flv'


def pick_file(title, label, patterns):
    p = subprocess.run([sys.executable, '-I', '-B', '-c', _PICK, title, label, patterns], stdout=PIPE, stderr=PIPE, **QUIET)
    return p.stdout.decode('utf8', 'replace').strip()


def reveal(path):
    if WIN:
        subprocess.Popen(['explorer', '/select,', os.path.normpath(path)])


# ---------- the local page ----------

class App:
    def __init__(self, name):
        self.name, self.key, self.job = name, secrets.token_urlsafe(16), Job()
        self.routes, self.files = {}, set()
        self.last_ping, self.bye, self.started = time.time(), None, time.time()
        self.route('ping')(self._ping)
        self.route('bye')(self._bye)
        self.route('job')(lambda a: self.job.info())
        self.route('cancel')(self._cancel)
        self.route('reveal')(lambda a: reveal(self._allowed(a['path'])) or {})
        self.route('pick')(lambda a: dict(path=pick_file('Choose a file', 'Video and audio' if a.get('kind') != 'video' else 'Video',
                                                         VIDEO if a.get('kind') == 'video' else MEDIA)))

    def route(self, name):
        def deco(fn):
            self.routes[name] = fn
            return fn
        return deco

    def _ping(self, a):
        self.last_ping, self.bye = time.time(), None
        return {}

    def _bye(self, a):
        self.bye = time.time()
        return {}

    def _cancel(self, a):
        self.job._cancel = True
        return {}

    def allow(self, path):
        """Let the page load this one file (for previews). Returns its address."""
        path = os.path.abspath(path)
        self.files.add(path)
        return '/file?p=%s&k=%s&v=%d' % (quote(path, safe=''), self.key, int(os.path.getmtime(path) * 10) if os.path.exists(path) else 0)

    def _allowed(self, path):
        path = os.path.abspath(path)
        if path not in self.files:
            raise PermissionError(path)
        return path

    def _watch(self):
        while True:
            time.sleep(1)
            now = time.time()
            if self.job.state == 'running':
                continue
            if (self.bye and now - self.bye > 4) or now - self.last_ping > 150:
                shutil.rmtree(TMP, ignore_errors=True)
                os._exit(0)

    def serve(self):
        app = self

        class H(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def log_message(self, *a):
                pass

            def send(self, code, body, ctype='application/json', extra=None):
                if isinstance(body, (dict, list)):
                    body = json.dumps(body).encode('utf8')
                self.send_response(code)
                self.send_header('Content-Type', ctype)
                self.send_header('Content-Length', str(len(body)))
                self.send_header('Cache-Control', 'no-store')
                for k, v in (extra or {}).items():
                    self.send_header(k, v)
                self.end_headers()
                self.wfile.write(body)

            def handle_any(self, body):
                u = urlparse(self.path)
                q = {k: v[0] for k, v in parse_qs(u.query).items()}
                try:
                    if u.path in ('/', '/index.html'):
                        html = open(os.path.join(APP_DIR, 'index.html'), encoding='utf8').read().replace('__KEY__', app.key).replace('__APP__', app.name)
                        return self.send(200, html.encode('utf8'), 'text/html; charset=utf-8')
                    if u.path in ('/ui.css', '/ui.js'):
                        return self.send(200, open(os.path.join(APP_DIR, u.path[1:]), 'rb').read(),
                                         'text/css' if u.path.endswith('css') else 'text/javascript')
                    if u.path == '/favicon.ico':
                        return self.send(204, b'', 'image/x-icon')
                    if q.get('k') != app.key and self.headers.get('X-Key') != app.key:
                        return self.send(403, dict(error='Not allowed'))
                    if u.path == '/file':
                        return self.file(app._allowed(q['p']))
                    if u.path.startswith('/api/') and u.path[5:] in app.routes:
                        args = dict(q)
                        if body:
                            args.update(json.loads(body.decode('utf8')))
                        out = app.routes[u.path[5:]](args)
                        if isinstance(out, tuple):
                            return self.send(200, out[0], out[1])
                        return self.send(200, out if out is not None else {})
                    self.send(404, dict(error='Not found'))
                except (BrokenPipeError, ConnectionError):
                    pass
                except Exception as e:
                    traceback.print_exc()
                    try:
                        self.send(400, dict(error=friendly(e)))
                    except Exception:
                        pass

            def file(self, path):
                size = os.path.getsize(path)
                a, b = 0, size - 1
                m = re.match(r'bytes=(\d*)-(\d*)', self.headers.get('Range') or '')
                if m and (m.group(1) or m.group(2)):
                    if m.group(1):
                        a = int(m.group(1))
                        b = min(int(m.group(2)), size - 1) if m.group(2) else size - 1
                    else:
                        a = max(0, size - int(m.group(2)))
                self.send_response(206 if m else 200)
                self.send_header('Content-Type', mimetypes.guess_type(path)[0] or 'application/octet-stream')
                self.send_header('Accept-Ranges', 'bytes')
                self.send_header('Content-Length', str(b - a + 1))
                if m:
                    self.send_header('Content-Range', 'bytes %d-%d/%d' % (a, b, size))
                self.end_headers()
                with open(path, 'rb') as f:
                    f.seek(a)
                    left = b - a + 1
                    while left > 0:
                        chunk = f.read(min(1 << 20, left))
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        left -= len(chunk)

            def do_GET(self):
                self.handle_any(None)

            def do_POST(self):
                self.handle_any(self.rfile.read(int(self.headers.get('Content-Length') or 0)))

        srv = ThreadingHTTPServer(('127.0.0.1', int(os.environ.get('COMPANION_PORT') or 0)), H)
        srv.daemon_threads = True
        url = 'http://127.0.0.1:%d/' % srv.server_address[1]
        print('%s is running. Keep this window open while you use it.\nClose this window, or the app window, to quit.\n%s' % (self.name, url), flush=True)
        if not os.environ.get('COMPANION_NO_WINDOW'):
            open_window(url)
            threading.Thread(target=self._watch, daemon=True).start()
        srv.serve_forever()


def open_window(url):
    if WIN:
        for base in (os.environ.get('ProgramFiles(x86)'), os.environ.get('ProgramFiles'), os.environ.get('LocalAppData')):
            exe = os.path.join(base or '', 'Microsoft', 'Edge', 'Application', 'msedge.exe')
            if os.path.isfile(exe):
                subprocess.Popen([exe, '--app=' + url, '--window-size=1280,920'])
                return
    webbrowser.open(url)
