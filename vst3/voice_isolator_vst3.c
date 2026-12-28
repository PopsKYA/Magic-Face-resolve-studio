/* Voice Isolator: a VST3 audio effect for DaVinci Resolve (Windows).
 *
 * The heavy work is not in here. The Voice Isolator engine ("<Voice Isolator>\app\fx_server.py") cleans
 * the clip's whole file once. This effect then plays the cleaned sound in step with the clip: it listens
 * to what is coming in, finds that spot in the original file, and puts out the cleaned sound from there.
 * Original code, MIT License. Uses Steinberg's VST3 C API header (see THIRD_PARTY.md).
 * VST is a registered trademark of Steinberg Media Technologies GmbH.
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stddef.h>
#include <time.h>
#include "vst3_c_api.h"
#include "vi_core.h"

#define CC SMTG_STDMETHODCALLTYPE
#define PORT_VOICE 47633
#define OK Steinberg_kResultOk
#define NO Steinberg_kResultFalse
typedef Steinberg_tresult tres;

static HINSTANCE gInst;
static volatile LONG gObjects;
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)r; if (reason == DLL_PROCESS_ATTACH) { gInst = h; DisableThreadLibraryCalls(h); } return TRUE; }

static int same(const char *a, const char *b) { return memcmp(a, b, 16) == 0; }
static void u8w(const char *s, wchar_t *w, int cap) { if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap)) w[0] = 0; }
static void wu8(const wchar_t *w, char *s, int cap) { if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, s, cap, NULL, NULL)) s[0] = 0; }
static void str16(Steinberg_Vst_TChar *dst, const char *src, int cap) { int i = 0; for (; src[i] && i < cap - 1; i++) dst[i] = (Steinberg_Vst_TChar)(unsigned char)src[i]; dst[i] = 0; }

/* ------------------------------------------------------------------ the engine */

static char gDir[600];          /* the Voice Isolator folder, from engines.txt beside this file */
static CRITICAL_SECTION gLock; static volatile LONG gLockInit;
static void glock(void) { if (InterlockedCompareExchange(&gLockInit, 1, 0) == 0) { InitializeCriticalSection(&gLock); InterlockedExchange(&gLockInit, 2); } while (gLockInit != 2) Sleep(0); EnterCriticalSection(&gLock); }
static void gunlock(void) { LeaveCriticalSection(&gLock); }

static void load_dir(void) {
    wchar_t path[700];
    if (gDir[0]) return;
    DWORD n = GetModuleFileNameW(gInst, path, 600);
    if (!n || n >= 600) return;
    wchar_t *sl = wcsrchr(path, L'\\'); if (!sl) return;
    wcscpy(sl + 1, L"engines.txt");
    FILE *f = _wfopen(path, L"rb"); if (!f) return;
    char line[600];
    if (fgets(line, 590, f)) {
        char *b = line; if ((unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) b += 3;
        size_t k = strlen(b);
        while (k && (b[k - 1] == '\n' || b[k - 1] == '\r' || b[k - 1] == ' ' || b[k - 1] == '\\' || b[k - 1] == '/')) b[--k] = 0;
        strcpy(gDir, b);
    }
    fclose(f);
}

/* One blocking request to the engine on this computer. Returns 0 and fills status/state/body, or -1. Caller frees *body. */
static int http(const char *path, int *status, char *state, char **body, int timeout_s) {
    static volatile LONG started;
    if (InterlockedCompareExchange(&started, 1, 0) == 0) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); }
    *status = 0; state[0] = 0; *body = NULL;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return -1;
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(PORT_VOICE); a.sin_addr.s_addr = htonl(0x7f000001);
    DWORD tv = (DWORD)timeout_s * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { closesocket(s); return -1; }
    char head[4700];
    int hn = snprintf(head, sizeof head, "GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", path);
    if (hn <= 0 || hn >= (int)sizeof head || send(s, head, hn, 0) != hn) { closesocket(s); return -1; }
    size_t cap = 8192, len = 0; char *buf = (char *)malloc(cap);
    for (;;) {
        if (len + 4096 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
        int n = recv(s, buf + len, 4000, 0);
        if (n <= 0) break;
        len += (size_t)n;
    }
    closesocket(s);
    if (len < 12) { free(buf); return -1; }
    buf[len] = 0;
    *status = atoi(buf + 9);
    char *end = strstr(buf, "\r\n\r\n");
    if (!end) { free(buf); return -1; }
    char *x = strstr(buf, "X-State: ");
    if (x && x < end) { x += 9; int i = 0; while (i < 31 && x[i] && x[i] != '\r') { state[i] = x[i]; i++; } state[i] = 0; }
    memmove(buf, end + 4, len - (size_t)(end + 4 - buf) + 1);
    *body = buf;
    return 0;
}
static int ping(void) { int st; char state[32], *b; if (http("/ping", &st, state, &b, 3) != 0) return 0; free(b); return st == 200; }
static int ensure_engine(volatile LONG *quit) {
    static time_t lastTry;
    int up = 0;
    glock();
    if (ping()) up = 1;
    else if (time(NULL) - lastTry >= 15) {
        lastTry = time(NULL); load_dir();
        if (gDir[0]) {
            char cmd[1500]; wchar_t wcmd[1500], wcwd[620];
            snprintf(cmd, sizeof cmd, "\"%s\\runtime\\python.exe\" -I -B \"%s\\app\\fx_server.py\"", gDir, gDir);
            u8w(cmd, wcmd, 1500); u8w(gDir, wcwd, 620);
            STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
            if (wcmd[0] && wcwd[0] && CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi)) {
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
                for (int i = 0; i < 100 && !up && !(quit && *quit); i++) { Sleep(250); up = ping(); }
            }
        }
    }
    gunlock();
    return up;
}
static int request(const char *path, int *status, char *state, char **body, int timeout_s, volatile LONG *quit) {
    if (http(path, status, state, body, timeout_s) == 0) return 0;
    if (!ensure_engine(quit)) return -1;
    return http(path, status, state, body, timeout_s);
}
static void url_encode(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s && n + 4 < cap; s++) { unsigned char c = (unsigned char)*s; if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') out[n++] = (char)c; else n += (size_t)snprintf(out + n, 4, "%%%02X", c); }
    out[n] = 0;
}

/* ------------------------------------------------------------------ the cleaned sound on disk */

