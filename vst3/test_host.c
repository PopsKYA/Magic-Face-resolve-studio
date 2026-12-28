/* A tiny stand-in VST3 host, only for testing the Voice Isolator effect outside Resolve (Windows).
 *   vsttest.exe <plugin.vst3> <media file to clean> <same sound as raw 48 kHz stereo float> <cache folder holding clean.s16 dirs> <mode 0..2>
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "vst3_c_api.h"
#define CC SMTG_STDMETHODCALLTYPE

/* ---- a memory stream */
typedef struct { Steinberg_IBStreamVtbl *vt; char buf[8192]; int len, pos; } Mem;
static Steinberg_tresult CC m_q(void *s, const Steinberg_TUID i, void **o) { *o = s; return 0; }
static Steinberg_uint32 CC m_a(void *s) { return 1; }
static Steinberg_tresult CC m_read(void *s, void *b, Steinberg_int32 n, Steinberg_int32 *got) { Mem *m = s; int k = m->len - m->pos; if (k > n) k = n; memcpy(b, m->buf + m->pos, k); m->pos += k; if (got) *got = k; return 0; }
static Steinberg_tresult CC m_write(void *s, void *b, Steinberg_int32 n, Steinberg_int32 *put) { Mem *m = s; if (m->pos + n > 8192) n = 8192 - m->pos; memcpy(m->buf + m->pos, b, n); m->pos += n; if (m->pos > m->len) m->len = m->pos; if (put) *put = n; return 0; }
static Steinberg_tresult CC m_seek(void *s, Steinberg_int64 p, Steinberg_int32 mode, Steinberg_int64 *r) { Mem *m = s; m->pos = (int)(mode == 0 ? p : mode == 1 ? m->pos + p : m->len + p); if (r) *r = m->pos; return 0; }
static Steinberg_tresult CC m_tell(void *s, Steinberg_int64 *p) { *p = ((Mem *)s)->pos; return 0; }
static Steinberg_IBStreamVtbl MEMVT = {m_q, m_a, m_a, m_read, m_write, m_seek, m_tell};

/* ---- a component handler that just counts */
static int gEdits, gDirty;
typedef struct { Steinberg_Vst_IComponentHandlerVtbl *vt; } Hand;
static Steinberg_tresult CC h_q(void *s, const Steinberg_TUID i, void **o) { if (!memcmp(i, Steinberg_Vst_IComponentHandler_iid, 16) || !memcmp(i, Steinberg_FUnknown_iid, 16)) { *o = s; return 0; } *o = NULL; return Steinberg_kNoInterface; }
static Steinberg_tresult CC h_id(void *s, Steinberg_Vst_ParamID id) { return 0; }
static Steinberg_tresult CC h_perf(void *s, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) { gEdits++; return 0; }
static Steinberg_tresult CC h_restart(void *s, Steinberg_int32 f) { return 0; }
static Steinberg_Vst_IComponentHandlerVtbl HANDVT = {h_q, m_a, m_a, h_id, h_perf, h_id, h_restart};
static Hand gHand = {&HANDVT};

static LRESULT CALLBACK host_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
static void pump(int ms) { DWORD end = GetTickCount() + ms; MSG msg; do { while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); } Sleep(5); } while (GetTickCount() < end); }
static void shot(HWND h, const char *file) {
    RECT r; GetClientRect(h, &r); int w = r.right, hh = r.bottom; HDC dc = GetDC(h), mem = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, w, hh); SelectObject(mem, bm);
    PrintWindow(h, mem, 1 | 2);
    BITMAPINFOHEADER bi = {sizeof bi, w, hh, 1, 24, BI_RGB, 0, 0, 0, 0, 0}; int row = (w * 3 + 3) & ~3; unsigned char *px = malloc((size_t)row * hh);
    GetDIBits(mem, bm, 0, hh, px, (BITMAPINFO *)&bi, DIB_RGB_COLORS);
    BITMAPFILEHEADER fh = {0x4D42, (DWORD)(sizeof fh + sizeof bi + (size_t)row * hh), 0, 0, sizeof fh + sizeof bi};
    FILE *f = fopen(file, "wb"); fwrite(&fh, sizeof fh, 1, f); fwrite(&bi, sizeof bi, 1, f); fwrite(px, 1, (size_t)row * hh, f); fclose(f);
    free(px); DeleteObject(bm); DeleteDC(mem); ReleaseDC(h, dc); printf("screenshot %s %dx%d\n", file, w, hh);
}

