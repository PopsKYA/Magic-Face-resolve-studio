/* Companion OpenFX effects for DaVinci Resolve: Magic Face and Capt Captions.
 *
 * One small library holding two effects. The heavy AI work is not in here: each effect talks to a
 * background engine from its app folder over a private connection on this computer (127.0.0.1).
 *   Magic Face    -> "<Magic Face>\app\fx_server.py"     finds and follows the subject
 *   Capt Captions -> "<Capt Captions>\app\fx_server.py"  listens to a file and returns timed words
 * Original code, MIT License. Uses the OpenFX headers (BSD-3) and stb_truetype (public domain).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include "ofxCore.h"
#include "ofxProperty.h"
#include "ofxImageEffect.h"
#include "ofxParam.h"
#include "ofxInteract.h"
#include "ofxMessage.h"
#include "ofxProgress.h"
#include "hintfont.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#define SLEEP_MS(ms) Sleep(ms)
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
#define CLOSESOCK close
#define SLEEP_MS(ms) usleep((ms) * 1000)
#endif

#ifdef _WIN32
static CRITICAL_SECTION gLock; static volatile LONG gLockInit;
static void lock(void) { if (InterlockedCompareExchange(&gLockInit, 1, 0) == 0) { InitializeCriticalSection(&gLock); InterlockedExchange(&gLockInit, 2); } while (gLockInit != 2) Sleep(0); EnterCriticalSection(&gLock); }
static void unlock(void) { LeaveCriticalSection(&gLock); }
#else
#include <pthread.h>
static pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;
static void lock(void) { pthread_mutex_lock(&gLock); }
static void unlock(void) { pthread_mutex_unlock(&gLock); }
#endif

#define PORT_FACE 47631
#define PORT_CAPT 47634
#define CLAMP01(v) ((v) < 0 ? 0 : (v) > 1 ? 1 : (v))

static time_t time_now(void) { return time(NULL); }
static OfxHost *gHost;
static const OfxPropertySuiteV1 *gProp;
static const OfxImageEffectSuiteV1 *gFx;
static const OfxParameterSuiteV1 *gParam;
static const OfxMessageSuiteV1 *gMsg;
static const OfxProgressSuiteV1 *gProg;

/* ------------------------------------------------------------------ engines */

static char gDirFace[600], gDirCapt[600];   /* app folders, read from engines.txt beside this library */

#ifdef _WIN32
/* file and folder names are kept as UTF-8 and handed to Windows as wide text, so any user name works */
static FILE *open_u8(const char *path) { wchar_t w[900]; if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 900)) return NULL; return _wfopen(w, L"rb"); }
#else
static FILE *open_u8(const char *path) { return fopen(path, "rb"); }
#endif

static void load_engine_dirs(void) {
    FILE *f = NULL;
    if (gDirFace[0] || gDirCapt[0]) return;
#ifdef _WIN32
    wchar_t path[700]; HMODULE m = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&load_engine_dirs, &m);
    DWORD n = GetModuleFileNameW(m, path, 600);
    if (!n || n >= 600) return;
    wchar_t *sl = wcsrchr(path, L'\\'); if (!sl) return;
    wcscpy(sl + 1, L"engines.txt");
    f = _wfopen(path, L"rb");
#else
    f = fopen(getenv("COMPANION_ENGINES") ? getenv("COMPANION_ENGINES") : "engines.txt", "rb");
#endif
    if (!f) return;
    char *dst[2] = {gDirFace, gDirCapt};
    for (int i = 0; i < 2; i++) {
        char line[600];
        if (!fgets(line, 590, f)) break;
        char *b = line; if ((unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) b += 3;
        size_t k = strlen(b);
        while (k && (b[k - 1] == '\n' || b[k - 1] == '\r' || b[k - 1] == ' ' || b[k - 1] == '\\' || b[k - 1] == '/')) b[--k] = 0;
        strcpy(dst[i], b);
    }
    fclose(f);
}

/* One blocking request. Returns 0 and fills status/state/body, or -1 when nothing answered. Caller frees *body. */
static int http(int port, const char *method, const char *path, const void *data, size_t dlen,
                int *status, char *state, unsigned char **body, size_t *blen, int timeout_s) {
#ifdef _WIN32
    static int started; if (!started) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); started = 1; }
#endif
    *status = 0; if (state) state[0] = 0; if (body) *body = NULL; if (blen) *blen = 0;
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return -1;
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port); a.sin_addr.s_addr = htonl(0x7f000001);
#ifdef _WIN32
    DWORD tv = (DWORD)timeout_s * 1000;
#else
    struct timeval tv = {timeout_s, 0};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { CLOSESOCK(s); return -1; }
    char head[4700];
    int hn = snprintf(head, sizeof head, "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Length: %lu\r\n\r\n", method, path, (unsigned long)dlen);
    if (hn <= 0 || hn >= (int)sizeof head || send(s, head, hn, 0) != hn) { CLOSESOCK(s); return -1; }
    const char *p = (const char *)data; size_t left = dlen;
    while (left) { int n = send(s, p, (int)(left > 262144 ? 262144 : left), 0); if (n <= 0) { CLOSESOCK(s); return -1; } p += n; left -= (size_t)n; }
    size_t cap = 70000, len = 0; unsigned char *buf = (unsigned char *)malloc(cap);
    for (;;) {
        if (len + 16384 > cap) { cap *= 2; buf = (unsigned char *)realloc(buf, cap); }
        int n = recv(s, (char *)buf + len, 16384, 0);
        if (n <= 0) break;
        len += (size_t)n;
    }
    CLOSESOCK(s);
    if (len < 12) { free(buf); return -1; }
    buf[len] = 0;
    *status = atoi((char *)buf + 9);
    char *end = strstr((char *)buf, "\r\n\r\n");
    if (!end) { free(buf); return -1; }
    if (state) { char *x = strstr((char *)buf, "X-State: "); if (x && x < end) { x += 9; int i = 0; while (i < 31 && x[i] && x[i] != '\r') { state[i] = x[i]; i++; } state[i] = 0; } }
    size_t off = (size_t)(end + 4 - (char *)buf);
    if (body) { memmove(buf, buf + off, len - off + 1); *body = buf; if (blen) *blen = len - off; } else free(buf);
    return 0;
}

static int ping(int port) { int st; return http(port, "GET", "/ping", NULL, 0, &st, NULL, NULL, NULL, 3) == 0 && st == 200; }

/* Make sure an engine is answering; start it if needed. Returns 1 when it is up. */
static int ensure_engine_locked(int port);
static int ensure_engine(int port) { lock(); int r = ensure_engine_locked(port); unlock(); return r; }
static int ensure_engine_locked(int port) {
    static time_t lastTry[2];
    if (ping(port)) return 1;
    int idx = port == PORT_FACE ? 0 : 1;
    time_t now = time(NULL);
    if (now - lastTry[idx] < 20) return 0;          /* do not hammer a broken install on every frame */
    lastTry[idx] = now;
    load_engine_dirs();
    const char *dir = idx == 0 ? gDirFace : gDirCapt;
    if (!dir[0]) return 0;
#ifdef _WIN32
    char cmd[1500]; wchar_t wcmd[1500], wcwd[620];
    snprintf(cmd, sizeof cmd, "\"%s\\runtime\\python.exe\" -I -B \"%s\\app\\fx_server.py\"", dir, dir);
    if (!MultiByteToWideChar(CP_UTF8, 0, cmd, -1, wcmd, 1500) || !MultiByteToWideChar(CP_UTF8, 0, dir, -1, wcwd, 620)) return 0;
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
    if (!CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi)) return 0;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
#else
    char cmd[1500];
    snprintf(cmd, sizeof cmd, "python3 '%s/app/fx_server.py' >/dev/null 2>&1 &", dir);
    if (system(cmd) != 0) return 0;
#endif
    for (int i = 0; i < 80; i++) { SLEEP_MS(250); if (ping(port)) return 1; }
    return 0;
}

static int request(int port, const char *method, const char *path, const void *data, size_t dlen,
                   int *status, char *state, unsigned char **body, size_t *blen, int timeout_s) {
    if (http(port, method, path, data, dlen, status, state, body, blen, timeout_s) == 0) return 0;
    if (!ensure_engine(port)) return -1;
    return http(port, method, path, data, dlen, status, state, body, blen, timeout_s);
}

typedef struct Img Img;
/* ------------------------------------------------------------------ small OFX helpers */

static void setS(OfxPropertySetHandle p, const char *k, int i, const char *v) { gProp->propSetString(p, k, i, v); }
static void setI(OfxPropertySetHandle p, const char *k, int i, int v) { gProp->propSetInt(p, k, i, v); }
static void setD(OfxPropertySetHandle p, const char *k, int i, double v) { gProp->propSetDouble(p, k, i, v); }

static OfxPropertySetHandle def(OfxParamSetHandle ps, const char *type, const char *name, const char *label, const char *hint) {
    OfxPropertySetHandle p = NULL;
    gParam->paramDefine(ps, type, name, &p);
    setS(p, kOfxPropLabel, 0, label);
    setS(p, kOfxParamPropScriptName, 0, name);
    if (hint) setS(p, kOfxParamPropHint, 0, hint);
    setI(p, kOfxParamPropAnimates, 0, 0);
    return p;
}
static void defDouble(OfxParamSetHandle ps, const char *name, const char *label, const char *hint, double d, double lo, double hi) {
    OfxPropertySetHandle p = def(ps, kOfxParamTypeDouble, name, label, hint);
    setS(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypePlain);
    setD(p, kOfxParamPropDefault, 0, d); setD(p, kOfxParamPropMin, 0, lo); setD(p, kOfxParamPropMax, 0, hi);
    setD(p, kOfxParamPropDisplayMin, 0, lo); setD(p, kOfxParamPropDisplayMax, 0, hi);
}
static void defChoice(OfxParamSetHandle ps, const char *name, const char *label, const char *hint, int d, int n, ...) {
    OfxPropertySetHandle p = def(ps, kOfxParamTypeChoice, name, label, hint);
    va_list ap; va_start(ap, n);
    for (int i = 0; i < n; i++) setS(p, kOfxParamPropChoiceOption, i, va_arg(ap, const char *));
    va_end(ap);
    setI(p, kOfxParamPropDefault, 0, d);
}
static void defRGB(OfxParamSetHandle ps, const char *name, const char *label, const char *hint, double r, double g, double b) {
    OfxPropertySetHandle p = def(ps, kOfxParamTypeRGB, name, label, hint);
    setD(p, kOfxParamPropDefault, 0, r); setD(p, kOfxParamPropDefault, 1, g); setD(p, kOfxParamPropDefault, 2, b);
}
static void defBool(OfxParamSetHandle ps, const char *name, const char *label, const char *hint, int d) {
    setI(def(ps, kOfxParamTypeBoolean, name, label, hint), kOfxParamPropDefault, 0, d);
}
static void defButton(OfxParamSetHandle ps, const char *name, const char *label, const char *hint) {
    def(ps, kOfxParamTypePushButton, name, label, hint);
}
static void defHidden(OfxParamSetHandle ps, const char *name) {
    OfxPropertySetHandle p = def(ps, kOfxParamTypeString, name, name, NULL);
    setS(p, kOfxParamPropDefault, 0, ""); setI(p, kOfxParamPropSecret, 0, 1); setI(p, kOfxParamPropEvaluateOnChange, 0, 1);
}