typedef struct Data { ViData d; HANDLE f[2], m[2]; void *v[2]; struct Data *next; } Data;

static void data_close(Data *x) {
    if (!x) return;
    for (int i = 0; i < 2; i++) { if (x->v[i]) UnmapViewOfFile(x->v[i]); if (x->m[i]) CloseHandle(x->m[i]); if (x->f[i] && x->f[i] != INVALID_HANDLE_VALUE) CloseHandle(x->f[i]); }
    free(x->d.dec); free(x);
}
static Data *data_open(const char *dir) {
    static const char *NAME[2] = {"clean.s16", "orig.s16"};
    Data *x = (Data *)calloc(1, sizeof *x); LARGE_INTEGER size[2];
    if (!x) return NULL;
    for (int i = 0; i < 2; i++) {
        char p[900]; wchar_t w[900];
        snprintf(p, sizeof p, "%s\\%s", dir, NAME[i]); u8w(p, w, 900);
        x->f[i] = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (x->f[i] == INVALID_HANDLE_VALUE || !GetFileSizeEx(x->f[i], &size[i]) || size[i].QuadPart < 4096) { data_close(x); return NULL; }
        x->m[i] = CreateFileMappingW(x->f[i], NULL, PAGE_READONLY, 0, 0, NULL);
        x->v[i] = x->m[i] ? MapViewOfFile(x->m[i], FILE_MAP_READ, 0, 0, 0) : NULL;
        if (!x->v[i]) { data_close(x); return NULL; }
    }
    int64_t n = size[0].QuadPart / 4; if (size[1].QuadPart / 2 < n) n = size[1].QuadPart / 2;
    x->d.clean = (const int16_t *)x->v[0]; x->d.orig = (const int16_t *)x->v[1]; x->d.n = n;
    if (!vi_build_dec(&x->d)) { data_close(x); return NULL; }
    return x;
}

/* ------------------------------------------------------------------ the effect */

enum { P_AMOUNT = 0, P_BYPASS = 1 };
static const char *MODE[3] = {"both", "music", "noise"};

typedef struct Plug {
    Steinberg_Vst_IComponentVtbl *comp;
    Steinberg_Vst_IAudioProcessorVtbl *proc;
    Steinberg_Vst_IEditControllerVtbl *ctrl;
    volatile LONG refs; int inited;
    CRITICAL_SECTION cs;                        /* guards the text below */
    char path[1040]; int mode;                  /* the file to clean, as last asked for */
    char status[300]; int job_running;
    char have_path[1040]; int have_mode; double have_sr;    /* what the loaded sound was made from */
    char cache_dir[900]; int cache_mode, cache_sr; volatile LONG dirty_req;      /* where that sound is kept, saved with the project */
    volatile float amount; volatile LONG bypass;
    double sr; int offline, active;
    Steinberg_Vst_SpeakerArrangement arr;
    Data *volatile data; Data *all;
    ViTrack *trk; ViFft fft;
    volatile LONG reset_req, forget_req, pend_flag; int64_t pend_offs[VI_MAXOFF]; int pend_n;
    HANDLE search_thread, search_evt, job_thread; volatile LONG quit;
    Steinberg_Vst_IComponentHandler *handler;
} Plug;
#define FROM_PROC(x) ((Plug *)((char *)(x) - offsetof(Plug, proc)))
#define FROM_CTRL(x) ((Plug *)((char *)(x) - offsetof(Plug, ctrl)))

static void set_status(Plug *p, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    EnterCriticalSection(&p->cs); vsnprintf(p->status, sizeof p->status, fmt, ap); LeaveCriticalSection(&p->cs);
    va_end(ap);
}

static DWORD WINAPI search_main(LPVOID arg) {
    Plug *p = (Plug *)arg;
    while (!p->quit) {
        WaitForSingleObject(p->search_evt, 500);
        if (p->quit) break;
        if (InterlockedCompareExchange(&p->trk->sreq, 2, 1) == 1) {
            Data *d = p->data;
            p->trk->s_ref = d ? vi_search(&d->d, &p->fft, p->trk->sbuf, &p->trk->s_score) : -1;
            InterlockedExchange(&p->trk->sreq, 3);
        }
    }
    return 0;
}