typedef struct { struct Steinberg_Vst_IComponent *comp; struct Steinberg_Vst_IAudioProcessor *proc; struct Steinberg_Vst_IEditController *ctrl; } Inst;
static struct Steinberg_IPluginFactory *gFac; static char gCid[16];
static float *gAudio; static long long gFrames; static short *gClean; static long long gCleanFrames;

static Inst make(int offline) {
    Inst x = {0};
    printf("createInstance -> %d\n", (int)gFac->lpVtbl->createInstance(gFac, gCid, (Steinberg_FIDString)Steinberg_Vst_IComponent_iid, (void **)&x.comp));
    printf("initialize -> %d\n", (int)x.comp->lpVtbl->initialize(x.comp, NULL));
    x.comp->lpVtbl->queryInterface(x.comp, Steinberg_Vst_IAudioProcessor_iid, (void **)&x.proc);
    x.comp->lpVtbl->queryInterface(x.comp, Steinberg_Vst_IEditController_iid, (void **)&x.ctrl);
    Steinberg_Vst_SpeakerArrangement st = Steinberg_Vst_SpeakerArr_kStereo;
    struct Steinberg_Vst_ProcessSetup su = {offline ? Steinberg_Vst_ProcessModes_kOffline : Steinberg_Vst_ProcessModes_kRealtime, Steinberg_Vst_SymbolicSampleSizes_kSample32, 512, 48000.0};
    printf("setBusArrangements -> %d, setupProcessing -> %d\n", (int)x.proc->lpVtbl->setBusArrangements(x.proc, &st, 1, &st, 1), (int)x.proc->lpVtbl->setupProcessing(x.proc, &su));
    x.ctrl->lpVtbl->setComponentHandler(x.ctrl, (struct Steinberg_Vst_IComponentHandler *)&gHand);
    return x;
}
static void drop(Inst *x) { x->proc->lpVtbl->setProcessing(x->proc, 0); x->comp->lpVtbl->setActive(x->comp, 0); x->ctrl->lpVtbl->setComponentHandler(x->ctrl, NULL); x->comp->lpVtbl->terminate(x->comp); x->ctrl->lpVtbl->release(x->ctrl); x->proc->lpVtbl->release(x->proc); printf("release -> %u\n", (unsigned)x->comp->lpVtbl->release(x->comp)); }