static OfxParamHandle par(OfxImageEffectHandle fx, const char *name) {
    OfxParamSetHandle ps = NULL; OfxParamHandle h = NULL;
    gFx->getParamSet(fx, &ps); gParam->paramGetHandle(ps, name, &h, NULL);
    return h;
}
static double getD(OfxImageEffectHandle fx, const char *n, double t) { double v = 0; OfxParamHandle h = par(fx, n); if (h) gParam->paramGetValueAtTime(h, t, &v); return v; }
static int getI(OfxImageEffectHandle fx, const char *n, double t) { int v = 0; OfxParamHandle h = par(fx, n); if (h) gParam->paramGetValueAtTime(h, t, &v); return v; }
static void getRGB(OfxImageEffectHandle fx, const char *n, double t, float *out, float r, float g, float b) {
    double v[3] = {r, g, b}; OfxParamHandle h = par(fx, n);
    if (h) gParam->paramGetValueAtTime(h, t, &v[0], &v[1], &v[2]);
    for (int i = 0; i < 3; i++) out[i] = (float)(v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i]);
}
static void getStr(OfxImageEffectHandle fx, const char *n, char *out, size_t cap) {
    char *v = NULL; OfxParamHandle h = par(fx, n); out[0] = 0;
    if (h && gParam->paramGetValue(h, &v) == kOfxStatOK && v) { strncpy(out, v, cap - 1); out[cap - 1] = 0; }
}
static char *getStrDup(OfxImageEffectHandle fx, const char *n) {
    char *v = NULL; OfxParamHandle h = par(fx, n);
    if (h && gParam->paramGetValue(h, &v) == kOfxStatOK && v) { size_t l = strlen(v); char *c = (char *)malloc(l + 1); memcpy(c, v, l + 1); return c; }
    char *c = (char *)malloc(1); c[0] = 0; return c;
}
static void setStr(OfxImageEffectHandle fx, const char *n, const char *v) { OfxParamHandle h = par(fx, n); if (h) gParam->paramSetValue(h, v); }
static void say(OfxImageEffectHandle fx, const char *text) { setStr(fx, "note", text); if (gMsg) gMsg->message(fx, kOfxMessageMessage, "companion", "%s", text); }

/* ------------------------------------------------------------------ pictures */

struct Img { void *data; OfxRectI b; int rowBytes; int depth; int W, H; OfxPropertySetHandle h; };   /* depth: 1 byte, 2 short, 4 float; always RGBA */

static int fetch(OfxImageClipHandle clip, double t, Img *im) {
    char *s = NULL; memset(im, 0, sizeof *im);
    if (!clip || gFx->clipGetImage(clip, t, NULL, &im->h) != kOfxStatOK || !im->h) return 0;
    gProp->propGetPointer(im->h, kOfxImagePropData, 0, &im->data);
    gProp->propGetIntN(im->h, kOfxImagePropBounds, 4, &im->b.x1);
    gProp->propGetInt(im->h, kOfxImagePropRowBytes, 0, &im->rowBytes);
    gProp->propGetString(im->h, kOfxImageEffectPropPixelDepth, 0, &s);
    im->depth = s && !strcmp(s, kOfxBitDepthFloat) ? 4 : s && !strcmp(s, kOfxBitDepthShort) ? 2 : s && !strcmp(s, kOfxBitDepthByte) ? 1 : 0;
    s = NULL; gProp->propGetString(im->h, kOfxImageEffectPropComponents, 0, &s);
    im->W = im->b.x2 - im->b.x1; im->H = im->b.y2 - im->b.y1;
    if (!im->data || !im->depth || !s || strcmp(s, kOfxImageComponentRGBA) || im->W <= 0 || im->H <= 0) { gFx->clipReleaseImage(im->h); im->h = NULL; return 0; }
    return 1;
}
static void release(Img *im) { if (im->h) gFx->clipReleaseImage(im->h); im->h = NULL; }
static inline void *pix(const Img *im, int x, int y) { return (char *)im->data + (ptrdiff_t)(y - im->b.y1) * im->rowBytes + (ptrdiff_t)(x - im->b.x1) * 4 * im->depth; }
static inline void rd(const Img *im, int x, int y, float *o) {
    if (x < im->b.x1 || x >= im->b.x2 || y < im->b.y1 || y >= im->b.y2) { o[0] = o[1] = o[2] = o[3] = 0; return; }
    void *p = pix(im, x, y);
    if (im->depth == 4) memcpy(o, p, 16);
    else if (im->depth == 2) { unsigned short *q = (unsigned short *)p; for (int i = 0; i < 4; i++) o[i] = q[i] / 65535.f; }
    else { unsigned char *q = (unsigned char *)p; for (int i = 0; i < 4; i++) o[i] = q[i] / 255.f; }
}
static inline void wr(const Img *im, int x, int y, const float *o) {
    void *p = pix(im, x, y);
    if (im->depth == 4) memcpy(p, o, 16);
    else if (im->depth == 2) { unsigned short *q = (unsigned short *)p; for (int i = 0; i < 4; i++) q[i] = (unsigned short)(CLAMP01(o[i]) * 65535.f + .5f); }
    else { unsigned char *q = (unsigned char *)p; for (int i = 0; i < 4; i++) q[i] = (unsigned char)(CLAMP01(o[i]) * 255.f + .5f); }
}

/* three box blurs ~ a Gaussian; buffer w*h*ch floats */
static void blur(float *a, int w, int h, int ch, int r) {
    if (r < 1) return;
    int n = (w > h ? w : h); float *tmp = (float *)malloc(sizeof(float) * (size_t)n);
    for (int pass = 0; pass < 3; pass++) {
        for (int c = 0; c < ch; c++) {
            for (int y = 0; y < h; y++) {
                float *row = a + ((size_t)y * w) * ch + c; double acc = 0;
                for (int x = -r; x <= r; x++) acc += row[(x < 0 ? 0 : x >= w ? w - 1 : x) * ch];
                for (int x = 0; x < w; x++) { tmp[x] = (float)(acc / (2 * r + 1)); int o = x - r, i = x + r + 1; acc += row[(i >= w ? w - 1 : i) * ch] - row[(o < 0 ? 0 : o) * ch]; }
                for (int x = 0; x < w; x++) row[x * ch] = tmp[x];
            }
            for (int x = 0; x < w; x++) {
                float *col = a + (size_t)x * ch + c; size_t st = (size_t)w * ch; double acc = 0;
                for (int y = -r; y <= r; y++) acc += col[(size_t)(y < 0 ? 0 : y >= h ? h - 1 : y) * st];
                for (int y = 0; y < h; y++) { tmp[y] = (float)(acc / (2 * r + 1)); int o = y - r, i = y + r + 1; acc += col[(size_t)(i >= h ? h - 1 : i) * st] - col[(size_t)(o < 0 ? 0 : o) * st]; }
                for (int y = 0; y < h; y++) col[(size_t)y * st] = tmp[y];
            }
        }
    }
    free(tmp);
}
/* grow (r>0) or shrink (r<0) a 0..1 map with a square max/min filter */
static void grow(float *a, int w, int h, int r) {
    if (!r) return;
    int sh = r < 0; if (sh) r = -r;
    float *t = (float *)malloc(sizeof(float) * (size_t)w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float m = a[(size_t)y * w + x]; int x0 = x - r < 0 ? 0 : x - r, x1 = x + r >= w ? w - 1 : x + r;
        for (int i = x0; i <= x1; i++) { float v = a[(size_t)y * w + i]; if (sh ? v < m : v > m) m = v; }
        t[(size_t)y * w + x] = m;
    }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float m = t[(size_t)y * w + x]; int y0 = y - r < 0 ? 0 : y - r, y1 = y + r >= h ? h - 1 : y + r;
        for (int i = y0; i <= y1; i++) { float v = t[(size_t)i * w + x]; if (sh ? v < m : v > m) m = v; }
        a[(size_t)y * w + x] = m;
    }
    free(t);
}
static inline float bil(const float *a, int w, int h, int ch, int c, float u, float v) {   /* u,v 0..1 */
    float x = u * w - .5f, y = v * h - .5f; int x0 = (int)floorf(x), y0 = (int)floorf(y); float fx = x - x0, fy = y - y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = x0 < 0 ? 0 : x0 >= w ? w - 1 : x0; x1 = x1 < 0 ? 0 : x1 >= w ? w - 1 : x1; y0 = y0 < 0 ? 0 : y0 >= h ? h - 1 : y0; y1 = y1 < 0 ? 0 : y1 >= h ? h - 1 : y1;
    const float *p = a + c;
    return (p[((size_t)y0 * w + x0) * ch] * (1 - fx) + p[((size_t)y0 * w + x1) * ch] * fx) * (1 - fy) + (p[((size_t)y1 * w + x0) * ch] * (1 - fx) + p[((size_t)y1 * w + x1) * ch] * fx) * fy;
}

/* hint text drawn into the picture (set-up view only). x,y from the top-left of the frame, in pixels */
static void hint(const Img *dst, const OfxRectI *win, int x, int y, int scale, const char *s, float r, float g, float b) {
    int len = (int)strlen(s), H = dst->H;
    for (int py = -scale; py < 12 * scale + scale; py++) for (int px = -2 * scale; px < len * 8 * scale + 2 * scale; px++) {
        int X = dst->b.x1 + x + px, Y = dst->b.y1 + (H - 1 - (y + py));
        if (X < win->x1 || X >= win->x2 || Y < win->y1 || Y >= win->y2) continue;
        int on = 0;
        if (px >= 0 && py >= 0 && py < 12 * scale && px < len * 8 * scale) {
            int ch = (unsigned char)s[px / (8 * scale)]; if (ch >= 'a' && ch <= 'z') ch -= 32;
            if (ch >= 32 && ch < 96) on = (HINTFONT[ch - 32][py / scale] >> (7 - (px / scale) % 8)) & 1;
        }
        float o[4]; rd(dst, X, Y, o);
        if (on) { o[0] = r; o[1] = g; o[2] = b; } else { o[0] *= .25f; o[1] *= .25f; o[2] *= .25f; }
        if (o[3] < 1) o[3] = on ? 1 : (o[3] + 1) * .5f;
        wr(dst, X, Y, o);
    }
}

