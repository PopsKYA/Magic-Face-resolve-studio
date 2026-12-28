/* Voice Isolator effect: the portable core.
 *
 * The cleaned voice is made once, for the whole file, by the Voice Isolator engine. This code
 * works out which part of that file is playing right now (by listening to the sound coming in
 * and matching it against the original) and plays the cleaned sound in step with it.
 * No operating-system calls in here, so it can be tested anywhere.
 */
#ifndef VI_CORE_H
#define VI_CORE_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VI_DEC 32                               /* the coarse match runs on sound slowed 32x */
#define VI_W 1024                               /* coarse samples in one match (about 0.7 s at 48 kHz) */
#define VI_NEED (VI_W * VI_DEC + 2 * VI_DEC)    /* full-rate samples a match needs */
#define VI_RING 65536                           /* recent input kept (must be a power of two, > VI_NEED) */
#define VI_FFT 65536
#define VI_FINE 4096                            /* full-rate samples used to pin the match to the exact sample */
#define VI_MAXOFF 16

typedef struct {
    const int16_t *clean;       /* cleaned sound, stereo, interleaved */
    const int16_t *orig;        /* original sound, mono */
    int64_t n;                  /* frames */
    float *dec; int64_t nd;     /* original, smoothed and slowed VI_DEC times */
} ViData;

/* ---- coarse copy: two running averages of VI_DEC samples, then every VI_DEC-th value */
static void vi_dec_f(const float *x, int64_t n, float *out, int64_t nout) {
    for (int64_t k = 0; k < nout; k++) {
        const float *p = x + k * VI_DEC; double acc = 0;
        for (int j = 0; j < 2 * VI_DEC - 1; j++) { int w = j < VI_DEC ? j + 1 : 2 * VI_DEC - 1 - j; acc += (double)w * p[j]; }
        out[k] = (float)(acc / (VI_DEC * VI_DEC));
    }
    (void)n;
}
static int vi_build_dec(ViData *d) {
    d->nd = (d->n - 2 * VI_DEC) / VI_DEC; if (d->nd < 0) d->nd = 0;
    d->dec = (float *)malloc(sizeof(float) * (size_t)(d->nd + 1));
    if (!d->dec) return 0;
    for (int64_t k = 0; k < d->nd; k++) {
        const int16_t *p = d->orig + k * VI_DEC; int64_t acc = 0;
        for (int j = 0; j < 2 * VI_DEC - 1; j++) { int w = j < VI_DEC ? j + 1 : 2 * VI_DEC - 1 - j; acc += (int64_t)w * p[j]; }
        d->dec[k] = (float)((double)acc / (VI_DEC * VI_DEC * 32768.0));
    }
    return 1;
}

/* ---- a plain radix-2 FFT, enough for matching */
typedef struct { float *re, *im, *qre, *qim, *cw, *sw; int *rev; } ViFft;
static int vi_fft_init(ViFft *f) {
    int n = VI_FFT, bits = 0; while ((1 << bits) < n) bits++;
    f->re = (float *)malloc(sizeof(float) * n); f->im = (float *)malloc(sizeof(float) * n);
    f->qre = (float *)malloc(sizeof(float) * n); f->qim = (float *)malloc(sizeof(float) * n);
    f->cw = (float *)malloc(sizeof(float) * n / 2); f->sw = (float *)malloc(sizeof(float) * n / 2);
    f->rev = (int *)malloc(sizeof(int) * n);
    if (!f->re || !f->im || !f->qre || !f->qim || !f->cw || !f->sw || !f->rev) return 0;
    for (int i = 0; i < n / 2; i++) { double a = -6.283185307179586 * i / n; f->cw[i] = (float)cos(a); f->sw[i] = (float)sin(a); }
    for (int i = 0; i < n; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b); f->rev[i] = r; }
    return 1;
}
static void vi_fft_free(ViFft *f) { free(f->re); free(f->im); free(f->qre); free(f->qim); free(f->cw); free(f->sw); free(f->rev); memset(f, 0, sizeof *f); }
static void vi_fft(const ViFft *f, float *re, float *im, int inverse) {
    int n = VI_FFT;
    for (int i = 0; i < n; i++) { int r = f->rev[i]; if (r > i) { float t = re[i]; re[i] = re[r]; re[r] = t; t = im[i]; im[i] = im[r]; im[r] = t; } }
    for (int len = 2; len <= n; len <<= 1) {
        int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len)
            for (int j = 0; j < half; j++) {
                float c = f->cw[j * step], s = inverse ? -f->sw[j * step] : f->sw[j * step];
                float xr = re[i + j + half] * c - im[i + j + half] * s, xi = re[i + j + half] * s + im[i + j + half] * c;
                re[i + j + half] = re[i + j] - xr; im[i + j + half] = im[i + j] - xi; re[i + j] += xr; im[i + j] += xi;
            }
    }
}