/* play `secs` seconds from source frame src at timeline pts; report how the output relates to the cleaned file */
static void play(Inst *x, const char *name, long long src, long long pts, double secs, int offline, int inplace, const char *dump) {
    int bs = 512; float il[512], ir[512], ol[512], or_[512]; float *in[2] = {il, ir}, *out[2] = {inplace ? il : ol, inplace ? ir : or_};
    long long n = (long long)(secs * 48000), first = -1, eq = 0, dry = 0, other = 0, after = 0; double ms = 0, worst = 0;
    FILE *df = dump ? fopen(dump, "wb") : NULL;
    for (long long done = 0; done + bs <= n; done += bs) {
        float keepl[512];
        for (int i = 0; i < bs; i++) { long long s = src + done + i; il[i] = s < gFrames ? gAudio[2 * s] : 0; ir[i] = s < gFrames ? gAudio[2 * s + 1] : 0; keepl[i] = il[i]; }
        struct Steinberg_Vst_AudioBusBuffers ib = {2, 0, {in}}, ob = {2, 0, {out}};
        struct Steinberg_Vst_ProcessContext ctx; memset(&ctx, 0, sizeof ctx); ctx.state = Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying; ctx.sampleRate = 48000; ctx.projectTimeSamples = pts + done;
        struct Steinberg_Vst_ProcessData d; memset(&d, 0, sizeof d);
        d.processMode = offline ? Steinberg_Vst_ProcessModes_kOffline : Steinberg_Vst_ProcessModes_kRealtime; d.symbolicSampleSize = Steinberg_Vst_SymbolicSampleSizes_kSample32; d.numSamples = bs; d.numInputs = 1; d.numOutputs = 1; d.inputs = &ib; d.outputs = &ob; d.processContext = &ctx;
        LARGE_INTEGER a, b, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
        x->proc->lpVtbl->process(x->proc, &d);
        QueryPerformanceCounter(&b); double t = (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; ms += t; if (t > worst) worst = t;
        if (df) for (int i = 0; i < bs; i++) { fwrite(&out[0][i], 4, 1, df); fwrite(&out[1][i], 4, 1, df); }
        for (int i = 0; i < bs; i++) {
            long long s = src + done + i; float want = gClean && s < gCleanFrames ? gClean[2 * s] / 32768.f : 9;
            if (fabsf(out[0][i] - want) < 1e-4f && fabsf(want - keepl[i]) > 1e-4f) { eq++; if (first < 0) first = done + i; }
            else if (fabsf(out[0][i] - keepl[i]) < 1e-6f) dry++; else other++;
            if (first >= 0) after++;
        }
        if (!offline) Sleep(3);
    }
    if (df) fclose(df);
    printf("%-34s first cleaned sample at %.3f s | cleaned %5.1f%% original %5.1f%% other %5.2f%% | %.3f ms per block, worst %.2f\n", name, first / 48000.0, 100.0 * eq / n, 100.0 * dry / n, 100.0 * other / n, ms / (n / bs), worst);
}
static void status(HWND view, char *out, int cap) { wchar_t w[400] = L""; GetDlgItemTextW(view, 105, w, 400); WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL); for (char *c = out; *c; c++) if (*c == '\n') *c = ' '; }