/* draw the note (word-wrapped) near the top of the picture */
static void draw_note(OfxImageEffectHandle fx, const Img *dst, const OfxRectI *win, int y0) {
    char note[600]; getStr(fx, "note", note, sizeof note);
    if (!note[0]) return;
    int sc = (dst->W < dst->H ? dst->W : dst->H) / 360; if (sc < 1) sc = 1;
    int per = (dst->W - 16 * sc) / (8 * sc); if (per < 12) per = 12; if (per > 90) per = 90;
    char *p = note; int line = 0;
    while (*p && line < 8) {
        int n = (int)strlen(p); if (n > per) { n = per; while (n > 8 && p[n] != ' ') n--; }
        char keep = p[n]; p[n] = 0; hint(dst, win, 6 * sc, y0 + line * 15 * sc, sc, p, 1, .45f, .45f); p[n] = keep;
        p += n; while (*p == ' ') p++; line++;
    }
}

/* ================================================================== MAGIC FACE */

typedef struct { int t; double x, y; int size; } Anchor;
static int parse_anchors(const char *s, Anchor *a, int cap) {
    int n = 0;
    while (*s && n < cap) {
        if (sscanf(s, "%d:%lf:%lf:%d", &a[n].t, &a[n].x, &a[n].y, &a[n].size) == 4) n++;
        s = strchr(s, ';'); if (!s) break; s++;
    }
    return n;
}
static int itime(double t) { return (int)floor(t + 0.5); }
static unsigned now_seed(void) { return (unsigned)time(NULL); }

static void write_anchors(OfxImageEffectHandle fx, const Anchor *a, int n);
/* add or replace the anchor at this frame, keep them in order */
static void face_set_anchor(OfxImageEffectHandle fx, double time) {
    char cur[4096], out[4096]; Anchor a[65]; int t = itime(time);
    getStr(fx, "anchors", cur, sizeof cur);
    int n = parse_anchors(cur, a, 64), at = -1;
    for (int i = 0; i < n; i++) if (a[i].t == t) at = i;
    if (at < 0) { if (n == 64) { memmove(a, a + 1, sizeof(Anchor) * 63); n = 63; } at = n++; }
    a[at].t = t; a[at].x = CLAMP01(getD(fx, "x", time)); a[at].y = 1.0 - CLAMP01(getD(fx, "y", time)); a[at].size = getI(fx, "select", time) - 1;
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (a[j].t < a[i].t) { Anchor s = a[i]; a[i] = a[j]; a[j] = s; }
    (void)out;
    char id[64]; getStr(fx, "id", id, sizeof id);
    if (!id[0]) { static unsigned ctr; snprintf(id, sizeof id, "mf%08x%04x%04x", now_seed(), (unsigned)(((uintptr_t)fx >> 4) & 0xffff), (ctr++ * 7919u + (unsigned)clock()) & 0xffff); setStr(fx, "id", id); }
    write_anchors(fx, a, n); setStr(fx, "note", "");
}

static void write_anchors(OfxImageEffectHandle fx, const Anchor *a, int n) {
    char out[4096]; size_t L = 0; out[0] = 0;
    for (int i = 0; i < n && L + 40 < sizeof out; i++) L += (size_t)snprintf(out + L, sizeof out - L, "%d:%.4f:%.4f:%d;", a[i].t, a[i].x, a[i].y, a[i].size);
    setStr(fx, "anchors", out);
}
/* "How much to select" changed: apply it to the find that this frame belongs to */
static void face_set_size(OfxImageEffectHandle fx, double time) {
    char cur[4096]; Anchor a[65]; int t = itime(time);
    getStr(fx, "anchors", cur, sizeof cur);
    int n = parse_anchors(cur, a, 64), at = 0;
    if (!n) return;
    for (int i = 0; i < n; i++) if (a[i].t <= t) at = i;
    a[at].size = getI(fx, "select", time) - 1;
    write_anchors(fx, a, n);
}

/* 1024x1024 RGB, top row first, from a source frame */
static unsigned char *small_rgb(const Img *src) {
    unsigned char *o = (unsigned char *)malloc(1024 * 1024 * 3);
    for (int y = 0; y < 1024; y++) {
        int sy = src->b.y1 + (int)((1023 - y + .5) * src->H / 1024.0);
        for (int x = 0; x < 1024; x++) {
            float p[4]; rd(src, src->b.x1 + (int)((x + .5) * src->W / 1024.0), sy, p);
            unsigned char *q = o + ((size_t)y * 1024 + x) * 3;
            for (int c = 0; c < 3; c++) q[c] = (unsigned char)(CLAMP01(p[c]) * 255.f + .5f);
        }
    }
    return o;
}

enum { S_OK_, S_NOANCHOR, S_UNTRACKED, S_LOST, S_NOENGINE };
/* Ask the engine for this frame's mask. mask: 65536 signed bytes, top row first. */
static int face_mask(const char *id, const char *anchors, int t, const Img *src, signed char *mask) {
    char path[4400], state[32]; int st; unsigned char *body = NULL; size_t bl = 0;
    if (!anchors[0]) return S_NOANCHOR;
    snprintf(path, sizeof path, "/seg?id=%s&t=%d&a=%s", id[0] ? id : "x", t, anchors);
    if (request(PORT_FACE, "GET", path, NULL, 0, &st, state, &body, &bl, 30) != 0) return S_NOENGINE;
    if (st == 409 && src) {
        free(body); body = NULL;
        unsigned char *rgb = small_rgb(src);
        int r = request(PORT_FACE, "POST", path, rgb, 1024 * 1024 * 3, &st, state, &body, &bl, 120);
        free(rgb);
        if (r != 0) return S_NOENGINE;
    }
    int res = S_UNTRACKED;
    if (st == 200 && bl == 65536) { memcpy(mask, body, 65536); res = S_OK_; }
    else if (!strcmp(state, "lost")) res = S_LOST;
    free(body);
    return res;
}

static OfxStatus face_render(OfxImageEffectHandle fx, OfxPropertySetHandle in) {
    double time = 0; OfxRectI win; OfxImageClipHandle cs = NULL, cd = NULL; Img src, dst;
    gProp->propGetDouble(in, kOfxPropTime, 0, &time);
    gProp->propGetIntN(in, kOfxImageEffectPropRenderWindow, 4, &win.x1);
    gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &cs, NULL);
    gFx->clipGetHandle(fx, kOfxImageEffectOutputClipName, &cd, NULL);
    if (!fetch(cd, time, &dst)) return kOfxStatFailed;
    if (!fetch(cs, time, &src)) { release(&dst); return kOfxStatFailed; }
    if (win.x1 < dst.b.x1) win.x1 = dst.b.x1; if (win.y1 < dst.b.y1) win.y1 = dst.b.y1;
    if (win.x2 > dst.b.x2) win.x2 = dst.b.x2; if (win.y2 > dst.b.y2) win.y2 = dst.b.y2;

    int view = getI(fx, "view", time), flip = getI(fx, "flip", time);
    double px = CLAMP01(getD(fx, "x", time)), py = CLAMP01(getD(fx, "y", time));
    double soft = getD(fx, "soft", time), gr = getD(fx, "grow", time), bl = getD(fx, "blur", time);
    char id[64], anchors[4096]; getStr(fx, "id", id, sizeof id); getStr(fx, "anchors", anchors, sizeof anchors);
    signed char *mask = (signed char *)malloc(65536);
    int state = face_mask(id, anchors, itime(time), &src, mask);

    int W = src.W, H = src.H, L = W > H ? W : H;
    int mw = W, mh = H; if (L > 640) { mw = (int)(W * 640.0 / L + .5); mh = (int)(H * 640.0 / L + .5); } if (mw < 2) mw = 2; if (mh < 2) mh = 2;
    float *al = (float *)calloc((size_t)mw * mh, sizeof(float));
    if (state == S_OK_) {
        float *m = (float *)malloc(sizeof(float) * 65536);
        for (int i = 0; i < 65536; i++) m[i] = CLAMP01(mask[i] * 0.0833f + 0.5f);
        for (int y = 0; y < mh; y++) for (int x = 0; x < mw; x++) al[(size_t)y * mw + x] = bil(m, 256, 256, 1, 0, (x + .5f) / mw, (y + .5f) / mh);
        free(m);
        double k = (double)(mw > mh ? mw : mh) / 1920.0;
        int c = (mw > mh ? mw : mh) / 110; if (c < 1) c = 1;
        grow(al, mw, mh, c); grow(al, mw, mh, -c);                 /* close: fill pinholes */
        grow(al, mw, mh, -(c / 2 + 1)); grow(al, mw, mh, c / 2 + 1);   /* open: drop specks */
        int g = (int)lround(gr * k); if (g) grow(al, mw, mh, g);
        int r = (int)lround(soft * k * 1.2); if (r > 0) blur(al, mw, mh, 1, r);
    }
    free(mask);
    if (flip && state == S_OK_ && view != 0) for (size_t i = 0; i < (size_t)mw * mh; i++) al[i] = 1 - al[i];

    float *sm = NULL; int bw = 0, bh = 0;       /* a small blurred copy of the frame, for the blur view */
    if (view == 1 && state == S_OK_) {
        double sigma = bl * L / 1920.0 / 2.0; if (sigma < 1) sigma = 1;
        double q = sigma / 4.0; if (q < 1) q = 1;
        bw = (int)(W / q); bh = (int)(H / q); if (bw < 2) bw = 2; if (bh < 2) bh = 2;
        sm = (float *)malloc(sizeof(float) * (size_t)bw * bh * 3);
        for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
            float p[4]; rd(&src, src.b.x1 + (int)((x + .5) * W / bw), src.b.y1 + (int)((bh - 1 - y + .5) * H / bh), p);
            memcpy(sm + ((size_t)y * bw + x) * 3, p, 12);
        }
        blur(sm, bw, bh, 3, (int)lround(sigma / q) < 1 ? 1 : (int)lround(sigma / q));
    }

    double cx = px * W, cyTop = (1 - py) * H, R = (W < H ? W : H) / 26.0, th = (W < H ? W : H) / 300.0 + 1;
    float tc[3] = {1, .85f, .1f};
    if (state == S_OK_) { tc[0] = .2f; tc[1] = 1; tc[2] = .4f; } else if (state == S_LOST || state == S_NOENGINE) { tc[0] = 1; tc[1] = .25f; tc[2] = .25f; }
    for (int Y = win.y1; Y < win.y2; Y++) {
        float v = 1.f - (Y - src.b.y1 + .5f) / H;       /* 0 at the top */
        for (int X = win.x1; X < win.x2; X++) {
            float u = (X - src.b.x1 + .5f) / W, s[4], o[4];
            rd(&src, X, Y, s);
            float a = state == S_OK_ ? bil(al, mw, mh, 1, 0, u, v) : 0;
            if (view == 0) {
                o[0] = s[0] * (1 - .55f * a) + 1.f * .55f * a; o[1] = s[1] * (1 - .55f * a) + .47f * .55f * a; o[2] = s[2] * (1 - .55f * a) + .75f * .55f * a; o[3] = s[3];
                double dx = (X - src.b.x1 + .5) - cx, dy = (H - (Y - src.b.y1 + .5)) - cyTop, d = sqrt(dx * dx + dy * dy);
                int ring = fabs(d - R) < th, cross = (fabs(dx) < th * .7 && fabs(dy) < R * 1.5) || (fabs(dy) < th * .7 && fabs(dx) < R * 1.5);
                int edge = fabs(d - R) < th * 2 || (fabs(dx) < th * 1.6 && fabs(dy) < R * 1.5 + th) || (fabs(dy) < th * 1.6 && fabs(dx) < R * 1.5 + th);
                if (ring || cross) { o[0] = tc[0]; o[1] = tc[1]; o[2] = tc[2]; if (o[3] < 1) o[3] = 1; }
                else if (edge) { o[0] *= .2f; o[1] *= .2f; o[2] *= .2f; }
            } else if (view == 1) {
                if (a > 0 && sm) { for (int c = 0; c < 3; c++) o[c] = s[c] * (1 - a) + bil(sm, bw, bh, 3, c, u, v) * a; o[3] = s[3]; }
                else memcpy(o, s, sizeof o);
            } else if (view == 2) {
                o[0] = s[0] * a; o[1] = s[1] * a; o[2] = s[2] * a; o[3] = s[3] * a;
            } else { o[0] = o[1] = o[2] = a; o[3] = 1; }
            wr(&dst, X, Y, o);
        }
    }
    if (view == 0) {
        int sc = (W < H ? W : H) / 360; if (sc < 1) sc = 1; int x0 = 6 * sc, y0 = 6 * sc, lh = 15 * sc;
        if (state == S_NOANCHOR) { hint(&dst, &win, x0, y0, sc, "MAGIC FACE: PUT THE TARGET ON THE SUBJECT,", 1, 1, 1); hint(&dst, &win, x0, y0 + lh, sc, "THEN PRESS  FIND SUBJECT HERE", 1, 1, 1); }
        else if (state == S_UNTRACKED) { hint(&dst, &win, x0, y0, sc, "NOT FOLLOWED TO THIS FRAME YET.", 1, .85f, .1f); hint(&dst, &win, x0, y0 + lh, sc, "PRESS  FOLLOW THROUGH THE CLIP", 1, .85f, .1f); }
        else if (state == S_LOST) { hint(&dst, &win, x0, y0, sc, "SUBJECT LOST HERE. PUT THE TARGET ON IT", 1, .4f, .4f); hint(&dst, &win, x0, y0 + lh, sc, "AND PRESS  FIND SUBJECT HERE", 1, .4f, .4f); }
        else if (state == S_NOENGINE) { hint(&dst, &win, x0, y0, sc, "MAGIC FACE ENGINE IS NOT ANSWERING.", 1, .4f, .4f); hint(&dst, &win, x0, y0 + lh, sc, "RUN  INSTALL RESOLVE EFFECTS  AGAIN", 1, .4f, .4f); }
        draw_note(fx, &dst, &win, y0 + 3 * lh);
    }
    free(al); free(sm); release(&src); release(&dst);
    return kOfxStatOK;
}

