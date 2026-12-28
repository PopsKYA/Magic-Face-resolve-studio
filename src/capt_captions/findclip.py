"""Works out which media file a Resolve clip came from, and where in that file the clip is.

Resolve does not tell an effect which file a clip uses. The effect sends a few small pictures of
the clip instead (128x128, grey). This looks through the media files of the open project and finds
the file, and the moment in it, that those pictures came from.
"""
import os, re, glob, time, subprocess
import numpy as np
import appkit as K

C = 64         # size used to look through a whole file
R = 128        # size used to pin down the exact moment (what the effect sends)
VIDEO = ('.mp4', '.mov', '.mkv', '.avi', '.webm', '.m4v', '.mxf', '.ts', '.flv', '.mts', '.m2ts', '.wmv')
PATH_RX = re.compile(rb'[A-Za-z]:[\\/][^<>"|?*\x00-\x1f]{2,240}?\.(?:mp4|mov|mkv|avi|webm|m4v|mxf|ts|flv|mts|m2ts|wmv)', re.I)


def library_roots():
    base = os.path.join(os.environ.get('APPDATA') or '', 'Blackmagic Design', 'DaVinci Resolve', 'Support', 'Resolve Project Library', 'Resolve Projects', 'Users')
    return glob.glob(os.path.join(base, '*', 'Projects'))


def project_db(title, roots=None):
    """The database file of the project named in Resolve's window title, or the one saved most recently."""
    name = title.split(' - ', 1)[1].strip() if ' - ' in title else ''
    found = []
    for root in (roots if roots is not None else library_roots()):
        for dirpath, dirs, files in os.walk(root):
            if 'Project.db' in files:
                found.append(os.path.join(dirpath, 'Project.db'))
            if dirpath.count(os.sep) - root.count(os.sep) >= 4:
                dirs[:] = []
    named = [p for p in found if name and os.path.basename(os.path.dirname(p)).lower() == name.lower()]
    pool = named or found
    return max(pool, key=os.path.getmtime) if pool else None


def project_media(db):
    """Video files the project uses. The database stays untouched: it is only read."""
    try:
        with open(db, 'rb') as f:
            blob = f.read()
        wal = db + '-wal'
        if os.path.isfile(wal):
            with open(wal, 'rb') as f:
                blob += f.read()
    except OSError:
        return []
    seen, out = set(), []
    for m in PATH_RX.finditer(blob):
        p = m.group(0).decode('utf8', 'ignore').replace('/', '\\') if os.sep == '\\' else m.group(0).decode('utf8', 'ignore')
        k = p.lower()
        if k not in seen and os.path.isfile(p):
            seen.add(k)
            out.append(p)
    return out


def shape_filter(mw, mh, tw, th, how, S):
    """ffmpeg filter that lays a mw x mh picture into a tw x th timeline the way Resolve does, squeezed to S x S.
    Also returns the part of the S x S square the picture covers."""
    m, a = mw / max(1, mh), tw / max(1, th)
    if how == 'stretch' or abs(m - a) < 0.01:
        return 'format=gray,scale=%d:%d:flags=area' % (S, S), (0, 0, S, S)
    if how == 'fit':
        fx, fy = (m / a, 1.0) if m < a else (1.0, a / m)
        w, h = max(2, round(S * fx)), max(2, round(S * fy))
        x, y = (S - w) // 2, (S - h) // 2
        return 'format=gray,scale=%d:%d:flags=area,pad=%d:%d:%d:%d:black' % (w, h, S, S, x, y), (x, y, w, h)
    fx, fy = (1.0, a / m) if m < a else (m / a, 1.0)          # fill: crop what hangs over
    w, h = max(S, round(S * fx)), max(S, round(S * fy))
    return 'format=gray,scale=%d:%d:flags=area,crop=%d:%d' % (w, h, S, S), (0, 0, S, S)