/* how alike q[0..n) and the original at ref are: 1 = the same sound (any loudness), 0 = unrelated */
static float vi_alike(const ViData *d, const float *q, int n, int64_t ref) {
    if (ref < 0 || ref + n > d->n) return -2;
    double dot = 0, a = 0, b = 0;
    for (int i = 0; i < n; i++) { double o = d->orig[ref + i] * (1.0 / 32768.0); dot += q[i] * o; a += (double)q[i] * q[i]; b += o * o; }
    if (a < 1e-9 || b < 1e-9) return -2;
    return (float)(dot / sqrt(a * b));
}

/* Find where q (VI_NEED samples of what is playing) sits in the original. Returns the frame of q[0],
   or -1 when it is not in there. */
static int64_t vi_search(const ViData *d, const ViFft *f, const float *q, float *score_out) {
    float qd[VI_W]; double mean = 0, eq = 0;
    if (score_out) *score_out = 0;
    if (!d || d->nd < VI_W + 2) return -1;
    vi_dec_f(q, VI_NEED, qd, VI_W);
    for (int i = 0; i < VI_W; i++) mean += qd[i];
    mean /= VI_W;
    for (int i = 0; i < VI_W; i++) { qd[i] -= (float)mean; eq += (double)qd[i] * qd[i]; }
    if (eq < 1e-9) return -1;
    memset(f->qre, 0, sizeof(float) * VI_FFT); memset(f->qim, 0, sizeof(float) * VI_FFT);
    memcpy(f->qre, qd, sizeof qd);
    vi_fft(f, f->qre, f->qim, 0);
    int64_t best[3] = {-1, -1, -1}; float bs[3] = {0, 0, 0};
    int span = VI_FFT - VI_W;                       /* offsets one block answers for */
    for (int64_t b0 = 0; b0 < d->nd - VI_W + 1; b0 += span) {
        int64_t have = d->nd - b0; if (have > VI_FFT) have = VI_FFT;
        memcpy(f->re, d->dec + b0, sizeof(float) * (size_t)have);
        if (have < VI_FFT) memset(f->re + have, 0, sizeof(float) * (size_t)(VI_FFT - have));
        memset(f->im, 0, sizeof(float) * VI_FFT);
        vi_fft(f, f->re, f->im, 0);
        for (int i = 0; i < VI_FFT; i++) {          /* times the conjugate of the query's spectrum */
            float r = f->re[i] * f->qre[i] + f->im[i] * f->qim[i], m = f->im[i] * f->qre[i] - f->re[i] * f->qim[i];
            f->re[i] = r; f->im[i] = m;
        }
        vi_fft(f, f->re, f->im, 1);
        int64_t kmax = have - VI_W; if (kmax > span - 1) kmax = span - 1;
        double e = 0; const float *x = d->dec + b0;
        for (int i = 0; i < VI_W; i++) e += (double)x[i] * x[i];
        for (int64_t k = 0; k <= kmax; k++) {
            if (e > 1e-9) {
                float s = (float)((f->re[k] / VI_FFT) / sqrt(eq * e));
                if (s > bs[2]) {                    /* keep the three best, well apart */
                    int64_t pos = b0 + k; int hit = -1;
                    for (int j = 0; j < 3; j++) if (best[j] >= 0 && llabs(best[j] - pos) < 8) hit = j;
                    if (hit >= 0) { if (s > bs[hit]) { bs[hit] = s; best[hit] = pos; } }
                    else { bs[2] = s; best[2] = pos; }
                    for (int j = 2; j > 0; j--) if (bs[j] > bs[j - 1]) { float t = bs[j]; bs[j] = bs[j - 1]; bs[j - 1] = t; int64_t p = best[j]; best[j] = best[j - 1]; best[j - 1] = p; }
                }
            }
            if (k < kmax) e += (double)x[k + VI_W] * x[k + VI_W] - (double)x[k] * x[k];
        }
    }
    /* pin each candidate to the exact sample with the full-rate sound */
    int64_t out = -1; float top = 0.5f;
    const float *qf = q + (VI_NEED - VI_FINE) / 2; int qoff = (VI_NEED - VI_FINE) / 2;
    for (int j = 0; j < 3; j++) {
        if (best[j] < 0 || bs[j] < 0.3f) continue;
        for (int o = -VI_DEC - 8; o <= VI_DEC + 8; o++) {
            int64_t ref = best[j] * VI_DEC + o;
            float s = vi_alike(d, qf, VI_FINE, ref + qoff);
            if (s > top) { top = s; out = ref; }
        }
    }
    if (score_out) *score_out = out >= 0 ? top : bs[0];
    return out;
}