/* Follow the subject through the whole clip, frame by frame, asking the host for each frame. */
static void face_track_all(OfxImageEffectHandle fx) {
    char id[64], anchors[4096]; Anchor a[64]; OfxImageClipHandle cs = NULL; OfxPropertySetHandle cp = NULL; double range[2] = {0, 0};
    getStr(fx, "id", id, sizeof id); getStr(fx, "anchors", anchors, sizeof anchors);
    int n = parse_anchors(anchors, a, 64);
    if (!n) { say(fx, "Put the target on the subject and press \"Find subject here\" first."); return; }
    setStr(fx, "note", "");
    gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &cs, &cp);
    if (cp) gProp->propGetDoubleN(cp, kOfxImageEffectPropFrameRange, 2, range);
    int first = itime(range[0]), last = itime(range[1]);
    if (last <= first) { first = a[0].t - 100000; last = a[n - 1].t + 100000; }   /* host gave no range: go until frames run out */
    signed char *mask = (signed char *)malloc(65536);
    long total = (long)(last - first) + 1, done = 0; int failed = 0, stop = 0;
    if (gProg) gProg->progressStart(fx, "Magic Face is following the subject");
    for (int dir = 1; dir >= -1 && !stop; dir -= 2) {
        for (int t = dir > 0 ? a[0].t : a[0].t - 1; t >= first && t <= last; t += dir) {
            Img src; int st = face_mask(id, anchors, t, NULL, mask);       /* already known? */
            if (st == S_UNTRACKED || st == S_NOANCHOR) {
                if (!fetch(cs, (double)t, &src)) { if (t == a[0].t) failed = 1; break; }
                st = face_mask(id, anchors, t, &src, mask); release(&src);
            }
            if (st == S_NOENGINE) { failed = 2; stop = 1; break; }
            if (st == S_LOST) {                       /* nothing more to follow until the next find */
                if (dir < 0) break;
                int nx = -1; for (int i = 0; i < n; i++) if (a[i].t > t) { nx = a[i].t; break; }
                if (nx < 0) break;
                done += nx - 1 - t; t = nx - 1;
            }
            done++;
            if (gProg && total > 0 && total < 400000 && gProg->progressUpdate(fx, (double)done / total) != kOfxStatOK) { stop = 1; break; }
            if (gFx->abort(fx)) { stop = 1; break; }
        }
    }
    if (gProg) gProg->progressEnd(fx);
    free(mask);
    if (failed == 1) say(fx, "Resolve did not hand over the frames. Play the clip from the frame where you found the subject, and Magic Face will follow it as it plays.");
    if (failed == 2) say(fx, "The Magic Face engine is not answering. Run \"Install Resolve effects\" again.");
}

static OfxStatus face_changed(OfxImageEffectHandle fx, OfxPropertySetHandle in) {
    char *type = NULL, *name = NULL, *why = NULL; double time = 0;
    gProp->propGetString(in, kOfxPropType, 0, &type); gProp->propGetString(in, kOfxPropName, 0, &name);
    gProp->propGetString(in, kOfxPropChangeReason, 0, &why); gProp->propGetDouble(in, kOfxPropTime, 0, &time);
    if (!type || strcmp(type, kOfxTypeParameter) || !name || !why || strcmp(why, kOfxChangeUserEdited)) return kOfxStatReplyDefault;
    if (!strcmp(name, "find")) face_set_anchor(fx, time);
    else if (!strcmp(name, "select")) face_set_size(fx, time);
    else if (!strcmp(name, "track")) face_track_all(fx);
    else if (!strcmp(name, "reset")) {
        setStr(fx, "anchors", ""); setStr(fx, "id", ""); setStr(fx, "note", "");     /* a fresh id next time, so a copied effect never shares tracking */
    } else return kOfxStatReplyDefault;
    return kOfxStatOK;
}

/* a click in the viewer (Open FX overlay on) moves the target there and finds the subject */
static OfxStatus face_interact(const char *action, const void *handle, OfxPropertySetHandle in, OfxPropertySetHandle out) {
    (void)handle; (void)out;
    if (!strcmp(action, kOfxInteractActionPenDown)) {
        void *e = NULL; double pen[2] = {0, 0}, time = 0; OfxImageClipHandle cs = NULL; OfxRectD rod = {0, 0, 0, 0};
        gProp->propGetPointer(in, kOfxPropEffectInstance, 0, &e);
        OfxImageEffectHandle fx = (OfxImageEffectHandle)e;
        if (!fx) return kOfxStatReplyDefault;
        gProp->propGetDoubleN(in, kOfxInteractPropPenPosition, 2, pen); gProp->propGetDouble(in, kOfxPropTime, 0, &time);
        if (getI(fx, "view", time) != 0) return kOfxStatReplyDefault;
        gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &cs, NULL);
        if (!cs || gFx->clipGetRegionOfDefinition(cs, time, &rod) != kOfxStatOK || rod.x2 <= rod.x1 || rod.y2 <= rod.y1) return kOfxStatReplyDefault;
        double x = (pen[0] - rod.x1) / (rod.x2 - rod.x1), y = (pen[1] - rod.y1) / (rod.y2 - rod.y1);
        if (x < 0 || x > 1 || y < 0 || y > 1) return kOfxStatReplyDefault;
        OfxParamHandle hx = par(fx, "x"), hy = par(fx, "y");
        if (hx) gParam->paramSetValue(hx, x); if (hy) gParam->paramSetValue(hy, y);
        face_set_anchor(fx, time);
        return kOfxStatOK;
    }
    if (!strcmp(action, kOfxActionDescribe) || !strcmp(action, kOfxActionCreateInstance) || !strcmp(action, kOfxActionDestroyInstance) || !strcmp(action, kOfxInteractActionDraw)) return kOfxStatOK;
    return kOfxStatReplyDefault;
}

static void face_describe_ctx(OfxImageEffectHandle fx) {
    OfxParamSetHandle ps = NULL; gFx->getParamSet(fx, &ps);
    defChoice(ps, "view", "Show", "Set up shows what is selected. The other choices are the finished result.", 0, 4, "Set up (shows what is selected)", "Blur the subject", "Cut out the subject", "Black and white matte");
    defDouble(ps, "x", "Target left / right", "Slide the target onto the subject. With the Open FX overlay on you can also click the subject in the viewer.", 0.5, 0, 1);
    defDouble(ps, "y", "Target up / down", "Slide the target onto the subject.", 0.5, 0, 1);
    defButton(ps, "find", "Find subject here", "Selects whatever is under the target on this frame.");
    defChoice(ps, "select", "How much to select", "If only part of the subject lights up choose More. If too much lights up choose Less.", 0, 4, "Automatic", "Less", "Normal", "More");
    defButton(ps, "track", "Follow through the clip", "Follows the subject through every frame. Do this once before you export.");
    defDouble(ps, "soft", "Soft edge", NULL, 2, 0, 20);
    defDouble(ps, "grow", "Grow or shrink", NULL, 0, -20, 40);
    defDouble(ps, "blur", "Blur amount", NULL, 40, 5, 120);
    defBool(ps, "flip", "Affect everything except the subject", NULL, 0);
    defButton(ps, "reset", "Start over", "Forgets the subject and everything followed so far.");
    defHidden(ps, "id"); defHidden(ps, "anchors"); defHidden(ps, "note");
}

/* ================================================================== CAPT CAPTIONS */

typedef struct { int s, e; char w[40]; } Word;
typedef struct { unsigned char *rgba; int x, y, w, h; unsigned long long key; } Layer;      /* cached drawn caption, top row first, premultiplied */
#define NPROBE 6
#define PSIZE 128
#define PBYTES (PSIZE * PSIZE)
typedef struct { Layer layer; Word *words; int nwords; unsigned long long wordsKey; } CaptInst;
/* Small pictures of the frames drawn most recently, kept for finding a clip's file. They are shared by all
   copies of the effect, because Resolve draws with one copy and runs the buttons on another. */
static struct { unsigned char probe[NPROBE][PBYTES]; double ptime[NPROBE]; time_t when[NPROBE]; int np, pnext, pw, ph; } gSeen;