/* Ask the engine for the cleaned sound of p->path and load it. only_ready: do not start cleaning, just pick up what exists. */
typedef struct { Plug *p; int only_ready; } JobArg;
static DWORD WINAPI job_main(LPVOID arg) {
    JobArg *ja = (JobArg *)arg; Plug *p = ja->p; int only_ready = ja->only_ready; free(ja);
    char path[1040], enc[3200], url[3400], state[32], key[64] = "", dir[900] = "", *body = NULL; int mode, st; double sr;
    EnterCriticalSection(&p->cs); strcpy(path, p->path); mode = p->mode; sr = p->sr > 0 ? p->sr : 48000; LeaveCriticalSection(&p->cs);
    if (!path[0]) goto done;
    url_encode(path, enc, sizeof enc);
    set_status(p, only_ready ? "" : "Starting...");
    Data *nd = NULL;
    if (only_ready) {                               /* a project being opened: the cleaned sound is usually still where it was left */
        char cdir[900]; int ok;
        EnterCriticalSection(&p->cs); ok = p->cache_dir[0] && p->cache_mode == mode && p->cache_sr == (int)(sr + 0.5); strcpy(cdir, p->cache_dir); LeaveCriticalSection(&p->cs);
        if (ok && (nd = data_open(cdir)) != NULL) strcpy(dir, cdir);
    }
    for (int tries = 0; tries < 2000 && !p->quit && !dir[0]; tries++) {
        snprintf(url, sizeof url, "/clean?path=%s&mode=%s&sr=%d%s", enc, MODE[mode % 3], (int)(sr + 0.5), only_ready ? "&only_if_ready=1" : "");
        if (request(url, &st, state, &body, 20, &p->quit) != 0) { set_status(p, "The Voice Isolator engine is not answering. Run \"Install Resolve effects\" again."); goto done; }
        if (st == 404) { free(body); set_status(p, "That file was not found. Check the file name above."); goto done; }
        if (!strcmp(state, "done")) { snprintf(dir, sizeof dir, "%s", body); free(body); break; }
        if (!strcmp(state, "none")) { free(body); set_status(p, "This file has not been cleaned yet. Press \"Clean this file\"."); goto done; }
        if (!strcmp(state, "busy")) { free(body); set_status(p, "Waiting for another file to finish cleaning..."); Sleep(1000); continue; }
        if (strcmp(state, "running")) { free(body); set_status(p, "The Voice Isolator engine gave an answer that was not understood."); goto done; }
        snprintf(key, sizeof key, "%.40s", body); free(body);
        for (;;) {                                  /* watch this file's progress */
            if (p->quit) goto done;
            Sleep(400);
            snprintf(url, sizeof url, "/job?key=%s", key);
            if (http(url, &st, state, &body, 20) != 0) { set_status(p, "The Voice Isolator engine stopped answering."); goto done; }
            if (!strcmp(state, "done")) { snprintf(dir, sizeof dir, "%s", body); free(body); break; }
            if (!strcmp(state, "error")) { set_status(p, "%s", body[0] ? body : "The file could not be cleaned."); free(body); goto done; }
            if (!strcmp(state, "none")) { free(body); break; }      /* the engine moved on: ask again */
            set_status(p, "Cleaning the file... %d%%", atoi(body)); free(body);
        }
    }
    if (nd && p->quit) { data_close(nd); nd = NULL; dir[0] = 0; }
    if (dir[0] && !p->quit) {
        if (!nd) nd = data_open(dir);
        if (!nd) { set_status(p, "The cleaned sound could not be opened. Press \"Clean this file\" again."); goto done; }
        EnterCriticalSection(&p->cs);
        int newfile = strcmp(p->have_path, path) != 0;
        if (strcmp(p->cache_dir, dir)) { snprintf(p->cache_dir, sizeof p->cache_dir, "%s", dir); p->cache_mode = mode; p->cache_sr = (int)(sr + 0.5); InterlockedExchange(&p->dirty_req, 1); }
        nd->next = p->all; p->all = nd;
        strcpy(p->have_path, path); p->have_mode = mode; p->have_sr = sr; p->status[0] = 0;
        LeaveCriticalSection(&p->cs);
        InterlockedExchangePointer((PVOID volatile *)&p->data, nd);
        if (newfile && !only_ready) InterlockedExchange(&p->forget_req, 1);
        InterlockedExchange(&p->reset_req, 1);
    }
done:
    EnterCriticalSection(&p->cs); p->job_running = 0; LeaveCriticalSection(&p->cs);
    return 0;
}
static void start_job(Plug *p, int only_ready) {
    EnterCriticalSection(&p->cs);
    int busy = p->job_running; if (!busy) p->job_running = 1;
    LeaveCriticalSection(&p->cs);
    if (busy) return;
    if (p->job_thread) { WaitForSingleObject(p->job_thread, 2000); CloseHandle(p->job_thread); p->job_thread = NULL; }
    JobArg *ja = (JobArg *)malloc(sizeof *ja); ja->p = p; ja->only_ready = only_ready;
    p->job_thread = CreateThread(NULL, 0, job_main, ja, 0, NULL);
    if (!p->job_thread) { free(ja); EnterCriticalSection(&p->cs); p->job_running = 0; LeaveCriticalSection(&p->cs); }
}
/* after a project is opened or the sample rate changes: pick the cleaned sound up again if it is there */
static void want_data(Plug *p) {
    EnterCriticalSection(&p->cs);
    int need = p->path[0] && p->sr > 0 && (!p->data || strcmp(p->have_path, p->path) || p->have_mode != p->mode || p->have_sr != p->sr);
    LeaveCriticalSection(&p->cs);
    if (need) start_job(p, 1);
}

static void plug_free(Plug *p) {
    p->quit = 1;
    if (p->search_evt) SetEvent(p->search_evt);
    if (p->search_thread) { WaitForSingleObject(p->search_thread, 5000); CloseHandle(p->search_thread); }
    if (p->job_thread) { WaitForSingleObject(p->job_thread, 30000); CloseHandle(p->job_thread); }
    if (p->search_evt) CloseHandle(p->search_evt);
    if (p->handler) p->handler->lpVtbl->release(p->handler);
    for (Data *d = p->all; d;) { Data *n = d->next; data_close(d); d = n; }
    vi_fft_free(&p->fft); free(p->trk);
    DeleteCriticalSection(&p->cs);
    free(p); InterlockedDecrement(&gObjects);
}

/* --- FUnknown, shared by the three faces of the object */
static tres plug_query(Plug *p, const Steinberg_TUID iid, void **obj) {
    if (!obj) return Steinberg_kInvalidArgument;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPluginBase_iid) || same(iid, Steinberg_Vst_IComponent_iid)) *obj = &p->comp;
    else if (same(iid, Steinberg_Vst_IAudioProcessor_iid)) *obj = &p->proc;
    else if (same(iid, Steinberg_Vst_IEditController_iid)) *obj = &p->ctrl;
    else { *obj = NULL; return Steinberg_kNoInterface; }
    InterlockedIncrement(&p->refs); return OK;
}
static Steinberg_uint32 plug_add(Plug *p) { return (Steinberg_uint32)InterlockedIncrement(&p->refs); }
static Steinberg_uint32 plug_rel(Plug *p) { LONG r = InterlockedDecrement(&p->refs); if (r == 0) plug_free(p); return (Steinberg_uint32)r; }

static tres CC c_query(void *s, const Steinberg_TUID iid, void **o) { return plug_query((Plug *)s, iid, o); }
static Steinberg_uint32 CC c_add(void *s) { return plug_add((Plug *)s); }
static Steinberg_uint32 CC c_rel(void *s) { return plug_rel((Plug *)s); }
static tres CC a_query(void *s, const Steinberg_TUID iid, void **o) { return plug_query(FROM_PROC(s), iid, o); }
static Steinberg_uint32 CC a_add(void *s) { return plug_add(FROM_PROC(s)); }
static Steinberg_uint32 CC a_rel(void *s) { return plug_rel(FROM_PROC(s)); }
static tres CC e_query(void *s, const Steinberg_TUID iid, void **o) { return plug_query(FROM_CTRL(s), iid, o); }
static Steinberg_uint32 CC e_add(void *s) { return plug_add(FROM_CTRL(s)); }
static Steinberg_uint32 CC e_rel(void *s) { return plug_rel(FROM_CTRL(s)); }

