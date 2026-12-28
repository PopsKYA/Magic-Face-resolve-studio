"""Background engine for the Voice Isolator Resolve audio effect.

The effect sends the path of a video or sound file here. This cleans the whole file once (the same
way the Voice Isolator app does) and saves the cleaned sound where the effect can read it. The effect
then plays that cleaned sound in step with the clip. Listens on this computer only.
"""
import os, sys, time, shutil, hashlib, threading, traceback
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import appkit as K
import engine

PORT = 47633
IDLE_EXIT = 30 * 60
STORE = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~/.cache'), 'MagicFace', 'fx')
VOICE = os.path.join(STORE, 'voice')
MODES = ('both', 'music', 'noise')
LOCK = threading.Lock()
last_use = time.time()
JOB = dict(state='idle', key='', pct=0.0, error='', dir='')


def key_for(path, mode, sr, track):
    st = os.stat(path)
    text = '|'.join([os.path.normcase(os.path.abspath(path)), str(st.st_size), str(int(st.st_mtime)), mode, str(sr), str(track), 'v1'])
    return hashlib.sha1(text.encode('utf8')).hexdigest()[:20]


def s16(y):
    return np.ascontiguousarray(np.clip(np.round(y * 32767.0), -32768, 32767).astype('<i2'))


def clean(path, mode, sr, track, key):
    """Cleans one file and leaves clean.s16 (stereo), orig.s16 (mono) and meta.txt in VOICE/<key>."""
    work = os.path.join(K.TMP, 'fxjob')
    part = os.path.join(VOICE, key + '.part')
    try:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(part, ignore_errors=True)
        os.makedirs(work)
        info = K.probe(path)
        if not info['audio']:
            raise RuntimeError('That file has no sound in it.')
        JOB.update(pct=1.0)
        orig = K.read_audio(path, sr, 2, track)
        if orig.shape[1] < sr // 10:
            raise RuntimeError('The sound in that file is too short to work on.')
        v48 = os.path.join(work, 'voice.wav')
        if mode in ('music', 'both'):
            mix = K.read_audio(path, engine.SEP.SR, 2, track)
            JOB.update(pct=3.0)
            engine.SEP.load()
            span = 80 if mode == 'both' else 90
            voice44 = engine.SEP.separate(mix, lambda f: JOB.update(pct=5 + span * f))
            K.write_wav(v48, voice44, engine.SEP.SR, bits=16)
            del mix, voice44
        else:
            K.write_wav(v48, K.read_audio(path, 48000, 2, track), 48000, bits=16)
        if mode in ('noise', 'both'):
            JOB.update(pct=88.0 if mode == 'both' else 20.0)
            v48 = engine.denoise(v48, work)
        JOB.update(pct=95.0)
        voice = K.read_audio(v48, sr, 2)
        n = min(voice.shape[1], orig.shape[1])
        os.makedirs(part)
        s16(voice[:, :n].T).tofile(os.path.join(part, 'clean.s16'))
        s16(orig[:, :n].mean(axis=0)).tofile(os.path.join(part, 'orig.s16'))
        with open(os.path.join(part, 'meta.txt'), 'w', encoding='utf8') as f:
            f.write('sr=%d\nframes=%d\nmode=%s\nsource=%s\n' % (sr, n, mode, path))
        final = os.path.join(VOICE, key)
        if os.path.isdir(final):                  # another run finished first: keep it (the effect may have it open)
            shutil.rmtree(part, ignore_errors=True)
        else:
            os.replace(part, final)
        JOB.update(state='done', pct=100.0, dir=final)
    except Exception as e:
        traceback.print_exc()
        shutil.rmtree(part, ignore_errors=True)
        JOB.update(state='error', error=K.friendly(e).replace('\n', ' ')[:200])
    finally:
        shutil.rmtree(work, ignore_errors=True)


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
                return self.reply(200, 'voiceisolator', 'ok')
            if u.path == '/clean':           # start cleaning a file, or say where the cleaned sound already is
                path = (q.get('path') or '').strip().strip('"')
                if not os.path.isfile(path):
                    return self.reply(404, 'File not found', 'error')
                mode = q.get('mode') if q.get('mode') in MODES else 'both'
                sr = max(8000, min(192000, int(float(q.get('sr', 48000)))))
                track = int(q.get('track', 0))
                key = key_for(path, mode, sr, track)
                final = os.path.join(VOICE, key)
                if os.path.isfile(os.path.join(final, 'meta.txt')):
                    return self.reply(200, final, 'done')
                if q.get('only_if_ready'):
                    return self.reply(200, '', 'none')
                with LOCK:
                    if JOB['state'] == 'running':
                        return self.reply(200, key, 'running' if JOB['key'] == key else 'busy')
                    JOB.update(state='running', key=key, pct=0.0, error='', dir='')
                    threading.Thread(target=clean, args=(path, mode, sr, track, key), daemon=True).start()
                return self.reply(200, key, 'running')
            if u.path == '/job':             # progress of the file being cleaned
                key = q.get('key', '')
                if JOB['key'] != key:
                    return self.reply(200, '', 'none')
                if JOB['state'] == 'done':
                    return self.reply(200, JOB['dir'], 'done')
                if JOB['state'] == 'error':
                    return self.reply(200, JOB['error'], 'error')
                return self.reply(200, '%d' % JOB['pct'], JOB['state'])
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
    os.makedirs(VOICE, exist_ok=True)
    try:
        sys.stdout = sys.stderr = open(os.path.join(STORE, 'voice-engine.log'), 'a', buffering=1)
    except OSError:
        pass
    try:
        srv = ThreadingHTTPServer(('127.0.0.1', int(os.environ.get('VOICE_PORT') or PORT)), H)
    except OSError:
        sys.exit(0)
    srv.daemon_threads = True
    threading.Thread(target=watchdog, daemon=True).start()
    print(time.strftime('%Y-%m-%d %H:%M:%S'), 'Voice Isolator FX engine started', flush=True)
    srv.serve_forever()