/* The ten caption fonts. Each has up to four files: regular, bold, italic, bold italic. A missing one is
   made from the nearest: slanted for italic, thickened for bold. "heavy" faces are already bold as they are. */
typedef struct { const char *name; const char *file[4]; int system, heavy; } Family;
#define NFAMILY 10
static const Family FAMILY[NFAMILY] = {
    {"Poppins",    {"Poppins-Regular.ttf", "Poppins-Black.ttf", "Poppins-Italic.ttf", "Poppins-BlackItalic.ttf"}, 0, 0},
    {"Anton",      {"Anton-Regular.ttf", NULL, NULL, NULL}, 0, 1},
    {"Montserrat", {"Montserrat-Regular.ttf", "Montserrat-ExtraBold.ttf", "Montserrat-Italic.ttf", "Montserrat-ExtraBoldItalic.ttf"}, 0, 0},
    {"Bebas Neue", {"BebasNeue-Regular.ttf", NULL, NULL, NULL}, 0, 1},
    {"Oswald",     {"Oswald-Regular.ttf", "Oswald-Bold.ttf", NULL, NULL}, 0, 0},
    {"Roboto",     {"Roboto-Regular.ttf", "Roboto-Black.ttf", "Roboto-Italic.ttf", "Roboto-BlackItalic.ttf"}, 0, 0},
    {"Open Sans",  {"OpenSans-Regular.ttf", "OpenSans-ExtraBold.ttf", "OpenSans-Italic.ttf", "OpenSans-ExtraBoldItalic.ttf"}, 0, 0},
    {"Lato",       {"Lato-Regular.ttf", "Lato-Black.ttf", "Lato-Italic.ttf", "Lato-BlackItalic.ttf"}, 0, 0},
    {"Impact",     {"impact.ttf", NULL, NULL, NULL}, 1, 1},
    {"Arial",      {"arial.ttf", "arialbd.ttf", "ariali.ttf", "arialbi.ttf"}, 1, 0},
};
static unsigned char *gFontData[NFAMILY * 4]; static stbtt_fontinfo gFont[NFAMILY * 4]; static int gFontOK[NFAMILY * 4];
static int font_ready_locked(int i);
static int font_ready(int i) { lock(); int r = font_ready_locked(i); unlock(); return r; }
static int font_ready_locked(int i) {
    if (gFontOK[i]) return gFontOK[i] > 0;
    gFontOK[i] = -1; load_engine_dirs();
    const Family *fam = &FAMILY[i / 4]; const char *file = fam->file[i % 4];
    if (!file) return 0;
    char p[800];
#ifdef _WIN32
    if (fam->system) { wchar_t w[300]; char win[400] = "C:\\Windows"; if (GetWindowsDirectoryW(w, 300)) WideCharToMultiByte(CP_UTF8, 0, w, -1, win, sizeof win, NULL, NULL); snprintf(p, sizeof p, "%s\\Fonts\\%s", win, file); }
    else snprintf(p, sizeof p, "%s\\fonts\\%s", gDirCapt, file);
#else
    snprintf(p, sizeof p, "%s/fonts/%s", gDirCapt, file);
#endif
    FILE *f = open_u8(p); if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *d = (unsigned char *)malloc((size_t)n);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return 0; }
    fclose(f);
    int off = n > 1024 ? stbtt_GetFontOffsetForIndex(d, 0) : -1;       /* a damaged or missing font file must not take Resolve down */
    if (off < 0 || !stbtt_InitFont(&gFont[i], d, off)) { free(d); return 0; }
    gFontData[i] = d; gFontOK[i] = 1; return 1;
}
/* The font file to use for a family and style, and what still has to be faked. Returns -1 when nothing loads. */
static int font_pick(int family, int bold, int italic, int *fake_bold, int *fake_italic) {
    if (family < 0 || family >= NFAMILY) family = 0;
    const Family *fam = &FAMILY[family];
    int tries[4][3] = {{bold + 2 * italic, 0, 0}, {bold, 0, italic}, {2 * italic, bold, 0}, {0, bold, italic}};
    for (int t = 0; t < 4; t++) {
        int slot = family * 4 + tries[t][0];
        if (fam->file[tries[t][0]] && font_ready(slot)) { *fake_bold = tries[t][1] && !fam->heavy; *fake_italic = tries[t][2]; return slot; }
    }
    *fake_bold = 0; *fake_italic = italic;
    if (font_ready(1)) return 1;                    /* Poppins Black, then Anton: the two that were always there */
    if (font_ready(4)) return 4;
    return -1;
}

static unsigned long long fnv(const void *d, size_t n, unsigned long long h) { const unsigned char *p = (const unsigned char *)d; while (n--) { h ^= *p++; h *= 1099511628211ULL; } return h; }

static int parse_words(const char *s, Word **out) {
    int cap = 256, n = 0; Word *w = (Word *)malloc(sizeof(Word) * cap);
    while (*s) {
        int a, b, used = 0; char buf[40];
        if (sscanf(s, "%d %d %39[^|]%n", &a, &b, buf, &used) == 3) { if (n == cap) { cap *= 2; w = (Word *)realloc(w, sizeof(Word) * cap); } w[n].s = a; w[n].e = b; strcpy(w[n].w, buf); n++; }
        s = strchr(s, '|'); if (!s) break; s++;
    }
    *out = w; return n;
}
static int ends(const char *w, const char *set) { size_t l = strlen(w); return l && strchr(set, w[l - 1]) != NULL; }

/* Find the caption on screen at time ms: words [*a, *b) and which one is being spoken. Returns 0 when none. */
static int capt_at(const Word *w, int n, int per, int ms, int *a, int *b, int *hi) {
    int start = 0, maxc = 8 + 6 * per;
    while (start < n) {
        int end = start + 1, chars = (int)strlen(w[start].w);
        while (end < n) {
            const Word *last = &w[end - 1]; int cnt = end - start, c2 = chars + cnt + (int)strlen(w[end].w);
            if (cnt >= per || w[end].s - last->e > 600 || ends(last->w, ".!?") || (ends(last->w, ",") && cnt >= 2) || c2 > maxc) break;
            chars += (int)strlen(w[end].w); end++;
        }
        int cs = w[start].s, ce = w[end - 1].e + 350;
        if (end < n && w[end].s < ce) ce = w[end].s;
        if (ms < cs) return 0;
        if (ms < ce) { *a = start; *b = end; *hi = start; for (int i = start; i < end; i++) if (w[i].s <= ms) *hi = i; return 1; }
        start = end;
    }
    return 0;
}

static const float STYLE[4][2][3] = {{{1, 1, 1}, {1, .851f, .18f}}, {{1, 1, 1}, {1, .541f, .122f}}, {{1, .851f, .18f}, {1, .851f, .18f}}, {{1, 1, 1}, {1, 1, 1}}};

static int next_cp(const char **s) {       /* UTF-8 decode */
    const unsigned char *p = (const unsigned char *)*s; int c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *s = (const char *)p; return c;
}
static float text_width(const stbtt_fontinfo *f, float sc, const char *s) {
    float w = 0; int prev = 0;
    while (*s) { int c = next_cp(&s), adv, lsb; if (prev) w += sc * stbtt_GetCodepointKernAdvance(f, prev, c); stbtt_GetCodepointHMetrics(f, c, &adv, &lsb); w += sc * adv; prev = c; }
    return w;
}
static void text_draw(const stbtt_fontinfo *f, float sc, const char *s, float x, float base, unsigned char *cov, int cw, int chh, float slant) {
    int prev = 0;
    while (*s) {
        int c = next_cp(&s), adv, lsb, x0, y0, x1, y1;
        if (prev) x += sc * stbtt_GetCodepointKernAdvance(f, prev, c);
        stbtt_GetCodepointHMetrics(f, c, &adv, &lsb);
        float sx = x - floorf(x), sy = base - floorf(base);
        stbtt_GetCodepointBitmapBoxSubpixel(f, c, sc, sc, sx, sy, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char *g = (unsigned char *)malloc((size_t)gw * gh);
            stbtt_MakeCodepointBitmapSubpixel(f, g, gw, gh, gw, sc, sc, sx, sy, c);
            int ox = (int)floorf(x) + x0, oy = (int)floorf(base) + y0;
            for (int j = 0; j < gh; j++) { int Y = oy + j; if (Y < 0 || Y >= chh) continue;
                float sh = slant * (base - (float)Y); int si = (int)floorf(sh); float fr = sh - (float)si;      /* italic made by leaning each row */
                for (int i = 0; i < gw; i++) {
                    int v = g[j * gw + i]; if (!v) continue;
                    int X = ox + i + si;
                    if (fr < 0.02f) { if (X >= 0 && X < cw) { unsigned char *d = cov + (size_t)Y * cw + X; if (v > *d) *d = (unsigned char)v; } continue; }
                    int v0 = (int)(v * (1 - fr) + .5f), v1 = (int)(v * fr + .5f);
                    if (X >= 0 && X < cw) { unsigned char *d = cov + (size_t)Y * cw + X; int t = *d + v0; *d = (unsigned char)(t > 255 ? 255 : t); }
                    if (X + 1 >= 0 && X + 1 < cw) { unsigned char *d = cov + (size_t)Y * cw + X + 1; int t = *d + v1; *d = (unsigned char)(t > 255 ? 255 : t); }
                } }
            free(g);
        }
        x += sc * adv; prev = c;
    }
}

/* grow a coverage map by a round brush of radius r (dst starts empty or holds something to keep) */
static void dilate_round(const unsigned char *src, unsigned char *dst, int w, int h, int r) {
    unsigned char *tmp = (unsigned char *)calloc((size_t)w * 2 + 2, 1);
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)sqrt((double)r * r - (double)dy * dy);
        for (int y = 0; y < h; y++) { int sy = y + dy; if (sy < 0 || sy >= h) continue;
            const unsigned char *srow = src + (size_t)sy * w; unsigned char *drow = dst + (size_t)y * w;
            /* horizontal max of radius dx (van Herk running maxima; plain loop near the edges) */
            unsigned char *lft = tmp, *rgt = tmp + w;
            int win = 2 * dx + 1;
            if (dx == 0) { for (int x = 0; x < w; x++) if (srow[x] > drow[x]) drow[x] = srow[x]; continue; }
            for (int x = 0; x < w; x++) lft[x] = (x % win == 0) ? srow[x] : (srow[x] > lft[x - 1] ? srow[x] : lft[x - 1]);
            for (int x = w - 1; x >= 0; x--) rgt[x] = (x == w - 1 || (x + 1) % win == 0) ? srow[x] : (srow[x] > rgt[x + 1] ? srow[x] : rgt[x + 1]);
            for (int x = 0; x < w; x++) {
                unsigned char m = 0;
                if (x - dx < 0 || x + dx >= w) { for (int i = x - dx; i <= x + dx; i++) if (i >= 0 && i < w && srow[i] > m) m = srow[i]; }
                else m = rgt[x - dx] > lft[x + dx] ? rgt[x - dx] : lft[x + dx];
                if (m > drow[x]) drow[x] = m;
            }
        }
    }
    free(tmp);
}