/* --- IComponent */
static tres plug_init(Plug *p) {
    if (p->inited++) return OK;
    if (!p->trk) { p->trk = (ViTrack *)calloc(1, sizeof(ViTrack)); if (!p->trk) return Steinberg_kOutOfMemory; vi_track_reset(p->trk); }
    if (!p->fft.re && !vi_fft_init(&p->fft)) return Steinberg_kOutOfMemory;
    if (!p->search_evt) p->search_evt = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!p->search_thread) p->search_thread = CreateThread(NULL, 0, search_main, p, 0, NULL);
    return OK;
}
static tres CC c_initialize(void *s, struct Steinberg_FUnknown *ctx) { (void)ctx; return plug_init((Plug *)s); }
static tres CC c_terminate(void *s) { Plug *p = (Plug *)s; if (p->inited > 0) p->inited--; return OK; }
static tres CC c_ctrlClass(void *s, Steinberg_TUID cid) { (void)s; (void)cid; return Steinberg_kNotImplemented; }    /* the controller is this same object */
static tres CC c_ioMode(void *s, Steinberg_Vst_IoMode m) { (void)s; (void)m; return OK; }
static Steinberg_int32 CC c_busCount(void *s, Steinberg_Vst_MediaType t, Steinberg_Vst_BusDirection d) { (void)s; (void)d; return t == Steinberg_Vst_MediaTypes_kAudio ? 1 : 0; }
static int chans(Steinberg_Vst_SpeakerArrangement a) { return a == Steinberg_Vst_SpeakerArr_kMono ? 1 : 2; }
static tres CC c_busInfo(void *s, Steinberg_Vst_MediaType t, Steinberg_Vst_BusDirection d, Steinberg_int32 i, struct Steinberg_Vst_BusInfo *b) {
    Plug *p = (Plug *)s;
    if (t != Steinberg_Vst_MediaTypes_kAudio || i != 0 || !b) return Steinberg_kInvalidArgument;
    memset(b, 0, sizeof *b);
    b->mediaType = t; b->direction = d; b->channelCount = chans(p->arr); b->busType = Steinberg_Vst_BusTypes_kMain; b->flags = Steinberg_Vst_BusInfo_BusFlags_kDefaultActive;
    str16(b->name, d == Steinberg_Vst_BusDirections_kInput ? "Input" : "Output", 128);
    return OK;
}
static tres CC c_routing(void *s, struct Steinberg_Vst_RoutingInfo *a, struct Steinberg_Vst_RoutingInfo *b) { (void)s; (void)a; (void)b; return Steinberg_kNotImplemented; }
static tres CC c_activateBus(void *s, Steinberg_Vst_MediaType t, Steinberg_Vst_BusDirection d, Steinberg_int32 i, Steinberg_TBool on) { (void)s; (void)d; (void)on; return t == Steinberg_Vst_MediaTypes_kAudio && i == 0 ? OK : Steinberg_kInvalidArgument; }
static tres CC c_setActive(void *s, Steinberg_TBool on) {
    Plug *p = (Plug *)s; p->active = on;
    if (on) { InterlockedExchange(&p->reset_req, 1); want_data(p); }
    return OK;
}

/* the saved state: a few lines of text */
static tres CC c_getState(void *s, struct Steinberg_IBStream *st) {
    Plug *p = (Plug *)s; char buf[3400]; int n; Steinberg_int32 w = 0;
    if (!st) return Steinberg_kInvalidArgument;
    EnterCriticalSection(&p->cs);
    n = snprintf(buf, sizeof buf, "VOICEISO1\npath=%s\nmode=%d\namount=%.4f\nbypass=%d\ncache=%d|%d|%s\noffs=", p->path, p->mode, (double)p->amount, (int)p->bypass, p->cache_sr, p->cache_mode, p->cache_dir);
    LeaveCriticalSection(&p->cs);
    if (p->trk) for (int i = 0; i < p->trk->noffs && i < VI_MAXOFF && n < (int)sizeof buf - 40; i++) n += snprintf(buf + n, sizeof buf - (size_t)n, "%lld,", (long long)p->trk->offs[i]);
    n += snprintf(buf + n, sizeof buf - (size_t)n, "\n");
    return st->lpVtbl->write(st, buf, n, &w) == OK ? OK : NO;
}
static tres CC c_setState(void *s, struct Steinberg_IBStream *st) {
    Plug *p = (Plug *)s; char buf[3401]; Steinberg_int32 got = 0, total = 0;
    if (!st) return Steinberg_kInvalidArgument;
    while (total < 3400 && st->lpVtbl->read(st, buf + total, 3400 - total, &got) == OK && got > 0) total += got;
    buf[total] = 0;
    if (strncmp(buf, "VOICEISO1\n", 10)) return NO;
    char *q, *e;
    EnterCriticalSection(&p->cs);
    if ((q = strstr(buf, "\npath=")) && (e = strchr(q + 6, '\n'))) { size_t l = (size_t)(e - q - 6); if (l < sizeof p->path) { memcpy(p->path, q + 6, l); p->path[l] = 0; } }
    if ((q = strstr(buf, "\nmode="))) { p->mode = atoi(q + 6); if (p->mode < 0 || p->mode > 2) p->mode = 0; }
    if ((q = strstr(buf, "\namount="))) { double a = atof(q + 8); p->amount = (float)(a < 0 ? 0 : a > 1 ? 1 : a); }
    if ((q = strstr(buf, "\nbypass="))) p->bypass = atoi(q + 8) != 0;
    if ((q = strstr(buf, "\ncache=")) && (e = strchr(q + 7, '\n'))) {
        int a = 0, b = 0, used = 0;
        if (sscanf(q + 7, "%d|%d|%n", &a, &b, &used) >= 2 && used > 0) { size_t l = (size_t)(e - (q + 7 + used)); if (l < sizeof p->cache_dir) { memcpy(p->cache_dir, q + 7 + used, l); p->cache_dir[l] = 0; p->cache_sr = a; p->cache_mode = b; } }
    }
    LeaveCriticalSection(&p->cs);
    if ((q = strstr(buf, "\noffs="))) {
        int n = 0; q += 6;
        while (n < VI_MAXOFF && (*q == '-' || (*q >= '0' && *q <= '9'))) { p->pend_offs[n++] = _strtoi64(q, &q, 10); if (*q == ',') q++; }
        p->pend_n = n; InterlockedExchange(&p->pend_flag, 1); InterlockedExchange(&p->reset_req, 1);
    }
    want_data(p);
    return OK;
}
static Steinberg_Vst_IComponentVtbl VT_COMP = {c_query, c_add, c_rel, c_initialize, c_terminate, c_ctrlClass, c_ioMode, c_busCount, c_busInfo, c_routing, c_activateBus, c_setActive, c_setState, c_getState};