/* ---- following along while the sound plays */
typedef struct {
    float ring[VI_RING]; uint64_t cnt, contig;      /* samples seen; where the unbroken run began */
    int locked, tentative, fails; int64_t delta;    /* original frame = stream sample + delta */
    double vdot, vin, vref; int vcount;             /* running check that we are still in step */
    float gain;                                     /* 0 = original sound, 1 = cleaned */
    int have_pts, pts_run, pts_stall, pts_bad; int64_t last_pts; int last_n;
    int64_t offs[VI_MAXOFF]; int noffs, offs_changed;   /* known (original frame - timeline sample) values */
    int epoch; uint64_t next_try;
    int first;
    /* a match asked of the helper thread: 0 idle, 1 asked, 2 working, 3 answered */
    volatile long sreq; float sbuf[VI_NEED]; uint64_t s_end; int s_epoch; int64_t s_ref; float s_score;
} ViTrack;

static void vi_track_reset(ViTrack *t) {
    int64_t offs[VI_MAXOFF]; int n = t->noffs, epoch = t->epoch + 1; long busy = t->sreq; memcpy(offs, t->offs, sizeof offs);
    memset(t, 0, offsetof(ViTrack, sreq));          /* a match still running on the helper thread is left to finish; its answer is then ignored */
    memcpy(t->offs, offs, sizeof offs); t->noffs = n; t->first = 1; t->epoch = epoch; t->s_epoch = epoch - 1;
    if (busy == 0) t->sreq = 0;
}
static void vi_remember(ViTrack *t, int64_t off) {
    int at = -1;
    for (int i = 0; i < t->noffs; i++) if (t->offs[i] == off) at = i;
    if (at == 0) return;
    if (at < 0) { if (t->noffs < VI_MAXOFF) t->noffs++; at = t->noffs - 1; }
    memmove(t->offs + 1, t->offs, sizeof(int64_t) * (size_t)at);
    t->offs[0] = off; t->offs_changed = 1;
}
static void vi_last(const ViTrack *t, float *out, int n) {       /* the newest n input samples, in order */
    uint64_t s = t->cnt - (uint64_t)n;
    for (int i = 0; i < n; i++) out[i] = t->ring[(s + (uint64_t)i) & (VI_RING - 1)];
}
static void vi_unlock(ViTrack *t) { t->locked = 0; t->tentative = 0; t->fails = 0; t->vcount = 0; t->vdot = t->vin = t->vref = 0; t->epoch++; }

