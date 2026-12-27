"""Capt Captions engine: speech to word-timed captions, drawn in a bold short-form style."""
import os, re, glob, shutil, subprocess
import numpy as np
import appkit as K

FONT_DIR = os.path.join(K.ROOT, 'fonts')
STYLES = {
    'pop':    dict(name='White with yellow pop', base='#FFFFFF', pop='#FFD92E', outline='#000000'),
    'orange': dict(name='White with orange pop', base='#FFFFFF', pop='#FF8A1F', outline='#000000'),
    'yellow': dict(name='All yellow', base='#FFD92E', pop='#FFD92E', outline='#000000'),
    'white':  dict(name='All white', base='#FFFFFF', pop='#FFFFFF', outline='#000000'),
}


def fonts():
    """Fonts shipped in the folder, then two bold fonts every Windows PC has."""
    found = {os.path.splitext(os.path.basename(p))[0].replace('-', ' '): p for p in sorted(glob.glob(os.path.join(FONT_DIR, '*.ttf')))}
    for name, f in (('Arial Black', 'ariblk.ttf'), ('Impact', 'impact.ttf')):
        p = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts', f)
        if os.path.isfile(p):
            found[name] = p
    return found


class Speech:
    def __init__(self):
        self.rec = None

    def load(self):
        if self.rec is None:
            import sherpa_onnx
            d = K.model('parakeet')
            for f in ('encoder.int8.onnx', 'decoder.int8.onnx', 'joiner.int8.onnx', 'tokens.txt'):
                if not os.path.isfile(os.path.join(d, f)):
                    raise FileNotFoundError('Missing speech model file: ' + os.path.join(d, f))
            self.rec = sherpa_onnx.OfflineRecognizer.from_transducer(
                encoder=os.path.join(d, 'encoder.int8.onnx'), decoder=os.path.join(d, 'decoder.int8.onnx'),
                joiner=os.path.join(d, 'joiner.int8.onnx'), tokens=os.path.join(d, 'tokens.txt'),
                model_type='nemo_transducer', num_threads=max(1, min(8, (os.cpu_count() or 4) - 1)))

    def words(self, audio, sr, progress):
        """audio: mono float32. Returns [{'w': text, 's': start, 'e': end}, ...]"""
        self.load()
        out, pieces = [], split_quiet(audio, sr)
        for k, (a, b) in enumerate(pieces):
            progress(k / len(pieces))
            st = self.rec.create_stream()
            st.accept_waveform(sr, audio[a:b])
            self.rec.decode_stream(st)
            r = st.result
            durs = list(getattr(r, 'durations', []) or [])
            cur = None
            for i, (tok, ts) in enumerate(zip(r.tokens, r.timestamps)):
                t0 = a / sr + ts
                t1 = t0 + (durs[i] if i < len(durs) and durs[i] > 0 else 0.08)
                if tok[:1] in (' ', '\u2581') or cur is None:
                    cur = dict(w=tok.strip(' \u2581'), s=t0, e=t1)
                    out.append(cur)
                else:
                    cur['w'] += tok
                    cur['e'] = max(cur['e'], t1)
        out = [w for w in out if w['w']]
        for i, w in enumerate(out):
            nxt = out[i + 1]['s'] if i + 1 < len(out) else w['e'] + 0.3
            w['e'] = round(max(w['s'] + 0.06, min(max(w['e'], w['s'] + 0.12), nxt)), 3)
            w['s'] = round(w['s'], 3)
        return out


def split_quiet(audio, sr, longest=24.0, shortest=14.0):
    """Cut long sound into pieces at its quietest moments so each piece is easy to recognise."""
    n, hop = len(audio), int(sr * 0.02)
    if n <= longest * sr:
        return [(0, n)]
    e = np.sqrt(np.convolve(audio.astype(np.float64) ** 2, np.ones(hop * 5) / (hop * 5), 'same')[::hop])
    cuts, a = [], 0
    while n - a > longest * sr:
        lo, hi = int((a + shortest * sr) / hop), int((a + longest * sr) / hop)
        b = (lo + int(np.argmin(e[lo:hi]))) * hop
        cuts.append((a, b))
        a = b
    cuts.append((a, n))
    return cuts


SPEECH = Speech()