/* --- IAudioProcessor */
static tres CC a_setArr(void *s, Steinberg_Vst_SpeakerArrangement *in, Steinberg_int32 ni, Steinberg_Vst_SpeakerArrangement *out, Steinberg_int32 no) {
    Plug *p = FROM_PROC(s);
    if (ni != 1 || no != 1 || !in || !out || in[0] != out[0]) return NO;
    if (in[0] != Steinberg_Vst_SpeakerArr_kMono && in[0] != Steinberg_Vst_SpeakerArr_kStereo) return NO;
    p->arr = in[0]; return OK;
}
static tres CC a_getArr(void *s, Steinberg_Vst_BusDirection d, Steinberg_int32 i, Steinberg_Vst_SpeakerArrangement *arr) { (void)d; if (i != 0 || !arr) return Steinberg_kInvalidArgument; *arr = FROM_PROC(s)->arr; return OK; }
static tres CC a_canSize(void *s, Steinberg_int32 size) { (void)s; return size == Steinberg_Vst_SymbolicSampleSizes_kSample32 ? OK : NO; }
static Steinberg_uint32 CC a_latency(void *s) { (void)s; return 0; }
static tres CC a_setup(void *s, struct Steinberg_Vst_ProcessSetup *su) {
    Plug *p = FROM_PROC(s);
    if (!su || su->symbolicSampleSize != Steinberg_Vst_SymbolicSampleSizes_kSample32) return NO;
    p->offline = su->processMode == Steinberg_Vst_ProcessModes_kOffline;
    EnterCriticalSection(&p->cs); p->sr = su->sampleRate; LeaveCriticalSection(&p->cs);
    want_data(p);
    return OK;
}
static tres CC a_setProcessing(void *s, Steinberg_TBool on) { (void)s; (void)on; return OK; }
static tres CC a_process(void *s, struct Steinberg_Vst_ProcessData *d) {
    Plug *p = FROM_PROC(s);
    if (!d) return Steinberg_kInvalidArgument;
    if (d->inputParameterChanges) {
        struct Steinberg_Vst_IParameterChanges *pc = d->inputParameterChanges; Steinberg_int32 n = pc->lpVtbl->getParameterCount(pc);
        for (Steinberg_int32 i = 0; i < n; i++) {
            struct Steinberg_Vst_IParamValueQueue *q = pc->lpVtbl->getParameterData(pc, i); Steinberg_int32 off; Steinberg_Vst_ParamValue v;
            if (!q) continue;
            Steinberg_int32 pts = q->lpVtbl->getPointCount(q);
            if (pts < 1 || q->lpVtbl->getPoint(q, pts - 1, &off, &v) != OK) continue;
            Steinberg_Vst_ParamID id = q->lpVtbl->getParameterId(q);
            if (id == P_AMOUNT) p->amount = (float)(v < 0 ? 0 : v > 1 ? 1 : v);
            else if (id == P_BYPASS) InterlockedExchange(&p->bypass, v >= 0.5);
        }
    }
    if (d->numSamples <= 0 || d->numOutputs < 1 || !d->outputs || !p->trk) return OK;
    if (d->symbolicSampleSize != Steinberg_Vst_SymbolicSampleSizes_kSample32) return NO;
    ViTrack *t = p->trk;
    if (InterlockedExchange(&p->reset_req, 0)) vi_track_reset(t);
    if (InterlockedExchange(&p->forget_req, 0)) { t->noffs = 0; t->first = 0; }
    if (InterlockedExchange(&p->pend_flag, 0)) { memcpy(t->offs, p->pend_offs, sizeof t->offs); t->noffs = p->pend_n; t->first = 1; }
    struct Steinberg_Vst_AudioBusBuffers *ob = &d->outputs[0], *ib = d->numInputs > 0 && d->inputs ? &d->inputs[0] : NULL;
    float **in = ib ? ib->Steinberg_Vst_AudioBusBuffers_channelBuffers32 : NULL, **out = ob->Steinberg_Vst_AudioBusBuffers_channelBuffers32;
    int nin = ib && in ? ib->numChannels : 0, nout = ob->numChannels;
    if (!out || nout < 1) return OK;
    if (nin > 2) nin = 2;
    Data *dat = p->data;
    int have_pts = d->processContext != NULL; int64_t pts = have_pts ? d->processContext->projectTimeSamples : 0;
    int offline = p->offline || d->processMode == Steinberg_Vst_ProcessModes_kOffline;
    float amount = p->bypass ? 0.0f : p->amount;
    if (vi_process(t, dat ? &dat->d : NULL, &p->fft, in, out, nin, nout, d->numSamples, have_pts, pts, amount, offline)) SetEvent(p->search_evt);
    ob->silenceFlags = 0;
    return OK;
}
static Steinberg_uint32 CC a_tail(void *s) { (void)s; return 0; }
static Steinberg_Vst_IAudioProcessorVtbl VT_PROC = {a_query, a_add, a_rel, a_setArr, a_getArr, a_canSize, a_latency, a_setup, a_setProcessing, a_process, a_tail};