/* One block. in/out: up to 2 channels (out may be the same buffers as in). pts: timeline position of the
   block's first sample, or have_pts 0. amount 0..1. offline: nonzero when the host is exporting.
   fft: only needed when offline (the match is then done right here instead of on the helper thread).
   Returns 1 when a match should be started on the helper thread (t->sreq was set to 1). */
static int vi_process(ViTrack *t, const ViData *d, const ViFft *fft, float **in, float **out, int nin, int nout, int n,
                      int have_pts, int64_t pts, float amount, int offline) {
    int ask = 0;
    if (!d || !d->n || nin < 1 || nout < 1) {
        for (int c = 0; c < nout; c++) { const float *s = nin ? in[c < nin ? c : nin - 1] : NULL; for (int i = 0; i < n; i++) out[c][i] = s ? s[i] : 0; }
        return 0;
    }
    /* --- the timeline: did it move the way playing normally moves it? */
    int usepts = 0;
    if (have_pts && !t->pts_bad) {
        if (t->have_pts) {
            int64_t a = pts - t->last_pts;
            if (a == t->last_n) { if (t->pts_run < 1000) t->pts_run++; t->pts_stall = 0; }
            else {
                if (a == 0) t->pts_stall++; else t->pts_stall = 0;
                t->epoch++; t->contig = t->cnt; t->vcount = 0; t->vdot = t->vin = t->vref = 0;
                if (t->locked) { if (t->pts_run >= 4 || t->first) { t->delta += a - t->last_n; t->tentative = 1; } else vi_unlock(t); }
            }
        }
        t->have_pts = 1; t->last_pts = pts; t->last_n = n;
        usepts = t->pts_run >= 4 || t->first;
    }
    /* --- an answer from the helper thread */
    if (t->sreq == 3) {
        if (!t->locked && t->s_epoch == t->epoch && t->s_ref >= 0) {
            t->delta = t->s_ref - (int64_t)(t->s_end - VI_NEED);
            t->locked = 1; t->tentative = 1; t->fails = 0; t->vcount = 0; t->vdot = t->vin = t->vref = 0;
        } else if (!t->locked) t->next_try = t->cnt + VI_NEED / 2;
        t->sreq = 0;
    }
    /* --- a project opened with a match already known: trust it until the check says otherwise */
    if (t->first && !t->locked && have_pts && t->noffs) {
        t->delta = t->offs[0] + pts - (int64_t)t->cnt; t->locked = 1; t->tentative = 1;
    }
    int64_t ref0 = (int64_t)t->cnt + t->delta;
    float step = 1.0f / 256.0f; double lin = 0;
    int live = 0;                                   /* a block of pure silence (the timeline is stopped) is passed through as it is */
    for (int i = 0; i < n && !live; i++) if (in[0][i] != 0.0f || (nin > 1 && in[1][i] != 0.0f)) live = 1;
    for (int i = 0; i < n; i++) {
        float l = in[0][i], r = nin > 1 ? in[1][i] : l, m = 0.5f * (l + r);
        t->ring[(t->cnt + (uint64_t)i) & (VI_RING - 1)] = m;
        int64_t ref = ref0 + i; int ok = t->locked && ref >= 0 && ref < d->n;
        float cl = 0, cr = 0;
        if (ok && live) {
            double o = d->orig[ref] * (1.0 / 32768.0);
            t->vdot += m * o; t->vin += (double)m * m; t->vref += o * o; t->vcount++;
        }
        float target = ok && live ? 1.0f : 0.0f;
        if (t->gain < target) { t->gain += step; if (t->gain > target) t->gain = target; }
        else if (t->gain > target) { t->gain -= step; if (t->gain < target) t->gain = target; }
        if (t->gain > 0 && ref >= 0 && ref < d->n) { cl = d->clean[2 * ref] * (1.0f / 32768.0f); cr = d->clean[2 * ref + 1] * (1.0f / 32768.0f); }
        float w = t->gain * amount;
        lin += (double)m * m;
        if (nout > 1) { out[0][i] = l * (1 - w) + cl * w; out[1][i] = r * (1 - w) + cr * w; }
        else out[0][i] = m * (1 - w) + 0.5f * (cl + cr) * w;
    }
    t->cnt += (uint64_t)n;
    for (int c = 2; c < nout; c++) memset(out[c], 0, sizeof(float) * (size_t)n);
    if (have_pts && !t->pts_bad && t->pts_stall > 8 && lin / n > 1e-6) { t->pts_bad = 1; usepts = 0; }   /* sound is flowing but the timeline never moves */
    /* --- still in step? */
    if (t->locked && t->vcount >= 1024) {
        double ei = t->vin / t->vcount, er = t->vref / t->vcount, fl = 2.5e-7;
        int verdict = 0;                            /* 1 in step, -1 not, 0 cannot tell (both quiet) */
        if (ei > fl && er > fl) verdict = t->vdot / sqrt(t->vin * t->vref) < 0.35 ? -1 : 1;
        else if ((ei > fl * 30 && er <= fl) || (er > fl * 30 && ei <= fl)) verdict = -1;      /* sound on one side, silence on the other */
        if (verdict < 0) {
            t->fails++;
            if (t->tentative || t->fails >= 2) {
                if (t->first && t->noffs) { memmove(t->offs, t->offs + 1, sizeof(int64_t) * (size_t)(t->noffs - 1)); t->noffs--; }
                vi_unlock(t);
                t->contig = t->cnt > 3072 ? t->cnt - 3072 : 0;     /* the sound changed about here: match only on what came after */
            }
        } else if (verdict > 0) {
            t->fails = 0;
            if (t->tentative) { t->tentative = 0; if (usepts) vi_remember(t, (int64_t)t->cnt + t->delta - (pts + n)); }
        }
        t->vcount = 0; t->vdot = t->vin = t->vref = 0;
    }
    if (t->locked && !t->tentative) t->first = 0;
    /* --- not in step: try the places we already know, then look everywhere */
    if (!t->locked && t->cnt - t->contig >= 2048 && usepts && t->noffs && t->sreq == 0) {
        float q[2048]; vi_last(t, q, 2048);
        double e = 0; for (int i = 0; i < 2048; i++) e += (double)q[i] * q[i];
        if (e / 2048 > 2.5e-7)
            for (int j = 0; j < t->noffs; j++) {
                int64_t ref_end = t->offs[j] + pts + n;
                if (vi_alike(d, q, 2048, ref_end - 2048) > 0.6f) { t->delta = ref_end - (int64_t)t->cnt; t->locked = 1; t->tentative = 1; t->fails = 0; t->vcount = 0; t->vdot = t->vin = t->vref = 0; break; }
            }
    }
    if (!t->locked && t->sreq == 0 && t->cnt - t->contig >= VI_NEED && t->cnt >= t->next_try) {
        vi_last(t, t->sbuf, VI_NEED);
        double e = 0; for (int i = 0; i < VI_NEED; i += 4) e += (double)t->sbuf[i] * t->sbuf[i];
        if (e / (VI_NEED / 4) > 2.5e-7) {
            t->s_end = t->cnt; t->s_epoch = t->epoch;
            if (offline && fft) {
                t->s_ref = vi_search(d, fft, t->sbuf, &t->s_score);
                if (t->s_ref >= 0) { t->delta = t->s_ref - (int64_t)(t->s_end - VI_NEED); t->locked = 1; t->tentative = 1; t->fails = 0; t->vcount = 0; t->vdot = t->vin = t->vref = 0; }
                else t->next_try = t->cnt + VI_NEED / 2;
            } else { t->sreq = 1; ask = 1; }
        } else t->next_try = t->cnt + 4096;
    }
    return ask;
}
#endif