int wmain(int argc, wchar_t **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 6) { printf("usage\n"); return 2; }
    int mode = _wtoi(argv[5]);
    HMODULE lib = LoadLibraryW(argv[1]); if (!lib) { printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    BOOL (*init)(void) = (void *)GetProcAddress(lib, "InitDll"); if (init) init();
    struct Steinberg_IPluginFactory *(CC *get)(void) = (void *)GetProcAddress(lib, "GetPluginFactory"); if (!get) { printf("no GetPluginFactory\n"); return 1; }
    gFac = get();
    struct Steinberg_PFactoryInfo fi; gFac->lpVtbl->getFactoryInfo(gFac, &fi); printf("factory: vendor %s, classes %d\n", fi.vendor, (int)gFac->lpVtbl->countClasses(gFac));
    struct Steinberg_IPluginFactory2 *f2 = NULL; gFac->lpVtbl->queryInterface(gFac, Steinberg_IPluginFactory2_iid, (void **)&f2);
    struct Steinberg_PClassInfo2 ci; f2->lpVtbl->getClassInfo2(f2, 0, &ci); memcpy(gCid, ci.cid, 16);
    printf("class: \"%s\" category \"%s\" sub \"%s\" vendor %s version %s sdk %s\n", ci.name, ci.category, ci.subCategories, ci.vendor, ci.version, ci.sdkVersion);
    { FILE *f = _wfopen(argv[3], L"rb"); if (!f) { printf("no audio\n"); return 1; } _fseeki64(f, 0, SEEK_END); long long sz = _ftelli64(f); _fseeki64(f, 0, SEEK_SET); gAudio = malloc((size_t)sz); fread(gAudio, 1, (size_t)sz, f); fclose(f); gFrames = sz / 8; printf("audio %.1f s\n", gFrames / 48000.0); }

    Inst x = make(0);
    struct Steinberg_Vst_BusInfo bi; x.comp->lpVtbl->getBusInfo(x.comp, 0, 0, 0, &bi); printf("buses in %d out %d, input channels %d\n", (int)x.comp->lpVtbl->getBusCount(x.comp, 0, 0), (int)x.comp->lpVtbl->getBusCount(x.comp, 0, 1), (int)bi.channelCount);
    for (int i = 0; i < x.ctrl->lpVtbl->getParameterCount(x.ctrl); i++) { struct Steinberg_Vst_ParameterInfo pi; x.ctrl->lpVtbl->getParameterInfo(x.ctrl, i, &pi); char t[64]; int k = 0; for (; pi.title[k] && k < 63; k++) t[k] = (char)pi.title[k]; t[k] = 0; printf("param %d \"%s\" default %.2f flags %d now %.2f\n", (int)pi.id, t, pi.defaultNormalizedValue, (int)pi.flags, x.ctrl->lpVtbl->getParamNormalized(x.ctrl, pi.id)); }
    printf("setActive -> %d\n", (int)x.comp->lpVtbl->setActive(x.comp, 1)); x.proc->lpVtbl->setProcessing(x.proc, 1);
    play(&x, "0 before any file (passes through)", 48000, 0, 1.0, 0, 0, NULL);

    /* the window */
    WNDCLASSW wc = {0}; wc.lpfnWndProc = host_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"vsttesthost"; RegisterClassW(&wc);
    struct Steinberg_IPlugView *view = x.ctrl->lpVtbl->createView(x.ctrl, "editor"); if (!view) { printf("no view\n"); return 1; }
    struct Steinberg_ViewRect vr; view->lpVtbl->getSize(view, &vr); printf("view size %dx%d, HWND supported %d\n", (int)vr.right, (int)vr.bottom, (int)view->lpVtbl->isPlatformTypeSupported(view, "HWND"));
    RECT wr = {0, 0, vr.right, vr.bottom}; AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND host = CreateWindowExW(0, L"vsttesthost", L"Voice Isolator (test host)", WS_OVERLAPPEDWINDOW, 60, 60, wr.right - wr.left, wr.bottom - wr.top, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(host, SW_SHOWNOACTIVATE);
    printf("attached -> %d\n", (int)view->lpVtbl->attached(view, host, "HWND"));
    HWND vw = GetWindow(host, GW_CHILD); pump(600); shot(host, "gui1.bmp");
    SetDlgItemTextW(vw, 101, argv[2]); SendDlgItemMessageW(vw, 103, CB_SETCURSEL, mode, 0);
    SendMessageW(vw, WM_COMMAND, MAKEWPARAM(104, BN_CLICKED), (LPARAM)GetDlgItem(vw, 104));
    char st[400] = "", last[400] = ""; DWORD t0 = GetTickCount(); int ready = 0, shot2 = 0;
    while (GetTickCount() - t0 < 600000) {
        pump(250); status(vw, st, sizeof st);
        if (strcmp(st, last)) { printf("  %6.1f s  status: %s\n", (GetTickCount() - t0) / 1000.0, st); strcpy(last, st); }
        if (!shot2 && strstr(st, "Cleaning")) { shot(host, "gui2.bmp"); shot2 = 1; }
        if (strstr(st, "Cleaned and ready") || strstr(st, "Playing")) { ready = 1; break; }
        if (strstr(st, "not found") || strstr(st, "not answering") || strstr(st, "could not") || strstr(st, "no sound") || strstr(st, "too short")) break;
    }
    if (!ready) { printf("NOT READY\n"); return 1; }
    /* the cleaned file the engine made (newest folder in the cache) */
    { wchar_t pat[900]; swprintf(pat, 900, L"%ls\\*", argv[4]); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd); FILETIME best = {0}; wchar_t dir[900] = L"";
      if (h != INVALID_HANDLE_VALUE) { do { if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.' && CompareFileTime(&fd.ftLastWriteTime, &best) > 0) { best = fd.ftLastWriteTime; swprintf(dir, 900, L"%ls\\%ls\\clean.s16", argv[4], fd.cFileName); } } while (FindNextFileW(h, &fd)); FindClose(h); }
      FILE *f = _wfopen(dir, L"rb"); if (f) { _fseeki64(f, 0, SEEK_END); long long sz = _ftelli64(f); _fseeki64(f, 0, SEEK_SET); gClean = malloc((size_t)sz); fread(gClean, 1, (size_t)sz, f); fclose(f); gCleanFrames = sz / 4; }
      printf("cleaned file: %ls (%.1f s)\n", dir, gCleanFrames / 48000.0); }

    play(&x, "1 first play, clip trimmed to 5 s in", 240000, 1000000, 6.0, 0, 0, "out1.f32");
    pump(400); status(vw, st, sizeof st); printf("  status now: %s\n", st); shot(host, "gui3.bmp");
    play(&x, "2 jump along the timeline", 240000 + 48000 * 20, 1000000 + 48000 * 20, 3.0, 0, 1, NULL);
    play(&x, "3 a different part cut in", 48000 * 35 + 123, 1000000 + 48000 * 23, 4.0, 0, 0, NULL);
    SendDlgItemMessageW(vw, 106, TBM_SETPOS, TRUE, 50); SendMessageW(vw, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0), (LPARAM)GetDlgItem(vw, 106));
    printf("slider to 50%%: amount now %.2f, host was told %d time(s)\n", x.ctrl->lpVtbl->getParamNormalized(x.ctrl, 0), gEdits);
    x.ctrl->lpVtbl->setParamNormalized(x.ctrl, 0, 1.0);
    Mem ms = {&MEMVT}; printf("getState -> %d\n%.*s", (int)x.comp->lpVtbl->getState(x.comp, (struct Steinberg_IBStream *)&ms), ms.len, ms.buf);
    printf("view removed -> %d, release -> %u\n", (int)view->lpVtbl->removed(view), (unsigned)view->lpVtbl->release(view));
    drop(&x);

    /* a project opened again */
    Inst y = make(0); ms.pos = 0;
    printf("setState -> %d\n", (int)y.comp->lpVtbl->setState(y.comp, (struct Steinberg_IBStream *)&ms));
    y.comp->lpVtbl->setActive(y.comp, 1); y.proc->lpVtbl->setProcessing(y.proc, 1); Sleep(1500);
    play(&y, "4 reopened project, from sample 0", 240000 + 48000 * 3, 1000000 + 48000 * 3, 3.0, 0, 0, NULL);
    drop(&y);
    /* export with no saved place */
    Inst z = make(1); Mem m2 = {&MEMVT}; m2.len = snprintf(m2.buf, sizeof m2.buf, "VOICEISO1\n%.*s", (int)(strstr(ms.buf, "\noffs=") - ms.buf - 10), ms.buf + 10); strcat(m2.buf, "\noffs=\n"); m2.len = (int)strlen(m2.buf);
    z.comp->lpVtbl->setState(z.comp, (struct Steinberg_IBStream *)&m2); z.comp->lpVtbl->setActive(z.comp, 1); z.proc->lpVtbl->setProcessing(z.proc, 1); Sleep(1500);
    play(&z, "5 export, place not known yet", 48000 * 10 + 7, 0, 4.0, 1, 0, NULL);
    drop(&z);
    DestroyWindow(host);
    BOOL (*ex)(void) = (void *)GetProcAddress(lib, "ExitDll"); if (ex) ex();
    printf("FreeLibrary -> %d\ndone\n", (int)FreeLibrary(lib));
    return 0;
}
