"""Background engine for the Capt Captions Resolve FX plugin.

The plugin cannot hear a clip, so it sends the path of a video or sound file here; this listens
to it and returns every word with its start and end time. Listens on this computer only.
"""
import os, sys, json, time, threading, traceback
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import appkit as K
import engine

PORT = 47632
IDLE_EXIT = 30 * 60
STORE = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~/.cache'), 'MagicFace', 'fx')
LAST = os.path.join(STORE, 'last_captions.json')
LOCK = threading.Lock()
last_use = time.time()
JOB = dict(state='idle', pct=0.0, words='', error='')


def pack(words):
    """Words as plain text the plugin can keep inside the project: 'start_ms end_ms word|...'."""
    return '|'.join('%d %d %s' % (round(w['s'] * 1000), round(w['e'] * 1000), w['w'].replace('|', '').replace(' ', '')) for w in words if w['w'])


def listen(path, track):
    try:
        info = K.probe(path)
        if not info['audio']:
            raise RuntimeError('That file has no sound in it.')
        audio = K.read_audio(path, 16000, 1, track)[0]
        words = engine.SPEECH.words(audio, 16000, lambda f: JOB.update(pct=5 + 94 * f))
        JOB.update(state='done', pct=100.0, words=pack(words))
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
                if JOB['state'] == 'error':
                    return self.reply(200, JOB['error'], 'error')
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