def group(words, per=3, max_chars=20, gap=0.6):
    """Words to captions: short groups, broken at pauses and sentence ends."""
    caps, cur = [], []

    def flush():
        if cur:
            caps.append(dict(words=[dict(w) for w in cur]))
            cur.clear()
    for w in words:
        if cur:
            last = cur[-1]
            chars = sum(len(x['w']) for x in cur) + len(cur) + len(w['w'])
            if (len(cur) >= per or w['s'] - last['e'] > gap or re.search(r'[.!?]$', last['w'])
                    or (last['w'].endswith(',') and len(cur) >= 2) or (chars > max_chars and len(cur) >= 1)):
                flush()
        cur.append(w)
    flush()
    for i, c in enumerate(caps):
        c['s'] = c['words'][0]['s']
        nxt = caps[i + 1]['words'][0]['s'] if i + 1 < len(caps) else 1e9
        c['e'] = round(min(c['words'][-1]['e'] + 0.35, nxt), 3)
        c['text'] = ' '.join(w['w'] for w in c['words'])
    return caps


def retext(cap, text):
    """Apply a typed correction to one caption, keeping its timing."""
    new = text.split()
    old = cap['words']
    if not new:
        return []
    if len(new) == len(old):
        return [dict(w=t, s=o['s'], e=o['e']) for t, o in zip(new, old)]
    s, e = old[0]['s'], old[-1]['e']
    step = (e - s) / len(new)
    return [dict(w=t, s=round(s + i * step, 3), e=round(s + (i + 1) * step, 3)) for i, t in enumerate(new)]


def show(word, caps_on):
    w = re.sub(r'[.,;:]+$', '', word)
    return w.upper() if caps_on else w


def draw(cap, hi, W, H, st):
    """One full-frame transparent picture of a caption. hi = index of the word being spoken, or -1."""
    from PIL import Image, ImageDraw, ImageFont
    col = STYLES.get(st.get('style'), STYLES['pop'])
    fl = fonts()
    path = fl.get(st.get('font')) or (list(fl.values())[0] if fl else None)
    size = max(12, int(W * float(st.get('size', 8.5)) / 100))
    font = ImageFont.truetype(path, size) if path else ImageFont.load_default(size)
    words = [show(w['w'], st.get('caps', True)) for w in cap['words']]
    space, maxw = font.getlength(' '), W * 0.88
    lines, line, lw = [], [], 0.0
    for i, w in enumerate(words):
        ww = font.getlength(w)
        if line and lw + space + ww > maxw:
            lines.append((line, lw))
            line, lw = [], 0.0
        lw = lw + (space if line else 0) + ww
        line.append((i, w, ww))
    lines.append((line, lw))
    asc, desc = font.getmetrics()
    lh = int((asc + desc) * 0.98)
    sw = max(2, int(size * float(st.get('outline', 10)) / 100))
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    y0 = int(H * float(st.get('pos', 68)) / 100 - lh * len(lines) / 2)
    y0 = max(sw + 2, min(H - lh * len(lines) - sw - 2, y0))
    place = []
    for k, (ln, lw) in enumerate(lines):
        x = (W - lw) / 2
        for i, w, ww in ln:
            place.append((i, w, x, y0 + k * lh))
            x += ww + space
    for i, w, x, y in place:
        d.text((x, y), w, font=font, fill=col['outline'], stroke_width=sw, stroke_fill=col['outline'])
    for i, w, x, y in place:
        d.text((x, y), w, font=font, fill=col['pop'] if (i == hi and st.get('highlight', True)) else col['base'])
    return img


def frame_at(src, t, W, H, maxh=640):
    """A still from the video (or a plain dark frame for sound-only files), for the preview."""
    from PIL import Image
    import io
    s = maxh / H if H > maxh else 1.0
    w, h = int(W * s) // 2 * 2, int(H * s) // 2 * 2
    if src:
        p = subprocess.run([K.FFMPEG, '-v', 'error', '-ss', '%.3f' % max(0, t), '-i', src, '-frames:v', '1', '-vf', 'scale=%d:%d' % (w, h),
                            '-f', 'image2pipe', '-vcodec', 'mjpeg', '-q:v', '4', '-'], stdout=K.PIPE, stderr=K.PIPE, **K.QUIET)
        if p.returncode == 0 and p.stdout:
            return Image.open(io.BytesIO(p.stdout)).convert('RGB')
    return Image.new('RGB', (w, h), (24, 28, 40))


def srt_time(t):
    ms = int(round(t * 1000))
    return '%02d:%02d:%02d,%03d' % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)


def write_srt(path, caps, caps_on):
    with open(path, 'w', encoding='utf-8-sig', newline='\r\n') as f:
        for i, c in enumerate(caps):
            f.write('%d\n%s --> %s\n%s\n\n' % (i + 1, srt_time(c['s']), srt_time(c['e']), ' '.join(show(w['w'], caps_on) for w in c['words'])))


