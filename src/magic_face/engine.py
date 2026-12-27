"""Magic Face engine: click a face or any subject, follow it through the clip, save a cutout.

The picture model is Segment Anything 2.1 (tiny). It finds the subject on one
frame from clicks. To follow it, each new frame is prompted with the box, a
centre point and the soft mask from the frame before.
"""
import os, shutil, subprocess
import numpy as np
import cv2
import appkit as K

MEAN = np.array([0.485, 0.456, 0.406], np.float32) * 255
STD = np.array([0.229, 0.224, 0.225], np.float32) * 255
ZERO_MASK = np.zeros((1, 1, 256, 256), np.float32)


class Sam:
    def __init__(self):
        self.enc = self.dec = None
        self.device = ''

    def load(self):
        if self.enc is None:
            x = np.zeros((1, 3, 1024, 1024), np.float32)
            self.enc, self.device = K.onnx_session(K.model('sam2.1_hiera_tiny.encoder.onnx'), lambda s: s.run(None, {'image': x}))
            self.dec, _ = K.onnx_session(K.model('sam2.1_hiera_tiny.decoder.onnx'), gpu=False)

    def embed(self, bgr):
        x = cv2.resize(bgr, (1024, 1024), interpolation=cv2.INTER_LINEAR)[:, :, ::-1].astype(np.float32)
        x = ((x - MEAN) / STD).transpose(2, 0, 1)[None]
        return self.enc.run(None, {'image': np.ascontiguousarray(x)})

    def decode(self, feats, pts, labels, mask=None):
        """pts in 0..1 picture coordinates. Returns (3 candidate soft masks 256x256, 3 scores)."""
        f0, f1, emb = feats
        pc = (np.asarray(pts, np.float32) * 1024)[None]
        m, iou = self.dec.run(None, {
            'image_embed': emb, 'high_res_feats_0': f0, 'high_res_feats_1': f1, 'point_coords': pc,
            'point_labels': np.asarray(labels, np.float32)[None],
            'mask_input': ZERO_MASK if mask is None else mask[None, None].astype(np.float32),
            'has_mask_input': np.array([0 if mask is None else 1], np.float32)})
        return m[0], iou[0]


SAM = Sam()


def from_clicks(feats, clicks, size=None):
    """clicks: [(x, y, keep)], 0..1. The model offers three answers (a part, the thing, the thing plus
    its surroundings). size 0/1/2 asks for the smallest/middle/largest; None takes the most confident,
    leaning to the larger one when two are close. Returns (soft mask, size used)."""
    pts = [(c[0], c[1]) for c in clicks]
    lab = [1 if c[2] else 0 for c in clicks]
    m, iou = SAM.decode(feats, pts, lab)
    order = sorted(range(m.shape[0]), key=lambda k: (m[k] > 0).sum())
    if size is None:
        ok = [k for k in order if 20 <= (m[k] > 0).sum() <= 0.6 * 65536] or order
        top = max(iou[k] for k in ok)
        size = order.index([k for k in ok if iou[k] >= top - 0.06][-1])
    size = max(0, min(len(order) - 1, int(size)))
    return m[order[size]], size


def follow(feats, prev):
    """Find the subject again, given its soft mask on the frame before. Returns (mask, confidence)."""
    on = prev > 0
    if on.sum() < 6:
        return None, 0.0
    ys, xs = np.nonzero(on)
    x0, x1, y0, y1 = xs.min(), xs.max() + 1, ys.min(), ys.max() + 1
    gx, gy = max(3.0, (x1 - x0) * 0.10), max(3.0, (y1 - y0) * 0.10)
    box = [max(0, x0 - gx) / 256, max(0, y0 - gy) / 256, min(256, x1 + gx) / 256, min(256, y1 + gy) / 256]
    d = cv2.distanceTransform(on.astype(np.uint8), cv2.DIST_L2, 3)
    cy, cx = np.unravel_index(int(np.argmax(d)), d.shape)
    pts = [((cx + 0.5) / 256, (cy + 0.5) / 256), (box[0], box[1]), (box[2], box[3])]
    m, iou = SAM.decode(feats, pts, [1, 2, 3], np.clip(prev, -32, 32))
    best, score = None, -1.0
    for k in range(m.shape[0]):
        mk = m[k] > 0
        union = (mk | on).sum()
        s = 0.7 * ((mk & on).sum() / union if union else 0) + 0.3 * float(iou[k])
        if s > score:
            best, score = m[k], s
    area, was = (best > 0).sum(), on.sum()
    if area < 6 or area < was * 0.25 or area > was * 4:
        return None, 0.0
    return best, score