def frames(path, vf, S, ss=None, keyonly=False, limit=None):
    """Small grey frames of a file and the time of each. Returns (times, array n x S x S)."""
    cmd = [K.FFMPEG, '-hide_banner', '-nostats', '-loglevel', 'info']
    if keyonly:
        cmd += ['-skip_frame', 'nokey']
    if ss is not None:
        cmd += ['-ss', '%.3f' % max(0.0, ss)]
    cmd += ['-copyts', '-i', path, '-map', '0:v:0', '-an', '-sn']
    if limit:
        cmd += ['-frames:v', str(limit)]
    cmd += ['-fps_mode', 'passthrough', '-vf', vf + ',showinfo', '-f', 'rawvideo', '-pix_fmt', 'gray', '-']
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **K.QUIET)
    times = [float(x) for x in re.findall(rb'pts_time:\s*(-?[\d.]+)', p.stderr)]
    n = min(len(times), len(p.stdout) // (S * S))
    arr = np.frombuffer(p.stdout[:n * S * S], np.uint8).reshape(n, S, S)
    start = re.search(rb'Duration: [^\n]*start: (-?[\d.]+)', p.stderr)
    t0 = float(start.group(1)) if start else 0.0
    return np.array(times[:n]) - t0, arr


def unit(a, box):
    """Rows of pixels inside the box, each with its average removed and length 1, ready to compare.
    Also returns how much each picture varies (0 = flat)."""
    x, y, w, h = box
    v = a[:, y:y + h, x:x + w].astype(np.float32).reshape(a.shape[0], -1)
    v = v - v.mean(axis=1, keepdims=True)
    n = np.linalg.norm(v, axis=1, keepdims=True)
    return v / np.maximum(n, 1e-6), n[:, 0] / np.sqrt(v.shape[1])


def settle(times, scores, ptime, fps):
    """The offset for the best-matching frame. Slow pictures match many neighbouring frames equally well,
    so take the middle of that run, and prefer no offset at all when that fits as well."""
    k = int(np.argmax(scores))
    top = float(scores[k])
    lo = hi = k
    while lo > 0 and scores[lo - 1] >= top - 0.004:
        lo -= 1
    while hi < len(scores) - 1 and scores[hi + 1] >= top - 0.004:
        hi += 1
    offs = times[lo:hi + 1] - ptime
    if float(np.abs(offs).min()) < 1.5 / fps:
        return 0.0
    return float(times[(lo + hi) // 2] - ptime)


def joint(times, f, q, pts, fps):
    """Best offset for several pictures at once. times/f: frames of the file; q/pts: the pictures and their
    clip times, the leading one first. Returns (offset, score)."""
    sc = f @ q.T                                            # frames x pictures
    n = len(times)
    tot = sc[:, 0].copy()
    cnt = np.ones(n)
    offs = times - pts[0]
    for j in range(1, len(pts)):
        want = pts[j] + offs
        i = np.clip(np.searchsorted(times, want), 1, n - 1)
        i = np.where(np.abs(times[i - 1] - want) < np.abs(times[i] - want), i - 1, i)
        ok = np.abs(times[i] - want) <= 0.75 / fps
        tot += np.where(ok, sc[i, j], 0.0)
        cnt += ok
    full = cnt == cnt.max()                                 # only offsets where every picture has a frame to compare with
    mean = np.where(full, tot / cnt, -1.0)
    return settle(times, mean, pts[0], fps), float(mean.max())


def match_file(path, probes, ptimes, tw, th, deep, memo):
    """How well a file matches the clip's pictures. Returns (score 0..1, seconds to add to the clip's time).
    deep 0: only try the simple case, where the clip's own time is the file's time.
    deep 1: look through the file's key frames. deep 2: for a short file, look at every frame instead."""
    if path not in memo:
        memo[path] = K.probe(path)
    info = memo[path]
    if not info['width'] or info['duration'] <= 0:
        return 0.0, 0.0
    dur, fps = info['duration'], info['fps'] or 30.0
    small = probes.reshape(len(probes), C, R // C, C, R // C).mean(axis=(2, 4))
    best = (0.0, 0.0)
    hows = ['fit'] if abs(info['width'] / info['height'] - tw / max(1, th)) < 0.01 else ['fit', 'fill', 'stretch']
    for how in hows:
        vfc, boxc = shape_filter(info['width'], info['height'], tw, th, how, C)
        vfr, boxr = shape_filter(info['width'], info['height'], tw, th, how, R)
        qc, spread = unit(small, boxc)
        qr, _ = unit(probes, boxr)
        use = [i for i in range(len(probes)) if spread[i] > 2.0]          # a flat or black picture says nothing
        if not use:
            continue
        if deep == 0:                       # the clip's own time is the file's time
            out = []
            for i in use[:2]:
                if -0.5 <= ptimes[i] <= dur + 0.5:
                    ts, fr = frames(path, vfr, R, ss=max(0.0, ptimes[i] - 0.5 / fps), limit=1)
                    out.append(float((unit(fr, boxr)[0] @ qr[i]).max()) if len(fr) else 0.0)
                else:
                    out.append(0.0)
            if out and min(out) > 0.93:
                return float(np.mean(out)), 0.0
            if out and float(np.mean(out)) > best[0]:
                best = (float(np.mean(out)), 0.0)
            continue
        if deep == 1:
            ts, fr = frames(path, vfc, C, keyonly=True)
            gap = min(max(float(np.median(np.diff(ts))) if len(ts) > 1 else 2.0, 0.5), 12.0)
        elif dur * fps <= 5000:
            ts, fr = frames(path, vfc, C)
            gap = 0.5
        else:
            continue
        if not len(fr):
            continue
        sc = unit(fr, boxc)[0] @ qc[use].T                  # frames x pictures
        if float(sc.max()) < 0.6:
            continue
        lead = use[int(np.argmax(sc.max(axis=0)))]
        col = sc[:, use.index(lead)]
        sel = [lead] + sorted((i for i in use if i != lead and abs(ptimes[i] - ptimes[lead]) <= 15.0), key=lambda i: abs(ptimes[i] - ptimes[lead]))[:2]
        pts = [ptimes[i] for i in sel]
        tried = []
        for k in np.argsort(col)[::-1]:                     # the most alike places, well apart
            approx = float(ts[k]) - ptimes[lead]
            if any(abs(approx - a) < gap + 1.0 for a in tried):
                continue
            tried.append(approx)
            lo = min(pts) + approx - gap - 0.5
            hi = max(pts) + approx + gap + 0.5
            t2, f2 = frames(path, vfr, R, ss=lo, limit=int((hi - max(0.0, lo)) * fps) + 2)
            if len(f2):
                off, score = joint(t2, unit(f2, boxr)[0], qr[sel], pts, fps)
                if score > best[0]:
                    best = (score, off)
            if best[0] > 0.93 or len(tried) >= 3:
                break
        if best[0] > 0.93:
            break
    return best


def find(title, probes, ptimes, tw, th, roots=None, log=print, progress=lambda f: None):
    """Returns (path, offset seconds, score) of the best matching project file, or (None, 0, best score)."""
    db = project_db(title, roots)
    if not db:
        log('no project database found for', repr(title))
        return None, 0.0, 0.0
    media = project_media(db)
    log('project', db, 'has', len(media), 'video files')
    best = (None, 0.0, 0.0)
    memo = {}
    t0 = time.time()
    for deep in (0, 1, 2):                  # the quick check on every file, then key frames, then every frame of short files
        for n, path in enumerate(media):
            progress((n + deep * len(media)) / max(1, 3 * len(media)))
            try:
                score, off = match_file(path, probes, ptimes, tw, th, deep, memo)
            except Exception as e:                          # one unreadable file must not stop the search
                log('  could not check', path, repr(e))
                continue
            log('  %5.1fs %s %.3f  offset %+.3f s  %s' % (time.time() - t0, ('quick ', 'keys  ', 'frames')[deep], score, off, path))
            if score > best[2]:
                best = (path, off, score)
            if score > 0.97:
                break
        if best[2] > 0.93:
            return best
    if best[2] < 0.80:
        return None, 0.0, best[2]
    return best