typedef struct { int family, bold, italic, colors, caps, light; double size, pos, outline; float text[3], pop[3]; } CapStyle;

/* Draw one caption into the instance's layer (reused while the same caption and word are showing). */
static void capt_layer(CaptInst *ci, const Word *w, int a, int b, int hi, int W, int H, const CapStyle *cs) {
    struct { int a, b, hi, W, H; CapStyle cs; } k; memset(&k, 0, sizeof k);
    k.a = a; k.b = b; k.hi = cs->light ? hi : -1; k.W = W; k.H = H; k.cs = *cs;
    unsigned long long key = fnv(&k, sizeof k, ci->wordsKey);
    Layer *L = &ci->layer;
    if (L->rgba && L->key == key) return;
    free(L->rgba); L->rgba = NULL; L->key = key; L->w = L->h = 0;
    int fake_bold = 0, fake_italic = 0, caps = cs->caps, light = cs->light;
    int font = font_pick(cs->family, cs->bold, cs->italic, &fake_bold, &fake_italic);
    if (font < 0) return;
    const stbtt_fontinfo *f = &gFont[font];
    double size = cs->size, pos = cs->pos, outline = cs->outline;
    float px = (float)(W * size / 100.0); if (px < 12) px = 12;
    float sc = stbtt_ScaleForMappingEmToPixels(f, px), slant = fake_italic ? 0.2f : 0.0f;
    int sw = (int)(px * outline / 100.0); if (outline > 0 && sw < 2) sw = 2;
    int fat = fake_bold ? (int)(px / 38.0f + 0.5f) : 0; if (fake_bold && fat < 1) fat = 1;
    int asc, desc, gap, adv, lsb; stbtt_GetFontVMetrics(f, &asc, &desc, &gap); stbtt_GetCodepointHMetrics(f, ' ', &adv, &lsb);
    float space = adv * sc + sw * 0.7f + 2 * fat, lh = (asc - desc) * sc * 0.98f, maxw = W * 0.88f;
    int nw = b - a; if (nw > 12) nw = 12;
    char txt[12][44]; float ww[12], wx[12]; int line[12], nl = 1; float lw[12] = {0};
    for (int i = 0; i < nw; i++) {
        strcpy(txt[i], w[a + i].w);
        size_t l = strlen(txt[i]); while (l && strchr(".,;:", txt[i][l - 1])) txt[i][--l] = 0;
        if (caps) for (char *c = txt[i]; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
        ww[i] = text_width(f, sc, txt[i]) + 2 * fat;
        if (lw[nl - 1] > 0 && lw[nl - 1] + space + ww[i] > maxw && nl < 12) nl++;
        wx[i] = lw[nl - 1] > 0 ? lw[nl - 1] + space : 0; lw[nl - 1] = wx[i] + ww[i]; line[i] = nl - 1;
    }
    float widest = 0; for (int i = 0; i < nl; i++) if (lw[i] > widest) widest = lw[i];
    int lean = (int)ceilf(slant * asc * sc) + 1;                   /* room for the tops of leaning letters */
    int pad = sw + fat + 3 + (fake_italic ? lean : 0), lw_px = (int)ceilf(widest) + 2 * pad, lh_px = (int)ceilf(lh * nl) + 2 * pad;
    if (lw_px > W + 2 * pad) lw_px = W + 2 * pad;
    int y0 = (int)(H * pos / 100.0 - lh * nl / 2.0); if (y0 < sw + 2) y0 = sw + 2; if (y0 > H - (int)(lh * nl) - sw - 2) y0 = H - (int)(lh * nl) - sw - 2;
    size_t N = (size_t)lw_px * lh_px;
    unsigned char *base = (unsigned char *)calloc(N, 1), *pop = (unsigned char *)calloc(N, 1), *all = (unsigned char *)calloc(N, 1), *out = (unsigned char *)calloc(N, 1);
    for (int i = 0; i < nw; i++) {
        float x = pad + (widest - lw[line[i]]) / 2 + wx[i] + fat - (fake_italic ? slant * asc * sc * 0.35f : 0), bl = pad + line[i] * lh + asc * sc;
        text_draw(f, sc, txt[i], x, bl, (light && a + i == hi) ? pop : base, lw_px, lh_px, slant);
    }
    if (fat > 0) {                                  /* bold made by thickening the letters */
        unsigned char *t = (unsigned char *)calloc(N, 1);
        dilate_round(base, t, lw_px, lh_px, fat); memcpy(base, t, N); memset(t, 0, N);
        dilate_round(pop, t, lw_px, lh_px, fat); memcpy(pop, t, N);
        free(t);
    }
    for (size_t i = 0; i < N; i++) all[i] = base[i] > pop[i] ? base[i] : pop[i];
    if (sw > 0) dilate_round(all, out, lw_px, lh_px, sw);      /* outline = the text grown by a round brush */
    L->rgba = (unsigned char *)malloc(N * 4); L->w = lw_px; L->h = lh_px; L->x = (int)((W - widest) / 2) - pad; L->y = y0 - pad;
    const float *cb = cs->colors == 4 ? cs->text : STYLE[cs->colors & 3][0], *cp = cs->colors == 4 ? cs->pop : STYLE[cs->colors & 3][1];
    for (size_t i = 0; i < N; i++) {
        float ao = out[i] / 255.f, ab = base[i] / 255.f, ap = pop[i] / 255.f, at = ab > ap ? ab : ap;
        float A = ao > at ? ao : at, r = 0, g = 0, bl2 = 0;       /* black outline underneath, then the letters */
        float tr = at > 0 ? (cb[0] * ab + cp[0] * ap) / (ab + ap) : 0, tg = at > 0 ? (cb[1] * ab + cp[1] * ap) / (ab + ap) : 0, tb = at > 0 ? (cb[2] * ab + cp[2] * ap) / (ab + ap) : 0;
        r = tr * at; g = tg * at; bl2 = tb * at;
        L->rgba[i * 4] = (unsigned char)(r * 255 + .5f); L->rgba[i * 4 + 1] = (unsigned char)(g * 255 + .5f); L->rgba[i * 4 + 2] = (unsigned char)(bl2 * 255 + .5f); L->rgba[i * 4 + 3] = (unsigned char)(A * 255 + .5f);
    }
    free(base); free(pop); free(all); free(out);
}

static CaptInst *capt_inst(OfxImageEffectHandle fx) { OfxPropertySetHandle p = NULL; void *d = NULL; gFx->getPropertySet(fx, &p); gProp->propGetPointer(p, kOfxPropInstanceData, 0, &d); return (CaptInst *)d; }

static double capt_fps(OfxImageEffectHandle fx, double time) {
    static const double RATES[] = {0, 23.976, 24, 25, 29.97, 30, 50, 59.94, 60};
    int rate = getI(fx, "rate", time); double fps = 0;
    if (rate > 0 && rate < 9) return RATES[rate];
    OfxPropertySetHandle ep = NULL, cp = NULL; OfxImageClipHandle c2 = NULL;
    gFx->getPropertySet(fx, &ep); gProp->propGetDouble(ep, kOfxImageEffectPropFrameRate, 0, &fps);
    if (fps < 1 && gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &c2, &cp) == kOfxStatOK && cp) gProp->propGetDouble(cp, kOfxImageEffectPropFrameRate, 0, &fps);
    return fps < 1 ? 30 : fps;
}
/* a small grey copy of a frame, top row first; returns how much it varies (0 = flat) */
static double capt_thumb(const Img *src, unsigned char *out) {
    double sum = 0, sq = 0;
    for (int y = 0; y < PSIZE; y++) for (int x = 0; x < PSIZE; x++) {
        float acc = 0;
        for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
            float p[4]; int X = src->b.x1 + (int)((x + (i + .5) / 2) * src->W / (double)PSIZE), Y = src->b.y1 + (src->H - 1 - (int)((y + (j + .5) / 2) * src->H / (double)PSIZE));
            rd(src, X, Y, p); acc += 0.299f * CLAMP01(p[0]) + 0.587f * CLAMP01(p[1]) + 0.114f * CLAMP01(p[2]);
        }
        float v = acc * (255.0f / 4.0f); out[y * PSIZE + x] = (unsigned char)(v + .5f); sum += v; sq += (double)v * v;
    }
    double mean = sum / PBYTES; return sqrt(sq / PBYTES - mean * mean > 0 ? sq / PBYTES - mean * mean : 0);
}
#define FLAT 1.5        /* a frame that varies less than this (out of 255) identifies nothing */
static void capt_keep_probe(const Img *src, double time) {
    unsigned char *t; time_t now = time_now();
    lock();
    int slot = -1;
    for (int i = 0; i < gSeen.np; i++) if (fabs(gSeen.ptime[i] - time) < 0.5 && now - gSeen.when[i] < 20) slot = i;
    unlock();
    if (slot >= 0) return;                          /* this frame is already kept */
    t = (unsigned char *)malloc(PBYTES);
    if (!t) return;
    if (capt_thumb(src, t) < FLAT) { free(t); return; }
    lock();
    if (gSeen.np < NPROBE) slot = gSeen.np++; else { slot = gSeen.pnext; gSeen.pnext = (gSeen.pnext + 1) % NPROBE; }
    memcpy(gSeen.probe[slot], t, PBYTES); gSeen.ptime[slot] = time; gSeen.when[slot] = now; gSeen.pw = src->W; gSeen.ph = src->H;
    unlock();
    free(t);
}