class Clip:
    """An opened video plus everything known about the subject in it."""

    def __init__(self, path):
        self.path = path
        self.info = K.probe(path)
        self.cap = cv2.VideoCapture(path)
        if not self.cap.isOpened():
            raise RuntimeError('This video could not be opened.')
        self.n = int(self.cap.get(cv2.CAP_PROP_FRAME_COUNT))
        self.fps = self.cap.get(cv2.CAP_PROP_FPS) or self.info['fps'] or 30.0
        self.w, self.h = int(self.cap.get(cv2.CAP_PROP_FRAME_WIDTH)), int(self.cap.get(cv2.CAP_PROP_FRAME_HEIGHT))
        if self.n < 1 or self.w < 16:
            raise RuntimeError('This file has no video picture the app can read.')
        self.pos = 0
        self.keys = {}          # frame -> [(x, y, keep)]
        self.sizes = {}         # frame -> which of the three answers was used
        self.store = None       # soft masks for every frame, kept on disk while the app runs
        self.have = np.zeros(self.n, bool)
        self.lost = []
        self.feat_cache = (None, None)
        self.live = {}          # frame -> soft mask from clicks, before tracking

    def read(self, i):
        i = max(0, min(self.n - 1, int(i)))
        if i != self.pos:
            self.cap.set(cv2.CAP_PROP_POS_FRAMES, i)
        ok, f = self.cap.read()
        self.pos = i + 1
        if not ok:
            raise RuntimeError('Frame %d could not be read.' % i)
        return f

    def feats(self, i):
        if self.feat_cache[0] != i:
            SAM.load()
            self.feat_cache = (i, SAM.embed(self.read(i)))
        return self.feat_cache[1]

    def click(self, i, clicks, size=None):
        """Set the clicks on one frame and return right away with the subject found there."""
        if clicks:
            self.keys[i] = [tuple(c) for c in clicks]
            self.live[i], self.sizes[i] = from_clicks(self.feats(i), self.keys[i], size)
        else:
            self.keys.pop(i, None)
            self.live.pop(i, None)
            self.sizes.pop(i, None)

    def mask(self, i):
        if i in self.live:
            return self.live[i]
        if self.store is not None and self.have[i]:
            return self.store[i].astype(np.float32) / 4.0
        return None

    def _put(self, i, m):
        self.store[i] = np.clip(np.round(m * 4.0), -127, 127).astype(np.int8)
        self.have[i] = True

    def track(self, job, start=0, end=None):
        """Follow the subject forward and backward from the clicked frames, between start and end."""
        if not self.keys:
            raise RuntimeError('Click the face or subject first, so the app knows what to follow.')
        SAM.load()
        end = self.n - 1 if end is None else min(self.n - 1, end)
        keys = sorted(k for k in self.keys if start <= k <= end)
        if not keys:
            raise RuntimeError('Your clicks are outside the part of the clip you chose to work on.')
        path = os.path.join(K.TMP, 'masks.dat')
        self.store = None
        self.store = np.lib.format.open_memmap(path, mode='w+', dtype=np.int8, shape=(self.n, 256, 256))
        self.have[:] = False
        self.lost = []
        first, total, done = keys[0], end - start + 1, 0
        back = os.path.join(K.TMP, 'back')
        shutil.rmtree(back, ignore_errors=True)
        cap = cv2.VideoCapture(self.path)
        try:
            # one pass in file order; frames before the first click are parked small on disk for the backward pass
            if first > start:
                os.makedirs(back)
            i, prev, miss = 0, None, 0
            while i <= end:
                ok, f = cap.read()
                if not ok:
                    break
                if i < start:
                    i += 1
                    continue
                if i < first:
                    cv2.imwrite(os.path.join(back, '%07d.jpg' % i), cv2.resize(f, (1024, 1024)), [cv2.IMWRITE_JPEG_QUALITY, 92])
                    job.step(100 * done / total * 0.15, 'Reading the clip')
                elif i in self.keys:
                    prev, miss = from_clicks(SAM.embed(f), self.keys[i], self.sizes.get(i))[0], 0
                    self._put(i, prev)
                elif prev is not None:
                    m, conf = follow(SAM.embed(f), prev)
                    if m is None:
                        miss += 1
                        if miss >= 3:
                            self.lost.append(i - 2)
                            prev = None
                    else:
                        prev, miss = m, 0
                        self._put(i, m)
                if i >= first:
                    done += 1
                    job.step(100 * done / total, 'Following the subject (%s), frame %d of %d' % (SAM.device, done, total))
                i += 1
            prev, miss = (self.store[first].astype(np.float32) / 4.0), 0
            for i in range(first - 1, start - 1, -1):
                f = cv2.imread(os.path.join(back, '%07d.jpg' % i))
                if f is None or prev is None:
                    break
                m, conf = follow(SAM.embed(f), prev)
                if m is None:
                    miss += 1
                    if miss >= 3:
                        self.lost.append(i + 2)
                        prev = None
                else:
                    prev, miss = m, 0
                    self._put(i, m)
                done += 1
                job.step(100 * done / total, 'Following the subject backward (%s), frame %d of %d' % (SAM.device, done, total))
        finally:
            cap.release()
            shutil.rmtree(back, ignore_errors=True)
        self.live = {}
        self.store.flush()
        return self.status()

    def status(self):
        runs, a = [], None
        for i in range(self.n):
            if self.have[i] and a is None:
                a = i
            if not self.have[i] and a is not None:
                runs.append([a, i - 1])
                a = None
        if a is not None:
            runs.append([a, self.n - 1])
        return dict(frames=self.n, fps=self.fps, width=self.w, height=self.h, tracked=runs, lost=sorted(self.lost),
                    keys={str(k): [list(c) for c in v] for k, v in self.keys.items()},
                    sizes={str(k): v for k, v in self.sizes.items()}, device=SAM.device)

    def alpha(self, i, feather=2.0, grow=0, small=None):
        """The subject's see-through map for one frame: 0 outside, 255 inside, soft at the edge."""
        w, h = small or (self.w, self.h)
        m = self.mask(i)
        if m is None:
            return np.zeros((h, w), np.uint8)
        big = cv2.resize(m, (w, h), interpolation=cv2.INTER_LINEAR)
        a = np.clip(big * 85.0 + 127.5, 0, 255).astype(np.uint8)
        s = max(w, h) / 1920.0
        c = max(1, int(round(3 * s)))      # drop specks and fill pinholes
        k = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * c + 1, 2 * c + 1))
        a = cv2.morphologyEx(cv2.morphologyEx(a, cv2.MORPH_OPEN, k), cv2.MORPH_CLOSE, k)
        g = int(round(abs(grow) * s))
        if g:
            k = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * g + 1, 2 * g + 1))
            a = cv2.dilate(a, k) if grow > 0 else cv2.erode(a, k)
        if feather > 0:
            a = cv2.GaussianBlur(a, (0, 0), max(0.3, feather * s))
        return a

    def preview(self, i, maxw=960):
        """JPEG of one frame with the found subject tinted and outlined."""
        f = self.read(i)
        s = min(1.0, maxw / self.w)
        w, h = int(self.w * s), int(self.h * s)
        f = cv2.resize(f, (w, h), interpolation=cv2.INTER_AREA) if s < 1 else f
        if self.mask(i) is not None:
            a = self.alpha(i, 0, 0, (w, h))
            on = a > 127
            tint = f.copy()
            tint[on] = (0.45 * tint[on] + 0.55 * np.array([255, 120, 190])).astype(np.uint8)
            f = tint
            cs, _ = cv2.findContours(on.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
            cv2.drawContours(f, cs, -1, (255, 255, 255), 2, cv2.LINE_AA)
        return cv2.imencode('.jpg', f, [cv2.IMWRITE_JPEG_QUALITY, 85])[1].tobytes()

    def export(self, job, app, kind='cutout', feather=2.0, grow=0, blur=40):
        if self.store is None or not self.have.any():
            raise RuntimeError('Press "Follow through the clip" first, so there is something to save.')
        fa = K.fps_arg(self.fps)
        raw = ['-f', 'rawvideo', '-s', '%dx%d' % (self.w, self.h), '-r', fa]
        if kind == 'cutout':
            out = K.out_path(self.path, 'cutout', '.mov')
            cmd = [K.FFMPEG, '-v', 'error', '-y'] + raw + ['-pix_fmt', 'bgra', '-i', '-', '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le',
                                                          '-q:v', '11', '-vendor', 'apl0', K.part(out)]
            label = 'Cutout with a see-through background'
        elif kind == 'matte':
            out = K.out_path(self.path, 'matte', '.mp4')
            cmd = [K.FFMPEG, '-v', 'error', '-y'] + raw + ['-pix_fmt', 'gray', '-i', '-', '-c:v', 'libx264', '-crf', '14', '-preset', 'fast', '-pix_fmt', 'yuv420p', K.part(out)]
            label = 'Black and white matte'
        else:
            out = K.out_path(self.path, 'blurred', '.mp4')
            cmd = [K.FFMPEG, '-v', 'error', '-y'] + raw + ['-pix_fmt', 'bgr24', '-i', '-', '-i', self.path, '-map', '0:v', '-map', '1:a?', '-c:v', 'libx264', '-crf', '17',
                                                          '-preset', 'fast', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '256k', '-movflags', '+faststart', K.part(out)]
            label = 'Video with the subject blurred'
        import tempfile
        err = tempfile.TemporaryFile()
        p = subprocess.Popen(cmd, stdin=K.PIPE, stderr=err, **K.QUIET)
        cap = cv2.VideoCapture(self.path)
        k3 = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5))
        sig = max(1.0, blur * max(self.w, self.h) / 1920.0 / 2.0)
        try:
            for i in range(self.n):
                ok, f = cap.read()
                if not ok:
                    break
                a = self.alpha(i, feather, grow)
                if kind == 'cutout':
                    f[cv2.dilate(a, k3) == 0] = 0
                    p.stdin.write(np.dstack([f, a]).tobytes())
                elif kind == 'matte':
                    p.stdin.write(a.tobytes())
                else:
                    ys, xs = np.nonzero(a.max(axis=1))[0], np.nonzero(a.max(axis=0))[0]
                    if len(ys):
                        # blur only the part of the picture around the subject; a small copy keeps it fast
                        pad = int(3 * sig) + 2
                        y0, y1, x0, x1 = max(0, ys[0] - pad), min(self.h, ys[-1] + pad + 1), max(0, xs[0] - pad), min(self.w, xs[-1] + pad + 1)
                        crop = f[y0:y1, x0:x1]
                        q = max(1, int(sig / 4))
                        small = cv2.resize(crop, (max(1, crop.shape[1] // q), max(1, crop.shape[0] // q)), interpolation=cv2.INTER_AREA)
                        soft = cv2.resize(cv2.GaussianBlur(small, (0, 0), sig / q), (crop.shape[1], crop.shape[0]), interpolation=cv2.INTER_LINEAR)
                        w = (a[y0:y1, x0:x1].astype(np.float32) / 255.0)[:, :, None]
                        f[y0:y1, x0:x1] = (crop * (1 - w) + soft * w).astype(np.uint8)
                    p.stdin.write(f.tobytes())
                job.step(100 * (i + 1) / self.n, 'Saving, frame %d of %d' % (i + 1, self.n))
            p.stdin.close()
            if p.wait():
                err.seek(0)
                raise RuntimeError('ffmpeg could not finish: ' + err.read().decode('utf8', 'replace').strip()[-400:])
        except BaseException:
            p.kill()
            p.wait()
            try:
                os.remove(K.part(out))
            except OSError:
                pass
            raise
        finally:
            cap.release()
        os.replace(K.part(out), out)
        app.allow(out)
        return dict(outputs=[dict(label=label, path=out)])

    def close(self):
        self.cap.release()
        self.store = None