def export(job, app, src, info, caps, st, want_srt, want_overlay, want_burn):
    W, H, fps, dur = info['width'] or 1080, info['height'] or 1920, info['fps'] or 30.0, info['duration']
    outs = []
    if want_srt:
        p = K.out_path(src, 'captions', '.srt')
        write_srt(p, caps, st.get('caps', True))
        app.allow(p)
        outs.append(dict(label='Caption file (SRT)', path=p))
    if (want_overlay or want_burn) and caps:
        work = os.path.join(K.TMP, 'frames')
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        from PIL import Image
        blank = os.path.join(work, 'blank.png')
        Image.new('RGBA', (W, H), (0, 0, 0, 0)).save(blank, compress_level=1)
        seq, t, n = [], 0.0, 0
        steps = sum(len(c['words']) if st.get('highlight', True) else 1 for c in caps)
        for c in caps:
            parts = [(k, w['s'], (c['words'][k + 1]['s'] if k + 1 < len(c['words']) else c['e'])) for k, w in enumerate(c['words'])] \
                if st.get('highlight', True) else [(-1, c['s'], c['e'])]
            for k, a, b in parts:
                a, b = max(a, t), min(max(b, a), dur or 1e9)
                if b - a < 0.001:
                    continue
                if a - t > 0.001:
                    seq.append((blank, a - t))
                p = os.path.join(work, 'c%05d.png' % n)
                draw(c, k, W, H, st).save(p, compress_level=1)
                seq.append((p, b - a))
                t, n = b, n + 1
                job.step(40 * n / steps, 'Drawing the captions')
        if dur - t > 0.001:
            seq.append((blank, dur - t))
        lst = os.path.join(work, 'list.txt')
        with open(lst, 'w', encoding='utf8') as f:
            for p, d in seq:
                f.write("file '%s'\nduration %.4f\n" % (p.replace('\\', '/'), d))
            f.write("file '%s'\n" % seq[-1][0].replace('\\', '/'))
        fa = K.fps_arg(fps)
        if want_overlay:
            p = K.out_path(src, 'captions overlay', '.mov')
            job.step(45, 'Making the see-through caption layer')
            ffmpeg_progress(job, [K.FFMPEG, '-v', 'error', '-progress', 'pipe:1', '-y', '-f', 'concat', '-safe', '0', '-i', lst, '-vf', 'fps=%s,format=yuva444p10le' % fa,
                                  '-t', '%.3f' % dur, '-c:v', 'prores_ks', '-profile:v', '4444', '-q:v', '12', '-vendor', 'apl0', K.part(p)], dur, 45, 70 if want_burn else 99, 'Making the see-through caption layer')
            os.replace(K.part(p), p)
            app.allow(p)
            outs.append(dict(label='See-through caption layer for Resolve', path=p))
        if want_burn and info['width']:
            p = K.out_path(src, 'captioned', '.mp4')
            ffmpeg_progress(job, [K.FFMPEG, '-v', 'error', '-progress', 'pipe:1', '-y', '-i', src, '-f', 'concat', '-safe', '0', '-i', lst,
                                  '-filter_complex', '[1:v]fps=%s[c];[0:v][c]overlay=0:0:eof_action=pass,format=yuv420p[v]' % fa, '-map', '[v]', '-map', '0:a?',
                                  '-c:v', 'libx264', '-crf', '17', '-preset', 'fast', '-c:a', 'aac', '-b:a', '256k', '-movflags', '+faststart', K.part(p)],
                            dur, 70 if want_overlay else 45, 99, 'Putting the captions on the video')
            os.replace(K.part(p), p)
            app.allow(p)
            outs.append(dict(label='Video with captions burned in', path=p))
        shutil.rmtree(work, ignore_errors=True)
    return dict(outputs=outs)


def ffmpeg_progress(job, cmd, dur, p0, p1, msg):
    """Run ffmpeg, moving the progress bar and stopping it if the user cancels."""
    import tempfile
    err = tempfile.TemporaryFile()
    p = subprocess.Popen(cmd, stdout=K.PIPE, stderr=err, **K.QUIET)
    try:
        for line in p.stdout:
            m = re.match(rb'out_time_(?:us|ms)=(\d+)', line)
            if m and dur:
                job.step(p0 + (p1 - p0) * min(1.0, int(m.group(1)) / 1e6 / dur), msg)
    except K.Cancelled:
        p.kill()
        p.wait()
        raise
    if p.wait():
        err.seek(0)
        raise RuntimeError('ffmpeg could not finish: ' + err.read().decode('utf8', 'replace').strip()[-500:])