static OfxStatus capt_render(OfxImageEffectHandle fx, OfxPropertySetHandle in) {
    double time = 0, fps = 0; OfxRectI win; OfxImageClipHandle cs = NULL, cd = NULL; Img src, dst; OfxPropertySetHandle ep = NULL;
    gProp->propGetDouble(in, kOfxPropTime, 0, &time);
    gProp->propGetIntN(in, kOfxImageEffectPropRenderWindow, 4, &win.x1);
    gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &cs, NULL);
    gFx->clipGetHandle(fx, kOfxImageEffectOutputClipName, &cd, NULL);
    if (!fetch(cd, time, &dst)) return kOfxStatFailed;
    if (!fetch(cs, time, &src)) { release(&dst); return kOfxStatFailed; }
    if (win.x1 < dst.b.x1) win.x1 = dst.b.x1; if (win.y1 < dst.b.y1) win.y1 = dst.b.y1;
    if (win.x2 > dst.b.x2) win.x2 = dst.b.x2; if (win.y2 > dst.b.y2) win.y2 = dst.b.y2;
    fps = capt_fps(fx, time); (void)ep;
    int only = getI(fx, "only", time), per = getI(fx, "per", time); if (per < 1) per = 1; if (per > 6) per = 6;
    CaptInst *ci = capt_inst(fx);
    capt_keep_probe(&src, time);
    char *ws = getStrDup(fx, "words"); unsigned long long wk = fnv(ws, strlen(ws), 1469598103934665603ULL);
    if (ci && (wk != ci->wordsKey || !ci->words)) { free(ci->words); ci->nwords = parse_words(ws, &ci->words); ci->wordsKey = wk; }
    free(ws);
    int a = 0, b = 0, hi = 0, W = src.W, H = src.H, show = 0;
    int ms = (int)lround((time / fps + getD(fx, "shift", time)) * 1000.0);
    if (ci && ci->nwords && capt_at(ci->words, ci->nwords, per, ms, &a, &b, &hi)) {
        CapStyle cst; memset(&cst, 0, sizeof cst);
        cst.family = getI(fx, "font", time); cst.bold = getI(fx, "bold", time) != 0; cst.italic = getI(fx, "italic", time) != 0;
        cst.colors = getI(fx, "colors", time); cst.caps = getI(fx, "caps", time) != 0; cst.light = getI(fx, "light", time) != 0;
        cst.size = getD(fx, "size", time); cst.pos = getD(fx, "height", time); cst.outline = getD(fx, "outline", time);
        getRGB(fx, "textcolor", time, cst.text, 1, 1, 1); getRGB(fx, "popcolor", time, cst.pop, 1, 0.851f, 0.18f);
        capt_layer(ci, ci->words, a, b, hi, W, H, &cst);
        show = ci->layer.rgba != NULL;
    }
    const Layer *L = ci ? &ci->layer : NULL;
    for (int Y = win.y1; Y < win.y2; Y++) {
        int ty = H - 1 - (Y - src.b.y1);       /* row from the top */
        for (int X = win.x1; X < win.x2; X++) {
            float s[4], o[4]; int tx = X - src.b.x1;
            if (only) { s[0] = s[1] = s[2] = s[3] = 0; } else rd(&src, X, Y, s);
            if (show && tx >= L->x && tx < L->x + L->w && ty >= L->y && ty < L->y + L->h) {
                const unsigned char *p = L->rgba + ((size_t)(ty - L->y) * L->w + (tx - L->x)) * 4; float A = p[3] / 255.f;
                o[0] = p[0] / 255.f + s[0] * (1 - A); o[1] = p[1] / 255.f + s[1] * (1 - A); o[2] = p[2] / 255.f + s[2] * (1 - A); o[3] = A + s[3] * (1 - A);
            } else memcpy(o, s, sizeof o);
            wr(&dst, X, Y, o);
        }
    }
    if (ci && !ci->nwords && !only) {
        int sc = (W < H ? W : H) / 360; if (sc < 1) sc = 1;
        hint(&dst, &win, 6 * sc, 6 * sc, sc, "CAPT CAPTIONS: IN THE INSPECTOR PRESS", 1, 1, 1);
        hint(&dst, &win, 6 * sc, 21 * sc, sc, "WRITE CAPTIONS FOR THIS CLIP", 1, 1, 1);
    }
    if (ci && !ci->nwords) { int sc = (W < H ? W : H) / 360; if (sc < 1) sc = 1; draw_note(fx, &dst, &win, 51 * sc); }
    release(&src); release(&dst);
    return kOfxStatOK;
}

static void url_encode(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s && n + 4 < cap; s++) { unsigned char c = (unsigned char)*s; if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') out[n++] = (char)c; else n += (size_t)snprintf(out + n, 4, "%%%02X", c); }
    out[n] = 0;
}

/* Resolve does not tell an effect which file a clip came from and gives a file box no Browse button,
   so the effect opens the Windows file picker itself. Returns 1 with the chosen file (UTF-8) in path. */
static int pick_file(char *path, size_t cap) {
#ifdef _WIN32
    wchar_t file[1040] = L""; OPENFILENAMEW o;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt == 0 && path[0]) { if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, file, 1040)) file[0] = 0; } else file[0] = 0;
        memset(&o, 0, sizeof o);
        HWND owner = GetActiveWindow();
        if (!owner) { HWND fg = GetForegroundWindow(); DWORD pid = 0; if (fg) GetWindowThreadProcessId(fg, &pid); if (pid == GetCurrentProcessId()) owner = fg; }
        o.lStructSize = sizeof o; o.hwndOwner = owner; o.lpstrFile = file; o.nMaxFile = 1040;
        o.lpstrFilter = L"Video and sound files\0*.mp4;*.mov;*.mkv;*.avi;*.webm;*.m4v;*.ts;*.flv;*.mxf;*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg\0All files\0*.*\0";
        o.lpstrTitle = L"Capt Captions: choose this clip's video or sound file";
        o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetOpenFileNameW(&o)) return WideCharToMultiByte(CP_UTF8, 0, file, -1, path, (int)cap, NULL, NULL) > 0;
        if (CommDlgExtendedError() == 0) return 0;      /* the user closed the picker */
    }
    return 0;
#else
    (void)cap; return path[0] != 0;
#endif
}

/* Wait for the engine to finish. Returns 0 when captions arrived, 1 when the engine could not tell which file the clip is, 2 otherwise. */
static int capt_wait(OfxImageEffectHandle fx, const char *label) {
    int st, res = 2; char state[32]; unsigned char *body = NULL; size_t bl = 0;
    if (gProg) gProg->progressStart(fx, label);
    for (int i = 0; i < 36000; i++) {       /* up to an hour */
        SLEEP_MS(300);
        if (http(PORT_CAPT, "GET", "/job", NULL, 0, &st, state, &body, &bl, 20) != 0) { say(fx, "The Capt Captions engine stopped answering."); break; }
        if (!strcmp(state, "done")) {
            char *w = (char *)body;
            while (w && *w == '#') {                 /* lines the engine adds when it found the file itself */
                char *e = strchr(w, '\n'); if (e) *e = 0;
                if (!strncmp(w, "#file=", 6)) setStr(fx, "file", w + 6);
                else if (!strncmp(w, "#shift=", 7)) { OfxParamHandle h = par(fx, "shift"); if (h) gParam->paramSetValue(h, atof(w + 7)); }
                w = e ? e + 1 : NULL;
            }
            if (w && *w) { setStr(fx, "note", ""); setStr(fx, "words", w); res = 0; } else say(fx, "No speech was found in that file.");
            free(body); body = NULL; break;
        }
        if (!strcmp(state, "nofile")) { free(body); body = NULL; res = 1; break; }
        if (!strcmp(state, "error")) { say(fx, (char *)body); free(body); body = NULL; break; }
        if (gProg) gProg->progressUpdate(fx, atof((char *)body) / 100.0);
        free(body); body = NULL;
    }
    if (gProg) gProg->progressEnd(fx);
    return res;
}
/* let the user choose the clip's file, then write the captions from it */
static void capt_choose(OfxImageEffectHandle fx) {
    int st; char state[32]; unsigned char *body = NULL; size_t bl = 0;
    char file[1024], enc[3200], path[3300]; getStr(fx, "file", file, sizeof file);
    size_t l = strlen(file); while (l && (file[l - 1] == ' ' || file[l - 1] == '"')) file[--l] = 0;
    char *f = file; while (*f == ' ' || *f == '"') f++;
    memmove(file, f, strlen(f) + 1);
    if (!pick_file(file, sizeof file)) return;
    setStr(fx, "file", file); setStr(fx, "note", "");
    url_encode(file, enc, sizeof enc); snprintf(path, sizeof path, "/listen?path=%s", enc);
    if (request(PORT_CAPT, "GET", path, NULL, 0, &st, state, &body, &bl, 20) != 0) { say(fx, "The Capt Captions engine is not answering. Run \"Install Resolve effects\" again."); return; }
    free(body);
    if (st == 404) { say(fx, "That file was not found. Press the button again and choose the clip's file."); return; }
    capt_wait(fx, "Capt Captions is listening");
}
#ifdef _WIN32
static BOOL CALLBACK capt_title_cb(HWND h, LPARAM lp) {
    DWORD pid = 0; wchar_t w[300];
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    if (GetWindowTextW(h, w, 300) <= 0 || wcsncmp(w, L"DaVinci Resolve", 15) || !wcsstr(w, L" - ")) return TRUE;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, (char *)lp, 600, NULL, NULL);
    return FALSE;
}
#endif
/* Find the clip's file by its picture, then write the captions. Falls back to asking for the file. */
static void capt_auto(OfxImageEffectHandle fx, double time) {
    char title[600] = "", enc[2000], times[200] = "", path[2600], state[32]; const char *how = "asked";
    unsigned char *buf = (unsigned char *)malloc((size_t)NPROBE * PBYTES), *body = NULL; size_t bl = 0; int n = 0, st, w = 0, h = 0; double range[2] = {0, 0};
    OfxImageClipHandle cs = NULL; OfxPropertySetHandle cp = NULL; double fps = capt_fps(fx, time);
    gFx->clipGetHandle(fx, kOfxImageEffectSimpleSourceClipName, &cs, &cp);
    if (cp) gProp->propGetDoubleN(cp, kOfxImageEffectPropFrameRange, 2, range);
    /* 1. ask Resolve for the frame on screen and a few around it */
    static const double STEP[] = {0, 1.0, 3.0, -2.0, 6.0};
    for (int i = 0; i < 5 && n < NPROBE && cs; i++) {
        double t = floor(time + STEP[i] * fps + 0.5); Img im;
        if (i && range[1] > range[0] && (t < range[0] || t > range[1])) continue;
        if (!fetch(cs, t, &im)) { if (i == 0) break; else continue; }       /* no frames handed over at all: stop asking */
        if (capt_thumb(&im, buf + (size_t)n * PBYTES) >= FLAT) { snprintf(times + strlen(times), sizeof times - strlen(times), "%s%.3f", n ? "," : "", t); w = im.W; h = im.H; n++; }
        release(&im);
    }
    /* 2. otherwise use what was drawn in the viewer in the last minute */
    if (!n) {
        time_t now = time_now(); int last = -1;
        how = "seen";
        lock();
        for (int i = 0; i < gSeen.np; i++) if (now - gSeen.when[i] < 60 && (last < 0 || gSeen.when[i] >= gSeen.when[last])) last = i;
        for (int pass = 0; pass < 2 && last >= 0; pass++)
            for (int i = 0; i < gSeen.np && n < NPROBE; i++) {
                if ((pass == 0) != (i == last)) continue;
                if (i != last && (now - gSeen.when[i] >= 60 || fabs(gSeen.ptime[i] - gSeen.ptime[last]) > 15 * fps)) continue;
                memcpy(buf + (size_t)n * PBYTES, gSeen.probe[i], PBYTES); snprintf(times + strlen(times), sizeof times - strlen(times), "%s%.3f", n ? "," : "", gSeen.ptime[i]); n++;
            }
        w = gSeen.pw; h = gSeen.ph;
        unlock();
    }
    if (!n) {
        free(buf);
        say(fx, "Could not get a clear picture of this clip. Move to a brighter part of the clip and press again, or press \"Choose the file myself\".");
        return;
    }
#ifdef _WIN32
    EnumWindows(capt_title_cb, (LPARAM)title);
#endif
    url_encode(title, enc, sizeof enc);
    snprintf(path, sizeof path, "/auto?title=%s&w=%d&h=%d&fps=%.4f&t=%.3f&r0=%.3f&r1=%.3f&n=%d&how=%s&times=%s", enc, w, h, fps, time, range[0], range[1], n, how, times);
    setStr(fx, "note", "");
    int r = request(PORT_CAPT, "POST", path, buf, (size_t)n * PBYTES, &st, state, &body, &bl, 20);
    free(buf); free(body);
    if (r != 0) { say(fx, "The Capt Captions engine is not answering. Run \"Install Resolve effects\" again."); return; }
    if (capt_wait(fx, "Capt Captions is finding this clip's file and listening") == 1) {
        say(fx, "Could not tell which file this clip is from. Choose it in the window that opened.");
        capt_choose(fx);
    }
}

