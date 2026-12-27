"""Capt Captions: turn speech into bold, word-timed captions."""
import io, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import appkit as K
import engine

app = K.App('Capt Captions')
START = sys.argv[1] if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]) else ''
S = dict(src='', info=None, words=[], caps=[], per=3, still={})


def regroup():
    S['caps'] = engine.group(S['words'], per=S['per'], max_chars=8 + 6 * S['per'])
    save_last()


def save_last():
    """Keep the latest words where the Capt Captions effect inside Resolve can pick them up."""
    import json
    d = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~/.cache'), 'MagicFace', 'fx')
    try:
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, 'last_captions.json'), 'w', encoding='utf8') as f:
            json.dump(S['words'], f)
    except OSError:
        pass


def view():
    return dict(caps=[dict(s=c['s'], e=c['e'], text=c['text']) for c in S['caps']], words=len(S['words']))


@app.route('setup')
def _setup(a):
    return dict(fonts=list(engine.fonts()), styles={k: v['name'] for k, v in engine.STYLES.items()}, start=START)


@app.route('open')
def _open(a):
    path = (a.get('path') or '').strip().strip('"')
    info = K.probe(path)
    if not info['audio']:
        raise RuntimeError('This file has no sound in it, so there is nothing to caption.')
    S.update(src=path, info=info, words=[], caps=[], still={})
    return dict(info, path=path)


def _listen(job, track):
    job.step(2, 'Reading the sound')
    audio = K.read_audio(S['src'], 16000, 1, track)[0]
    job.step(5, 'Loading the speech model (takes a moment the first time)')
    engine.SPEECH.load()
    S['words'] = engine.SPEECH.words(audio, 16000, lambda f: job.step(10 + 88 * f, 'Listening to the speech'))
    regroup()
    return view()


@app.route('listen')
def _go(a):
    app.job.start(_listen, int(a.get('track', 0)))
    return {}


@app.route('regroup')
def _regroup(a):
    S['per'] = max(1, min(6, int(a.get('per', 3))))
    regroup()
    return view()


@app.route('edit')
def _edit(a):
    i = int(a['i'])
    cap = S['caps'][i]
    a0 = next(k for k, w in enumerate(S['words']) if w['s'] == cap['words'][0]['s'] and w['w'] == cap['words'][0]['w'])
    S['words'][a0:a0 + len(cap['words'])] = engine.retext(cap, a.get('text', ''))
    regroup()
    return view()


@app.route('preview')
def _preview(a):
    i, info = int(a.get('i', 0)), S['info']
    if not S['caps'] or not info:
        return (b'', 'image/jpeg')
    i = max(0, min(len(S['caps']) - 1, i))
    cap = S['caps'][i]
    W, H = info['width'] or 1080, info['height'] or 1920
    if i not in S['still']:
        if len(S['still']) > 40:
            S['still'].clear()
        S['still'][i] = engine.frame_at(S['src'] if info['width'] else '', (cap['s'] + cap['e']) / 2, W, H)
    bg = S['still'][i].copy()
    st = dict(a.get('style') or {})
    hi = min(int(a.get('word', 0)), len(cap['words']) - 1)
    layer = engine.draw(cap, hi, bg.width, bg.height, st)
    bg.paste(layer, (0, 0), layer)
    buf = io.BytesIO()
    bg.save(buf, 'JPEG', quality=88)
    return (buf.getvalue(), 'image/jpeg')


@app.route('export')
def _export(a):
    if not S['caps']:
        raise RuntimeError('There are no captions yet. Press "Listen and write captions" first.')
    app.job.start(engine.export, app, S['src'], S['info'], [dict(c) for c in S['caps']], dict(a.get('style') or {}),
                  bool(a.get('srt')), bool(a.get('overlay')), bool(a.get('burn')))
    return {}


if __name__ == '__main__':
    app.serve()
