"""Voice Isolator: keep the voice, drop the noise, music and game sound."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import appkit as K
import engine

app = K.App('Voice Isolator')
START = sys.argv[1] if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]) else ''


@app.route('open')
def _open(a):
    path = (a.get('path') or START).strip().strip('"')
    if not path:
        return {}
    info = K.probe(path)
    if not info['audio']:
        raise RuntimeError('This file has no sound in it.')
    info['path'] = path
    return info


@app.route('start')
def _start(a):
    app.job.start(engine.isolate, app, a['path'], a.get('mode', 'both'), float(a.get('strength', 100)), int(a.get('track', 0)),
                  bool(a.get('best')), bool(a.get('background')), bool(a.get('video')), bool(a.get('level')))
    return {}


if __name__ == '__main__':
    app.serve()
