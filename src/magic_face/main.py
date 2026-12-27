"""Magic Face: click a face or any subject, follow it, save a cutout, a matte or a blurred copy."""
import os, sys, threading
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import appkit as K
import engine

app = K.App('Magic Face')
START = sys.argv[1] if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]) else ''
S = dict(clip=None)
LOCK = threading.RLock()   # the video reader is used by one request at a time


def clip():
    if S['clip'] is None:
        raise RuntimeError('Pick a video first.')
    return S['clip']


@app.route('setup')
def _setup(a):
    return dict(start=START)


@app.route('open')
def _open(a):
    path = (a.get('path') or '').strip().strip('"')
    if app.job.state == 'running':
        raise RuntimeError('Wait for the current task to finish first.')
    with LOCK:
        new = engine.Clip(path)
        if S['clip'] is not None:
            S['clip'].close()
        S['clip'] = new
        return dict(new.status(), path=path, name=os.path.basename(path))


@app.route('frame')
def _frame(a):
    with LOCK:
        return (clip().preview(int(a.get('i', 0))), 'image/jpeg')


@app.route('click')
def _click(a):
    c = clip()
    if app.job.state == 'running':
        raise RuntimeError('Wait for the current task to finish first.')
    with LOCK:
        c.click(int(a['i']), a.get('clicks') or [], a.get('size'))
        return c.status()


@app.route('track')
def _track(a):
    c = clip()
    app.job.start(lambda job: c.track(job, int(a.get('start', 0)), int(a['end']) if a.get('end') is not None else None))
    return {}


@app.route('export')
def _export(a):
    c = clip()
    app.job.start(lambda job: c.export(job, app, a.get('kind', 'cutout'), float(a.get('feather', 2)), int(a.get('grow', 0)), float(a.get('blur', 40))))
    return {}


if __name__ == '__main__':
    app.serve()
