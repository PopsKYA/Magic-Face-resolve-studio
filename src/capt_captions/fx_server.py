"""Background engine for the Capt Captions Resolve FX plugin.

The plugin cannot hear a clip, so it sends the path of a video or sound file here; this listens
to it and returns every word with its start and end time. Listens on this computer only.
"""
import os, sys, json, time, hashlib, threading, traceback
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import appkit as K
import engine
import findclip

PORT = 47634          # 47632 was the first version of this engine; a new number lets both run during an update
IDLE_EXIT = 30 * 60
STORE = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~/.cache'), 'MagicFace', 'fx')
LAST = os.path.join(STORE, 'last_captions.json')
LOCK = threading.Lock()
last_use = time.time()
JOB = dict(state='idle', pct=0.0, words='', error='')
KEPT = os.path.join(STORE, 'captions')


def pack(words):
    """Words as plain text the plugin can keep inside the project: 'start_ms end_ms word|...'."""
    return '|'.join('%d %d %s' % (round(w['s'] * 1000), round(w['e'] * 1000), w['w'].replace('|', '').replace(' ', '')) for w in words if w['w'])


def transcript(path, track, lo=5.0, hi=99.0):
    """The packed words of a file. Kept on disk, so asking again for the same file is instant."""
    st = os.stat(path)
    key = hashlib.sha1(('%s|%d|%d|%d' % (os.path.normcase(os.path.abspath(path)), st.st_size, int(st.st_mtime), track)).encode('utf8')).hexdigest()[:20]
    kept = os.path.join(KEPT, key + '.txt')
    try:
        with open(kept, encoding='utf8') as f:
            return f.read()
    except OSError:
        pass
    info = K.probe(path)
    if not info['audio']:
        raise RuntimeError('That file has no sound in it.')
    audio = K.read_audio(path, 16000, 1, track)[0]
    text = pack(engine.SPEECH.words(audio, 16000, lambda f: JOB.update(pct=lo + (hi - lo) * f)))
    try:
        os.makedirs(KEPT, exist_ok=True)
        with open(kept, 'w', encoding='utf8') as f:
            f.write(text)
    except OSError:
        pass
    return text


def listen(path, track):
    try:
        JOB.update(state='done', words=transcript(path, track), pct=100.0)
    except Exception as e:
        traceback.print_exc()
        JOB.update(state='error', error=K.friendly(e).replace('\n', ' ')[:200])


def auto(q, body):
    """Work out which project file the clip is from (from small pictures of it), then listen to that file."""
    try:
        n = int(q.get('n', 0))
        probes = np.frombuffer(body[:n * 16384], np.uint8).reshape(n, 128, 128)
        fps = float(q.get('fps', 30)) or 30.0
        ptimes = [float(x) / fps for x in q.get('times', '').split(',') if x][:n]
        tw, th = int(q.get('w', 1920)), int(q.get('h', 1080))
        print(time.strftime('%H:%M:%S'), 'auto: title=%r size=%dx%d fps=%s now=%s range=%s..%s frames(%s)=%s' % (q.get('title'), tw, th, q.get('fps'), q.get('t'), q.get('r0'), q.get('r1'), q.get('how'), q.get('times')), flush=True)
        path, off, score = findclip.find(q.get('title', ''), probes[:len(ptimes)], ptimes, tw, th, log=lambda *a: print(*a, flush=True), progress=lambda f: JOB.update(pct=1 + 24 * f))
        print('  ->', path, 'offset %+.3f score %.3f' % (off, score), flush=True)
        if not path:
            JOB.update(state='nofile', error='Could not tell which file this clip is from.')
            return
        JOB.update(pct=25.0)
        words = transcript(path, 0, 25.0, 99.0)
        JOB.update(state='done', pct=100.0, words='#file=%s\n#shift=%.3f\n%s' % (path, off, words))
    except Exception as e:
        traceback.print_exc()
        JOB.update(state='error', error=K.friendly(e).replace('\n', ' ')[:200])


class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.0'

    def log_message(self, *a):
        pass

    def reply(self, code, body=b'', state=''):
        if isinstance(body, str):
            body = body.encode('utf8')
        self.send_response(code)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('X-State', state)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        global last_use
        last_use = time.time()
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        try:
            if u.path == '/ping':
                return self.reply(200, 'captcaptions', 'ok')
            if u.path == '/listen':          # start listening to a file
                path = (q.get('path') or '').strip().strip('"')
                if not os.path.isfile(path):
                    return self.reply(404, 'File not found', 'error')
                with LOCK:
                    if JOB['state'] == 'running':
                        return self.reply(200, '', 'running')
                    JOB.update(state='running', pct=0.0, words='', error='')
                    threading.Thread(target=listen, args=(path, int(q.get('track', 0))), daemon=True).start()
                return self.reply(200, '', 'running')
            if u.path == '/job':             # progress, then the words
                if JOB['state'] == 'done':
                    return self.reply(200, JOB['words'], 'done')
                if JOB['state'] in ('error', 'nofile'):
                    return self.reply(200, JOB['error'], JOB['state'])
                return self.reply(200, '%d' % JOB['pct'], JOB['state'])
            if u.path == '/last':            # the captions last made in the Capt Captions app
                try:
                    words = json.load(open(LAST, encoding='utf8'))
                    return self.reply(200, pack(words), 'done')
                except (OSError, ValueError):
                    return self.reply(204, '', 'none')
            self.reply(404)
        except Exception:
            traceback.print_exc()
            try:
                self.reply(500, '', 'error')
            except Exception:
                pass


    def do_POST(self):
        global last_use
        last_use = time.time()
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        try:
            body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
            if u.path == '/auto':            # small pictures of a clip: find its file, then listen to it
                with LOCK:
                    if JOB['state'] == 'running':
                        return self.reply(200, '', 'running')
                    JOB.update(state='running', pct=0.0, words='', error='')
                    threading.Thread(target=auto, args=(q, body), daemon=True).start()
                return self.reply(200, '', 'running')
            self.reply(404)
        except Exception:
            traceback.print_exc()
            try:
                self.reply(500, '', 'error')
            except Exception:
                pass


def watchdog():
    while True:
        time.sleep(30)
        if time.time() - last_use > IDLE_EXIT and JOB['state'] != 'running':
            os._exit(0)


if __name__ == '__main__':
    os.makedirs(STORE, exist_ok=True)
    try:
        sys.stdout = sys.stderr = open(os.path.join(STORE, 'captions-engine.log'), 'a', buffering=1)
    except OSError:
        pass
    try:
        srv = ThreadingHTTPServer(('127.0.0.1', int(os.environ.get('CAPT_PORT') or PORT)), H)
    except OSError:
        sys.exit(0)
    srv.daemon_threads = True
    threading.Thread(target=watchdog, daemon=True).start()
    print(time.strftime('%Y-%m-%d %H:%M:%S'), 'Capt Captions FX engine started', flush=True)
    srv.serve_forever()