static OfxStatus capt_changed(OfxImageEffectHandle fx, OfxPropertySetHandle in) {
    char *type = NULL, *name = NULL, *why = NULL; double time = 0;
    gProp->propGetString(in, kOfxPropType, 0, &type); gProp->propGetString(in, kOfxPropName, 0, &name); gProp->propGetString(in, kOfxPropChangeReason, 0, &why);
    gProp->propGetDouble(in, kOfxPropTime, 0, &time);
    if (!type || strcmp(type, kOfxTypeParameter) || !name || !why || strcmp(why, kOfxChangeUserEdited)) return kOfxStatReplyDefault;
    int st; char state[32]; unsigned char *body = NULL; size_t bl = 0;
    if (!strcmp(name, "auto")) { capt_auto(fx, time); return kOfxStatOK; }
    if (!strcmp(name, "popcolor") || !strcmp(name, "textcolor")) {      /* picking a color means: use my colors */
        OfxParamHandle h = par(fx, "colors"); int cur = 0;
        if (h && gParam->paramGetValue(h, &cur) == kOfxStatOK && cur != 4) gParam->paramSetValue(h, 4);
        return kOfxStatOK;
    }
    if (!strcmp(name, "listen")) { capt_choose(fx); return kOfxStatOK; }
    if (!strcmp(name, "fromapp")) {
        if (request(PORT_CAPT, "GET", "/last", NULL, 0, &st, state, &body, &bl, 20) != 0) { say(fx, "The Capt Captions engine is not answering. Run \"Install Resolve effects\" again."); return kOfxStatOK; }
        if (st == 200 && bl) { setStr(fx, "note", ""); setStr(fx, "words", (char *)body); } else say(fx, "There are no captions from the Capt Captions app yet. Open the app, listen to a clip there, then press this again.");
        free(body);
        return kOfxStatOK;
    }
    if (!strcmp(name, "clear")) { setStr(fx, "words", ""); setStr(fx, "note", ""); return kOfxStatOK; }
    return kOfxStatReplyDefault;
}

static void capt_describe_ctx(OfxImageEffectHandle fx) {
    OfxParamSetHandle ps = NULL; gFx->getParamSet(fx, &ps);
    defButton(ps, "auto", "Write captions for this clip", "Finds this clip's file among the project's media by its picture, listens to it and writes the captions.");
    defButton(ps, "listen", "Choose the file myself", "Opens a file picker. Use this if the wrong file was found, or for a sound-only file.");
    OfxPropertySetHandle p = def(ps, kOfxParamTypeString, "file", "File the captions came from", "Filled in by the buttons above.");
    setS(p, kOfxParamPropStringMode, 0, kOfxParamStringIsFilePath); setS(p, kOfxParamPropDefault, 0, ""); setI(p, kOfxParamPropEvaluateOnChange, 0, 0);
    defButton(ps, "fromapp", "Use captions from the Capt Captions app", "Brings in the captions you last made or corrected in the Capt Captions app.");
    defDouble(ps, "shift", "Move captions earlier or later (seconds)", "Use this if the words appear too early or too late.", 0, -600, 600);
    defChoice(ps, "rate", "Timeline frame rate", "Leave on Automatic unless the captions drift further out of step as the clip plays.", 0, 9, "Automatic", "23.976", "24", "25", "29.97", "30", "50", "59.94", "60");
    defChoice(ps, "colors", "Colors", "Custom uses the two colors below.", 0, 5, "White with yellow pop", "White with orange pop", "All yellow", "All white", "Custom (the two colors below)");
    defRGB(ps, "popcolor", "Spoken word color", "Click the color to open the color picker. Choosing a color here switches Colors to Custom.", 1.0, 0.851, 0.18);
    defRGB(ps, "textcolor", "Other words color", "Click the color to open the color picker. Choosing a color here switches Colors to Custom.", 1.0, 1.0, 1.0);
    defChoice(ps, "font", "Font", NULL, 0, 10, "Poppins", "Anton", "Montserrat", "Bebas Neue", "Oswald", "Roboto", "Open Sans", "Lato", "Impact", "Arial");
    defBool(ps, "bold", "Bold", NULL, 1);
    defBool(ps, "italic", "Italic", NULL, 0);
    OfxPropertySetHandle q = def(ps, kOfxParamTypeInteger, "per", "Words at a time", NULL);
    setI(q, kOfxParamPropDefault, 0, 3); setI(q, kOfxParamPropMin, 0, 1); setI(q, kOfxParamPropMax, 0, 6); setI(q, kOfxParamPropDisplayMin, 0, 1); setI(q, kOfxParamPropDisplayMax, 0, 6);
    defDouble(ps, "size", "Size", NULL, 8.5, 4, 14);
    defDouble(ps, "height", "Height on screen", "0 is the top of the picture, 100 is the bottom.", 68, 8, 92);
    defDouble(ps, "outline", "Outline", NULL, 10, 0, 18);
    defBool(ps, "caps", "ALL CAPS", NULL, 1);
    defBool(ps, "light", "Light up the spoken word", NULL, 1);
    defBool(ps, "only", "Captions only (see-through background)", NULL, 0);
    defButton(ps, "clear", "Remove the captions", NULL);
    defHidden(ps, "words"); defHidden(ps, "note");
}

/* ================================================================== shared entry points */

static OfxStatus describe(OfxImageEffectHandle fx, int which) {
    OfxPropertySetHandle p = NULL; gFx->getPropertySet(fx, &p);
    setS(p, kOfxPropLabel, 0, which == 0 ? "Magic Face" : "Capt Captions");
    setS(p, kOfxImageEffectPluginPropGrouping, 0, "Companion Apps");
    setS(p, kOfxPropPluginDescription, 0, which == 0 ? "Click a face or any subject, follow it through the clip, then blur it or cut it out." : "Bold captions that light up each word as it is spoken.");
    setS(p, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);
    setS(p, kOfxImageEffectPropSupportedContexts, 1, kOfxImageEffectContextGeneral);
    setS(p, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthFloat);
    setS(p, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
    setS(p, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthByte);
    setI(p, kOfxImageEffectPropSupportsTiles, 0, 0);
    setI(p, kOfxImageEffectPropSupportsMultiResolution, 0, 0);
    setI(p, kOfxImageEffectPropTemporalClipAccess, 0, which == 0);
    setI(p, kOfxImageEffectPluginPropFieldRenderTwiceAlways, 0, 0);
    setS(p, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderInstanceSafe);
    if (which == 0) gProp->propSetPointer(p, kOfxImageEffectPluginPropOverlayInteractV1, 0, (void *)face_interact);
    return kOfxStatOK;
}
static OfxStatus describe_ctx(OfxImageEffectHandle fx, int which) {
    OfxPropertySetHandle p = NULL;
    gFx->clipDefine(fx, kOfxImageEffectOutputClipName, &p); setS(p, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gFx->clipDefine(fx, kOfxImageEffectSimpleSourceClipName, &p); setS(p, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    if (which == 0) face_describe_ctx(fx); else capt_describe_ctx(fx);
    return kOfxStatOK;
}
static OfxStatus on_load(void) {
    if (!gHost) return kOfxStatErrMissingHostFeature;
    gProp = (const OfxPropertySuiteV1 *)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
    gFx = (const OfxImageEffectSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
    gParam = (const OfxParameterSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
    gMsg = (const OfxMessageSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxMessageSuite, 1);
    gProg = (const OfxProgressSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxProgressSuite, 1);
    return gProp && gFx && gParam ? kOfxStatOK : kOfxStatErrMissingHostFeature;
}
static OfxStatus entry(int which, const char *action, const void *handle, OfxPropertySetHandle in, OfxPropertySetHandle out) {
    OfxImageEffectHandle fx = (OfxImageEffectHandle)handle; (void)out;
    if (!strcmp(action, kOfxActionLoad)) return on_load();
    if (!strcmp(action, kOfxActionUnload)) return kOfxStatOK;
    if (!gProp || !gFx || !gParam) return kOfxStatErrMissingHostFeature;
    if (!strcmp(action, kOfxActionDescribe)) return describe(fx, which);
    if (!strcmp(action, kOfxImageEffectActionDescribeInContext)) return describe_ctx(fx, which);
    if (!strcmp(action, kOfxActionCreateInstance)) {
        if (which == 1) { OfxPropertySetHandle p = NULL; gFx->getPropertySet(fx, &p); gProp->propSetPointer(p, kOfxPropInstanceData, 0, calloc(1, sizeof(CaptInst))); }
        return kOfxStatOK;
    }
    if (!strcmp(action, kOfxActionDestroyInstance)) {
        if (which == 1) { CaptInst *ci = capt_inst(fx); if (ci) { free(ci->layer.rgba); free(ci->words); free(ci); } OfxPropertySetHandle p = NULL; gFx->getPropertySet(fx, &p); gProp->propSetPointer(p, kOfxPropInstanceData, 0, NULL); }
        return kOfxStatOK;
    }
    if (!strcmp(action, kOfxImageEffectActionRender)) return which == 0 ? face_render(fx, in) : capt_render(fx, in);
    if (!strcmp(action, kOfxActionInstanceChanged)) return which == 0 ? face_changed(fx, in) : capt_changed(fx, in);
    return kOfxStatReplyDefault;
}
static OfxStatus entry_face(const char *a, const void *h, OfxPropertySetHandle i, OfxPropertySetHandle o) { return entry(0, a, h, i, o); }
static OfxStatus entry_capt(const char *a, const void *h, OfxPropertySetHandle i, OfxPropertySetHandle o) { return entry(1, a, h, i, o); }
static void set_host(OfxHost *h) { gHost = h; }

static OfxPlugin gPlugins[2] = {
    {kOfxImageEffectPluginApi, 1, "com.popskya.companion.MagicFace", 1, 0, set_host, entry_face},
    {kOfxImageEffectPluginApi, 1, "com.popskya.companion.CaptCaptions", 1, 0, set_host, entry_capt},
};
OfxExport int OfxGetNumberOfPlugins(void) { return 2; }
OfxExport OfxPlugin *OfxGetPlugin(int nth) { return nth >= 0 && nth < 2 ? &gPlugins[nth] : NULL; }