/* --- IEditController */
static struct Steinberg_IPlugView *view_new(Plug *p);
static tres CC e_initialize(void *s, struct Steinberg_FUnknown *ctx) { (void)ctx; return plug_init(FROM_CTRL(s)); }
static tres CC e_terminate(void *s) { Plug *p = FROM_CTRL(s); if (p->inited > 0) p->inited--; return OK; }
static tres CC e_setCompState(void *s, struct Steinberg_IBStream *st) { (void)s; (void)st; return OK; }
static tres CC e_setState(void *s, struct Steinberg_IBStream *st) { (void)s; (void)st; return OK; }
static tres CC e_getState(void *s, struct Steinberg_IBStream *st) { (void)s; (void)st; return OK; }
static Steinberg_int32 CC e_paramCount(void *s) { (void)s; return 2; }
static tres CC e_paramInfo(void *s, Steinberg_int32 i, struct Steinberg_Vst_ParameterInfo *info) {
    (void)s; if (!info || i < 0 || i > 1) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info); info->id = (Steinberg_Vst_ParamID)i; info->unitId = Steinberg_Vst_kRootUnitId;
    if (i == P_AMOUNT) { str16(info->title, "Amount", 128); str16(info->shortTitle, "Amount", 128); str16(info->units, "%", 128); info->defaultNormalizedValue = 1.0; info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate; }
    else { str16(info->title, "Bypass", 128); str16(info->shortTitle, "Bypass", 128); info->stepCount = 1; info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate | Steinberg_Vst_ParameterInfo_ParameterFlags_kIsBypass; }
    return OK;
}
static tres CC e_strByValue(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v, Steinberg_Vst_String128 str) {
    char b[32]; (void)s;
    if (id == P_AMOUNT) snprintf(b, sizeof b, "%d", (int)(v * 100 + 0.5)); else if (id == P_BYPASS) snprintf(b, sizeof b, "%s", v >= 0.5 ? "On" : "Off"); else return Steinberg_kInvalidArgument;
    str16(str, b, 128); return OK;
}
static tres CC e_valueByStr(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_TChar *str, Steinberg_Vst_ParamValue *v) {
    char b[32]; int i = 0; (void)s;
    if (!str || !v) return Steinberg_kInvalidArgument;
    for (; i < 31 && str[i]; i++) b[i] = (char)str[i];
    b[i] = 0;
    if (id == P_AMOUNT) { double x = atof(b) / 100.0; *v = x < 0 ? 0 : x > 1 ? 1 : x; return OK; }
    if (id == P_BYPASS) { *v = (b[0] == 'O' || b[0] == 'o') && (b[1] == 'n' || b[1] == 'N') ? 1 : atof(b) >= 0.5; return OK; }
    return Steinberg_kInvalidArgument;
}
static Steinberg_Vst_ParamValue CC e_toPlain(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) { (void)s; return id == P_AMOUNT ? v * 100.0 : v; }
static Steinberg_Vst_ParamValue CC e_toNorm(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) { (void)s; return id == P_AMOUNT ? v / 100.0 : v; }
static Steinberg_Vst_ParamValue CC e_getParam(void *s, Steinberg_Vst_ParamID id) { Plug *p = FROM_CTRL(s); return id == P_AMOUNT ? (double)p->amount : id == P_BYPASS ? (double)(p->bypass != 0) : 0.0; }
static tres CC e_setParam(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) {
    Plug *p = FROM_CTRL(s);
    if (id == P_AMOUNT) p->amount = (float)(v < 0 ? 0 : v > 1 ? 1 : v); else if (id == P_BYPASS) InterlockedExchange(&p->bypass, v >= 0.5); else return Steinberg_kInvalidArgument;
    return OK;
}
static tres CC e_setHandler(void *s, struct Steinberg_Vst_IComponentHandler *h) {
    Plug *p = FROM_CTRL(s);
    if (p->handler == h) return OK;
    if (p->handler) p->handler->lpVtbl->release(p->handler);
    p->handler = h; if (h) h->lpVtbl->addRef(h);
    return OK;
}
static struct Steinberg_IPlugView *CC e_createView(void *s, Steinberg_FIDString name) { if (!name || strcmp(name, "editor")) return NULL; return view_new(FROM_CTRL(s)); }
static Steinberg_Vst_IEditControllerVtbl VT_CTRL = {e_query, e_add, e_rel, e_initialize, e_terminate, e_setCompState, e_setState, e_getState, e_paramCount, e_paramInfo, e_strByValue, e_valueByStr, e_toPlain, e_toNorm, e_getParam, e_setParam, e_setHandler, e_createView};

static void mark_dirty(Plug *p) {
    struct Steinberg_Vst_IComponentHandler2 *h2 = NULL;
    if (p->handler && p->handler->lpVtbl->queryInterface(p->handler, Steinberg_Vst_IComponentHandler2_iid, (void **)&h2) == OK && h2) { h2->lpVtbl->setDirty(h2, 1); h2->lpVtbl->release(h2); }
}

/* ------------------------------------------------------------------ the little window */

enum { ID_EDIT = 101, ID_BROWSE, ID_MODE, ID_CLEAN, ID_STATUS, ID_SLIDER, ID_PCT };
#define VIEW_W 540
#define VIEW_H 292
typedef struct View { Steinberg_IPlugViewVtbl *vt; volatile LONG refs; Plug *p; HWND hwnd; HFONT font, bold; int dpi; char shown[300]; int shown_amount; } View;
static int S(View *v, int x) { return MulDiv(x, v->dpi, 96); }

