"""Voice Isolator engine.

Two cleaners, used alone or together:
  music  - a vocal-separation network (MDX-Net, Kim Vocal 2) pulls the voice
           out from under music and game sound
  noise  - DeepFilterNet removes steady background noise (fans, hiss, hum)
"""
import os, shutil, subprocess
import numpy as np
import appkit as K


class Separator:
    N_FFT, HOP, DIM_F, DIM_T, GAIN, SR = 7680, 1024, 3072, 256, 1.009, 44100

    def __init__(self):
        self.sess, self.device = None, ''
        self.win = np.hanning(self.N_FFT + 1)[:-1]

    def load(self):
        if self.sess is None:
            shape = (1, 4, self.DIM_F, self.DIM_T)
            self.sess, self.device = K.onnx_session(K.model('Kim_Vocal_2.onnx'), lambda s: s.run(None, {'input': np.zeros(shape, np.float32)}))

    def _stft(self, x):
        pad = self.N_FFT // 2
        xp = np.pad(x, ((0, 0), (pad, pad)), mode='reflect')
        fr = np.lib.stride_tricks.sliding_window_view(xp, self.N_FFT, axis=1)[:, ::self.HOP]
        sp = np.fft.rfft(fr * self.win, axis=-1)[:, :, :self.DIM_F].transpose(0, 2, 1)
        out = np.stack([sp.real, sp.imag], axis=1).reshape(4, self.DIM_F, -1).astype(np.float32)
        out[:, :3] = 0
        return out

    def _istft(self, X):
        X = X.reshape(2, 2, self.DIM_F, -1)
        t = X.shape[-1]
        full = np.zeros((2, self.N_FFT // 2 + 1, t), np.complex128)
        full[:, :self.DIM_F] = X[:, 0] + 1j * X[:, 1]
        fr = np.fft.irfft(full.transpose(0, 2, 1), n=self.N_FFT, axis=-1) * self.win
        n = self.N_FFT + self.HOP * (t - 1)
        y, ws = np.zeros((2, n)), np.zeros(n)
        w2 = self.win ** 2
        for i in range(t):
            y[:, i * self.HOP:i * self.HOP + self.N_FFT] += fr[:, i]
            ws[i * self.HOP:i * self.HOP + self.N_FFT] += w2
        pad = self.N_FFT // 2
        return y[:, pad:-pad] / np.maximum(ws[pad:-pad], 1e-8)

    def separate(self, mix, progress, best=False):
        """mix: [2, n] at 44.1 kHz. Returns the voice, same shape."""
        self.load()
        chunk, trim = self.HOP * (self.DIM_T - 1), self.N_FFT // 2
        gen, n = chunk - 2 * trim, mix.shape[1]
        pad = gen - n % gen
        mp = np.concatenate([np.zeros((2, trim)), mix, np.zeros((2, pad + trim))], axis=1)
        out, starts = [], range(0, n + pad, gen)
        for k, i in enumerate(starts):
            progress(k / len(starts))
            spec = self._stft(mp[:, i:i + chunk])[None]
            y = self.sess.run(None, {'input': spec})[0][0]
            if best:
                y = 0.5 * y - 0.5 * self.sess.run(None, {'input': -spec})[0][0]
            out.append(self._istft(y)[:, trim:-trim])
        return (np.concatenate(out, axis=1)[:, :n] * self.GAIN).astype(np.float32)


SEP = Separator()


def denoise(wav_in, workdir):
    out = os.path.join(workdir, 'df')
    p = subprocess.run([K.tool('deep-filter'), '-D', '-o', out, wav_in], stdout=K.PIPE, stderr=K.PIPE, **K.QUIET)
    res = os.path.join(out, os.path.basename(wav_in))
    if p.returncode or not os.path.isfile(res):
        raise RuntimeError('The noise remover could not finish: ' + p.stderr.decode('utf8', 'replace')[-300:])
    return res


def isolate(job, app, src, mode='both', strength=100, track=0, best=False, background=False, video=False, level=False):
    info = K.probe(src)
    if not info['audio']:
        raise RuntimeError('This file has no sound in it.')
    work = os.path.join(K.TMP, 'job')
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    v48 = os.path.join(work, 'voice.wav')
    job.step(1, 'Reading the sound')
    orig = K.read_audio(src, 48000, 2, track)
    if orig.shape[1] < 4800:
        raise RuntimeError('The sound in this file is too short to work on.')
    if mode in ('music', 'both'):
        mix = K.read_audio(src, SEP.SR, 2, track)
        job.step(3, 'Loading the voice model')
        SEP.load()
        span = 80 if mode == 'both' else 90
        voice44 = SEP.separate(mix, lambda f: job.step(5 + span * f, 'Pulling the voice out from music and game sound (%s)' % SEP.device), best)
        K.write_wav(v48, voice44, SEP.SR, bits=16)
        del mix, voice44
    else:
        K.write_wav(v48, orig, 48000, bits=16)
    if mode in ('noise', 'both'):
        job.step(88 if mode == 'both' else 20, 'Removing background noise')
        v48 = denoise(v48, work)
    job.step(94, 'Saving')
    voice = K.read_audio(v48, 48000, 2)
    n = min(voice.shape[1], orig.shape[1])
    voice, orig = voice[:, :n], orig[:, :n]
    s = max(0.0, min(1.0, strength / 100.0))
    rest = orig - voice
    final = voice + (1 - s) * rest
    peak = float(np.abs(final).max()) or 1.0
    if peak > 0.98:
        final *= 0.98 / peak
    outs = []
    p_voice = K.out_path(src, 'voice', '.wav')
    K.write_wav(p_voice, final, 48000, af='loudnorm=I=-16:TP=-1.5:LRA=11' if level else None)
    outs.append(dict(label='Clean voice', path=p_voice, url=app.allow(p_voice)))
    prev = os.path.join(K.TMP, 'original.wav')
    K.write_wav(prev, orig, 48000, bits=16)
    result = dict(outputs=outs, original=app.allow(prev), device=SEP.device if mode != 'noise' else 'processor')
    if background:
        p_bg = K.out_path(src, 'background', '.wav')
        K.write_wav(p_bg, rest, 48000)
        outs.append(dict(label='Everything else (music, game, noise)', path=p_bg, url=app.allow(p_bg)))
    if video and info['width']:
        ext = os.path.splitext(src)[1].lower()
        ext = ext if ext in ('.mp4', '.mov', '.mkv') else '.mkv'
        p_vid = K.out_path(src, 'clean voice', ext)
        job.step(97, 'Making the video copy')
        K.run([K.FFMPEG, '-v', 'error', '-y', '-i', src, '-i', p_voice, '-map', '0:v:0', '-map', '1:a:0', '-c:v', 'copy', '-c:a', 'aac', '-b:a', '256k', '-shortest', K.part(p_vid)])
        os.replace(K.part(p_vid), p_vid)
        app.allow(p_vid)
        outs.append(dict(label='Video with the clean voice', path=p_vid))
    shutil.rmtree(work, ignore_errors=True)
    return result