static void view_refresh(View *v) {
    Plug *p = v->p; char text[300]; int running;
    EnterCriticalSection(&p->cs);
    running = p->job_running; snprintf(text, sizeof text, "%s", p->status);
    LeaveCriticalSection(&p->cs);
    if (!text[0]) {
        if (!p->data) snprintf(text, sizeof text, "Choose the clip's video or sound file, then press \"Clean this file\".");
        else if (p->trk && p->trk->locked && !p->trk->tentative) snprintf(text, sizeof text, "Playing the cleaned voice.");
        else snprintf(text, sizeof text, "Cleaned and ready. Press play.\nThe first time, the first second may be the original sound while it finds its place.");
    }
    if (strcmp(text, v->shown)) { wchar_t w[300]; strcpy(v->shown, text); u8w(text, w, 300); SetDlgItemTextW(v->hwnd, ID_STATUS, w); }
    EnableWindow(GetDlgItem(v->hwnd, ID_CLEAN), !running);
    int a = (int)(p->amount * 100 + 0.5);
    if (a != v->shown_amount) { wchar_t w[16]; v->shown_amount = a; SendDlgItemMessageW(v->hwnd, ID_SLIDER, TBM_SETPOS, TRUE, a); swprintf(w, 16, L"%d%%", a); SetDlgItemTextW(v->hwnd, ID_PCT, w); }
    if (p->trk && p->trk->offs_changed) { p->trk->offs_changed = 0; mark_dirty(p); }
    if (InterlockedExchange(&p->dirty_req, 0)) mark_dirty(p);
}
static HWND mk(View *v, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(v, x), S(v, y), S(v, w), S(v, h), v->hwnd, (HMENU)(INT_PTR)id, gInst, NULL);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}
static LRESULT CALLBACK view_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    View *v = (View *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) { SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams); return DefWindowProcW(h, msg, wp, lp); }
    if (!v) return DefWindowProcW(h, msg, wp, lp);
    Plug *p = v->p;
    switch (msg) {
    case WM_TIMER: view_refresh(v); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_BROWSE && HIWORD(wp) == BN_CLICKED) {
            wchar_t file[1040] = L""; OPENFILENAMEW o; memset(&o, 0, sizeof o);
            o.lStructSize = sizeof o; o.hwndOwner = h; o.lpstrFile = file; o.nMaxFile = 1040;
            o.lpstrFilter = L"Video and sound files\0*.mp4;*.mov;*.mkv;*.avi;*.webm;*.m4v;*.ts;*.flv;*.mxf;*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg\0All files\0*.*\0";
            o.lpstrTitle = L"Choose the clip's video or sound file"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&o)) SetDlgItemTextW(h, ID_EDIT, file);
            return 0;
        }
        if (LOWORD(wp) == ID_CLEAN && HIWORD(wp) == BN_CLICKED) {
            wchar_t w[1040]; char u[1040]; GetDlgItemTextW(h, ID_EDIT, w, 1040);
            wchar_t *a = w; while (*a == L' ' || *a == L'"') a++;
            size_t l = wcslen(a); while (l && (a[l - 1] == L' ' || a[l - 1] == L'"')) a[--l] = 0;
            wu8(a, u, sizeof u);
            if (!u[0]) { set_status(p, "Choose the clip's video or sound file first."); return 0; }
            int mode = (int)SendDlgItemMessageW(h, ID_MODE, CB_GETCURSEL, 0, 0); if (mode < 0 || mode > 2) mode = 0;
            EnterCriticalSection(&p->cs); strcpy(p->path, u); p->mode = mode; LeaveCriticalSection(&p->cs);
            start_job(p, 0); mark_dirty(p); view_refresh(v);
            return 0;
        }
        return 0;
    case WM_HSCROLL:
        if ((HWND)lp == GetDlgItem(h, ID_SLIDER)) {
            int pos = (int)SendMessageW((HWND)lp, TBM_GETPOS, 0, 0); double val = pos / 100.0; int code = LOWORD(wp);
            p->amount = (float)val;
            if (p->handler) {
                p->handler->lpVtbl->beginEdit(p->handler, P_AMOUNT); p->handler->lpVtbl->performEdit(p->handler, P_AMOUNT, val); p->handler->lpVtbl->endEdit(p->handler, P_AMOUNT);
            }
            (void)code; view_refresh(v);
        }
        return 0;
    case WM_CTLCOLORSTATIC: { HDC dc = (HDC)wp; SetBkMode(dc, TRANSPARENT); SetTextColor(dc, GetSysColor(COLOR_BTNTEXT)); return (LRESULT)GetSysColorBrush(COLOR_BTNFACE); }
    case WM_DESTROY: KillTimer(h, 1); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static tres CC v_query(void *s, const Steinberg_TUID iid, void **o) {
    View *v = (View *)s;
    if (!o) return Steinberg_kInvalidArgument;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPlugView_iid)) { *o = v; InterlockedIncrement(&v->refs); return OK; }
    *o = NULL; return Steinberg_kNoInterface;
}
static Steinberg_uint32 CC v_add(void *s) { return (Steinberg_uint32)InterlockedIncrement(&((View *)s)->refs); }
static tres CC v_removed(void *s);
static Steinberg_uint32 CC v_rel(void *s) {
    View *v = (View *)s; LONG r = InterlockedDecrement(&v->refs);
    if (r == 0) { v_removed(v); plug_rel(v->p); free(v); InterlockedDecrement(&gObjects); }
    return (Steinberg_uint32)r;
}
static tres CC v_supported(void *s, Steinberg_FIDString type) { (void)s; return type && !strcmp(type, "HWND") ? OK : NO; }
static tres CC v_attached(void *s, void *parent, Steinberg_FIDString type) {
    View *v = (View *)s; Plug *p = v->p; static volatile LONG reg;
    if (!parent || !type || strcmp(type, "HWND")) return NO;
    if (v->hwnd) return OK;
    if (InterlockedCompareExchange(&reg, 1, 0) == 0) {
        INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES}; InitCommonControlsEx(&ic);
        WNDCLASSW wc; memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = view_proc; wc.hInstance = gInst; wc.lpszClassName = L"PopsKYAVoiceIsolatorView"; wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE); wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        RegisterClassW(&wc);
    }
    v->dpi = 96;
    { UINT (WINAPI *dpiFor)(HWND) = (UINT (WINAPI *)(HWND))(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"); if (dpiFor) { UINT d = dpiFor((HWND)parent); if (d >= 96 && d <= 480) v->dpi = (int)d; } }
    v->hwnd = CreateWindowExW(0, L"PopsKYAVoiceIsolatorView", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, S(v, VIEW_W), S(v, VIEW_H), (HWND)parent, NULL, gInst, v);
    if (!v->hwnd) return NO;
    v->font = CreateFontW(-S(v, 14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    v->bold = CreateFontW(-S(v, 19), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    mk(v, L"STATIC", L"Voice Isolator", 0, 16, 12, 300, 26, 0, v->bold);
    mk(v, L"STATIC", L"The clip's video or sound file:", 0, 16, 48, 400, 18, 0, v->font);
    wchar_t w[1040]; EnterCriticalSection(&p->cs); u8w(p->path, w, 1040); int mode = p->mode; LeaveCriticalSection(&p->cs);
    HWND e = mk(v, L"EDIT", w, WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 16, 68, 410, 24, ID_EDIT, v->font);
    SendMessageW(e, EM_SETLIMITTEXT, 1030, 0);
    mk(v, L"BUTTON", L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, 434, 67, 90, 26, ID_BROWSE, v->font);
    HWND c = mk(v, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 16, 102, 320, 200, ID_MODE, v->font);
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Remove music, game sound and noise");
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Remove music and game sound only");
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"Remove background noise only");
    SendMessageW(c, CB_SETCURSEL, (WPARAM)mode, 0);
    mk(v, L"BUTTON", L"Clean this file", BS_PUSHBUTTON | WS_TABSTOP, 346, 100, 178, 30, ID_CLEAN, v->font);
    mk(v, L"STATIC", L"", 0, 16, 144, 508, 58, ID_STATUS, v->font);
    mk(v, L"STATIC", L"How much to clean (100% = voice only):", 0, 16, 212, 400, 18, 0, v->font);
    HWND t = mk(v, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, 10, 234, 450, 30, ID_SLIDER, v->font);
    SendMessageW(t, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100)); SendMessageW(t, TBM_SETPAGESIZE, 0, 10);
    mk(v, L"STATIC", L"", 0, 468, 238, 56, 20, ID_PCT, v->font);
    v->shown[0] = 1; v->shown[1] = 0; v->shown_amount = -1;
    view_refresh(v);
    SetTimer(v->hwnd, 1, 250, NULL);
    return OK;
}
static tres CC v_removed(void *s) {
    View *v = (View *)s;
    if (v->hwnd) { DestroyWindow(v->hwnd); v->hwnd = NULL; }
    if (v->font) { DeleteObject(v->font); v->font = NULL; }
    if (v->bold) { DeleteObject(v->bold); v->bold = NULL; }
    return OK;
}
static tres CC v_wheel(void *s, float d) { (void)s; (void)d; return NO; }
static tres CC v_key(void *s, Steinberg_char16 k, Steinberg_int16 c, Steinberg_int16 m) { (void)s; (void)k; (void)c; (void)m; return NO; }
static tres CC v_getSize(void *s, struct Steinberg_ViewRect *r) { View *v = (View *)s; if (!r) return Steinberg_kInvalidArgument; if (!v->dpi) v->dpi = 96; r->left = r->top = 0; r->right = S(v, VIEW_W); r->bottom = S(v, VIEW_H); return OK; }
static tres CC v_onSize(void *s, struct Steinberg_ViewRect *r) { (void)s; (void)r; return OK; }
static tres CC v_focus(void *s, Steinberg_TBool on) { (void)s; (void)on; return OK; }
static tres CC v_setFrame(void *s, struct Steinberg_IPlugFrame *f) { (void)s; (void)f; return OK; }
static tres CC v_canResize(void *s) { (void)s; return NO; }
static tres CC v_checkSize(void *s, struct Steinberg_ViewRect *r) { return v_getSize(s, r); }
static Steinberg_IPlugViewVtbl VT_VIEW = {v_query, v_add, v_rel, v_supported, v_attached, v_removed, v_wheel, v_key, v_key, v_getSize, v_onSize, v_focus, v_setFrame, v_canResize, v_checkSize};
static struct Steinberg_IPlugView *view_new(Plug *p) {
    View *v = (View *)calloc(1, sizeof *v); if (!v) return NULL;
    v->vt = &VT_VIEW; v->refs = 1; v->p = p; v->dpi = 96; plug_add(p); InterlockedIncrement(&gObjects);
    return (struct Steinberg_IPlugView *)v;
}

/* ------------------------------------------------------------------ the factory */

static const Steinberg_TUID CID = SMTG_INLINE_UID(0x5A8C1F27, 0x3B6E4D90, 0x9C41E7A2, 0x6F03B8D5);

static tres CC f_query(void *s, const Steinberg_TUID iid, void **o) {
    if (!o) return Steinberg_kInvalidArgument;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPluginFactory_iid) || same(iid, Steinberg_IPluginFactory2_iid)) { *o = s; return OK; }
    *o = NULL; return Steinberg_kNoInterface;
}
static Steinberg_uint32 CC f_add(void *s) { (void)s; return 2; }
static Steinberg_uint32 CC f_rel(void *s) { (void)s; return 1; }
static tres CC f_info(void *s, struct Steinberg_PFactoryInfo *i) {
    (void)s; if (!i) return Steinberg_kInvalidArgument;
    memset(i, 0, sizeof *i); strcpy(i->vendor, "PopsKYA"); strcpy(i->url, "https://github.com/PopsKYA"); i->flags = Steinberg_PFactoryInfo_FactoryFlags_kUnicode;
    return OK;
}
static Steinberg_int32 CC f_count(void *s) { (void)s; return 1; }
static tres CC f_class(void *s, Steinberg_int32 idx, struct Steinberg_PClassInfo *i) {
    (void)s; if (idx != 0 || !i) return Steinberg_kInvalidArgument;
    memset(i, 0, sizeof *i); memcpy(i->cid, CID, 16); i->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
    strcpy(i->category, "Audio Module Class"); strcpy(i->name, "Voice Isolator");
    return OK;
}
static tres CC f_create(void *s, Steinberg_FIDString cid, Steinberg_FIDString iid, void **obj) {
    (void)s; if (!cid || !iid || !obj) return Steinberg_kInvalidArgument;
    *obj = NULL;
    if (!same(cid, CID)) return Steinberg_kNoInterface;
    Plug *p = (Plug *)calloc(1, sizeof *p); if (!p) return Steinberg_kOutOfMemory;
    p->comp = &VT_COMP; p->proc = &VT_PROC; p->ctrl = &VT_CTRL; p->refs = 1; p->amount = 1.0f; p->arr = Steinberg_Vst_SpeakerArr_kStereo; p->sr = 48000;
    InitializeCriticalSection(&p->cs); InterlockedIncrement(&gObjects);
    tres r = plug_query(p, iid, obj);
    plug_rel(p);
    return r;
}
static tres CC f_class2(void *s, Steinberg_int32 idx, struct Steinberg_PClassInfo2 *i) {
    (void)s; if (idx != 0 || !i) return Steinberg_kInvalidArgument;
    memset(i, 0, sizeof *i); memcpy(i->cid, CID, 16); i->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
    strcpy(i->category, "Audio Module Class"); strcpy(i->name, "Voice Isolator");
    strcpy(i->subCategories, "Fx|Restoration"); strcpy(i->vendor, "PopsKYA"); strcpy(i->version, "1.0.0"); strcpy(i->sdkVersion, "VST 3.8.1");
    return OK;
}
static Steinberg_IPluginFactory2Vtbl VT_FACT = {f_query, f_add, f_rel, f_info, f_count, f_class, f_create, f_class2};
static struct { Steinberg_IPluginFactory2Vtbl *vt; } gFactory = {&VT_FACT};

__declspec(dllexport) struct Steinberg_IPluginFactory *CC GetPluginFactory(void) { return (struct Steinberg_IPluginFactory *)&gFactory; }
__declspec(dllexport) BOOL InitDll(void) { return TRUE; }
__declspec(dllexport) BOOL ExitDll(void) { return TRUE; }
