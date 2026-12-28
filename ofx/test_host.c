/* Tiny stand-in OpenFX host, only for testing the Companion effects outside Resolve. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#ifdef _WIN32
#include <windows.h>
#define dlopen(p, f) ((void *)LoadLibraryA(p))
#define dlsym(l, n) ((void *)GetProcAddress((HMODULE)(l), n))
static const char *dlerror(void) { static char b[64]; snprintf(b, sizeof b, "error %lu", GetLastError()); return b; }
#define RTLD_NOW 0
#else
#include <dlfcn.h>
#endif
#include "ofxCore.h"
#include "ofxProperty.h"
#include "ofxImageEffect.h"
#include "ofxParam.h"
#include "ofxMessage.h"

typedef struct { char name[72]; int n; double d[8]; int i[8]; void *p[8]; char *s[8]; } Ent;
typedef struct PS { Ent e[48]; int n; } PS;
static Ent *ent(PS *ps, const char *name, int make) {
    for (int k = 0; k < ps->n; k++) if (!strcmp(ps->e[k].name, name)) return &ps->e[k];
    if (!make || ps->n == 48) return NULL;
    Ent *e = &ps->e[ps->n++]; memset(e, 0, sizeof *e); strncpy(e->name, name, 71); return e;
}
#define PSH(h) ((PS *)(h))
static OfxStatus pSetP(OfxPropertySetHandle h, const char *k, int i, void *v) { Ent *e = ent(PSH(h), k, 1); e->p[i] = v; if (i >= e->n) e->n = i + 1; return kOfxStatOK; }
static OfxStatus pSetS(OfxPropertySetHandle h, const char *k, int i, const char *v) { Ent *e = ent(PSH(h), k, 1); free(e->s[i]); e->s[i] = strdup(v); if (i >= e->n) e->n = i + 1; return kOfxStatOK; }
static OfxStatus pSetD(OfxPropertySetHandle h, const char *k, int i, double v) { Ent *e = ent(PSH(h), k, 1); e->d[i] = v; if (i >= e->n) e->n = i + 1; return kOfxStatOK; }
static OfxStatus pSetI(OfxPropertySetHandle h, const char *k, int i, int v) { Ent *e = ent(PSH(h), k, 1); e->i[i] = v; if (i >= e->n) e->n = i + 1; return kOfxStatOK; }
static OfxStatus pGetP(OfxPropertySetHandle h, const char *k, int i, void **v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; *v = e->p[i]; return kOfxStatOK; }
static OfxStatus pGetS(OfxPropertySetHandle h, const char *k, int i, char **v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; *v = e->s[i]; return kOfxStatOK; }
static OfxStatus pGetD(OfxPropertySetHandle h, const char *k, int i, double *v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; *v = e->d[i]; return kOfxStatOK; }
static OfxStatus pGetI(OfxPropertySetHandle h, const char *k, int i, int *v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; *v = e->i[i]; return kOfxStatOK; }
static OfxStatus pSetDN(OfxPropertySetHandle h, const char *k, int n, const double *v) { for (int i = 0; i < n; i++) pSetD(h, k, i, v[i]); return kOfxStatOK; }
static OfxStatus pSetIN(OfxPropertySetHandle h, const char *k, int n, const int *v) { for (int i = 0; i < n; i++) pSetI(h, k, i, v[i]); return kOfxStatOK; }
static OfxStatus pGetDN(OfxPropertySetHandle h, const char *k, int n, double *v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; for (int i = 0; i < n; i++) v[i] = e->d[i]; return kOfxStatOK; }
static OfxStatus pGetIN(OfxPropertySetHandle h, const char *k, int n, int *v) { Ent *e = ent(PSH(h), k, 0); if (!e) return kOfxStatErrUnknown; for (int i = 0; i < n; i++) v[i] = e->i[i]; return kOfxStatOK; }
static OfxStatus pNo() { return kOfxStatErrUnsupported; }
static OfxPropertySuiteV1 propSuite = {pSetP, pSetS, pSetD, pSetI, (void *)pNo, (void *)pNo, pSetDN, pSetIN, pGetP, pGetS, pGetD, pGetI, (void *)pNo, (void *)pNo, pGetDN, pGetIN, (void *)pNo, (void *)pNo};

typedef struct { char name[40], type[40]; PS props; double d; int i; char *s; double c[3]; } Param;
typedef struct { PS props; Param par[40]; int npar; PS clipSrc, clipOut; } Effect;
static int W, H, NF, BPC = 4; static unsigned char *frames; static unsigned char *outbuf; static Effect FX;
static struct { PS ps; int used; } imgs[8];

static OfxStatus fxGetProps(OfxImageEffectHandle e, OfxPropertySetHandle *p) { *p = (OfxPropertySetHandle)&((Effect *)e)->props; return kOfxStatOK; }
static OfxStatus fxGetParamSet(OfxImageEffectHandle e, OfxParamSetHandle *p) { *p = (OfxParamSetHandle)e; return kOfxStatOK; }
static OfxStatus fxClipDefine(OfxImageEffectHandle e, const char *name, OfxPropertySetHandle *p) { *p = (OfxPropertySetHandle)(!strcmp(name, "Output") ? &((Effect *)e)->clipOut : &((Effect *)e)->clipSrc); return kOfxStatOK; }
static OfxStatus fxClipGetHandle(OfxImageEffectHandle e, const char *name, OfxImageClipHandle *c, OfxPropertySetHandle *p) {
    PS *ps = !strcmp(name, "Output") ? &((Effect *)e)->clipOut : &((Effect *)e)->clipSrc; *c = (OfxImageClipHandle)ps; if (p) *p = (OfxPropertySetHandle)ps; return kOfxStatOK; }
static OfxStatus fxClipGetImage(OfxImageClipHandle c, OfxTime t, const OfxRectD *r, OfxPropertySetHandle *out) {
    int isOut = (PS *)c == &FX.clipOut, f = (int)(t + .5);
    if (!isOut && (f < 0 || f >= NF)) return kOfxStatFailed;
    for (int k = 0; k < 8; k++) if (!imgs[k].used) {
        PS *ps = &imgs[k].ps; ps->n = 0; imgs[k].used = 1; OfxPropertySetHandle h = (OfxPropertySetHandle)ps; int b[4] = {0, 0, W, H};
        pSetP(h, kOfxImagePropData, 0, isOut ? outbuf : frames + (size_t)f * W * H * 4 * BPC);
        pSetIN(h, kOfxImagePropBounds, 4, b); pSetI(h, kOfxImagePropRowBytes, 0, W * 4 * BPC);
        pSetS(h, kOfxImageEffectPropPixelDepth, 0, BPC == 4 ? kOfxBitDepthFloat : kOfxBitDepthByte); pSetS(h, kOfxImageEffectPropComponents, 0, kOfxImageComponentRGBA);
        *out = h; return kOfxStatOK; }
    return kOfxStatFailed;
}
static OfxStatus fxClipRelease(OfxPropertySetHandle h) { for (int k = 0; k < 8; k++) if (&imgs[k].ps == (PS *)h) imgs[k].used = 0; return kOfxStatOK; }
static OfxStatus fxClipRoD(OfxImageClipHandle c, OfxTime t, OfxRectD *r) { r->x1 = r->y1 = 0; r->x2 = W; r->y2 = H; return kOfxStatOK; }
static int fxAbort(OfxImageEffectHandle e) { return 0; }
static OfxImageEffectSuiteV1 fxSuite = {fxGetProps, fxGetParamSet, fxClipDefine, fxClipGetHandle, (void *)pNo, fxClipGetImage, fxClipRelease, fxClipRoD, fxAbort, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo};

static Param *findPar(Effect *e, const char *n) { for (int k = 0; k < e->npar; k++) if (!strcmp(e->par[k].name, n)) return &e->par[k]; return NULL; }
static OfxStatus parDefine(OfxParamSetHandle ps, const char *type, const char *name, OfxPropertySetHandle *p) {
    Effect *e = (Effect *)ps; Param *q = &e->par[e->npar++]; memset(q, 0, sizeof *q); strcpy(q->name, name); strcpy(q->type, type); q->s = strdup(""); if (p) *p = (OfxPropertySetHandle)&q->props; return kOfxStatOK; }
static OfxStatus parGetHandle(OfxParamSetHandle ps, const char *name, OfxParamHandle *h, OfxPropertySetHandle *p) {
    Param *q = findPar((Effect *)ps, name); if (!q) return kOfxStatErrUnknown; *h = (OfxParamHandle)q; if (p) *p = (OfxPropertySetHandle)&q->props; return kOfxStatOK; }
static void parRead(Param *q, va_list ap) {
    if (!strcmp(q->type, kOfxParamTypeRGB)) { for (int k = 0; k < 3; k++) *va_arg(ap, double *) = q->c[k]; }
    else if (!strcmp(q->type, kOfxParamTypeDouble)) *va_arg(ap, double *) = q->d;
    else if (!strcmp(q->type, kOfxParamTypeString)) *va_arg(ap, char **) = q->s;
    else *va_arg(ap, int *) = q->i;
}
static OfxStatus parGet(OfxParamHandle h, ...) { va_list ap; va_start(ap, h); parRead((Param *)h, ap); va_end(ap); return kOfxStatOK; }
static OfxStatus parGetAt(OfxParamHandle h, OfxTime t, ...) { va_list ap; va_start(ap, t); parRead((Param *)h, ap); va_end(ap); return kOfxStatOK; }
static OfxStatus parSet(OfxParamHandle h, ...) {
    Param *q = (Param *)h; va_list ap; va_start(ap, h);
    if (!strcmp(q->type, kOfxParamTypeRGB)) { for (int k = 0; k < 3; k++) q->c[k] = va_arg(ap, double); }
    else if (!strcmp(q->type, kOfxParamTypeDouble)) q->d = va_arg(ap, double);
    else if (!strcmp(q->type, kOfxParamTypeString)) { free(q->s); q->s = strdup(va_arg(ap, const char *)); }
    else q->i = va_arg(ap, int);
    va_end(ap); return kOfxStatOK;
}
static OfxParameterSuiteV1 parSuite = {parDefine, parGetHandle, (void *)pNo, (void *)pNo, parGet, parGetAt, (void *)pNo, (void *)pNo, parSet, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo, (void *)pNo};
static OfxStatus msg(void *h, const char *type, const char *id, const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("  [host message] "); vprintf(fmt, ap); printf("\n"); va_end(ap); return kOfxStatOK; }
static OfxMessageSuiteV1 msgSuite = {msg};
static const void *fetchSuite(OfxPropertySetHandle h, const char *name, int v) {
    if (!strcmp(name, kOfxPropertySuite)) return &propSuite; if (!strcmp(name, kOfxImageEffectSuite)) return &fxSuite;
    if (!strcmp(name, kOfxParameterSuite)) return &parSuite; if (!strcmp(name, kOfxMessageSuite)) return &msgSuite; return NULL;
}
static PS hostProps; static OfxHost host = {(OfxPropertySetHandle)&hostProps, fetchSuite};
static OfxPlugin *plug;
static OfxStatus act(const char *a, PS *in) { return plug->mainEntry(a, &FX, (OfxPropertySetHandle)in, NULL); }
static void changed(const char *name, double t) { PS in = {0}; OfxPropertySetHandle h = (OfxPropertySetHandle)&in; pSetS(h, kOfxPropType, 0, kOfxTypeParameter); pSetS(h, kOfxPropName, 0, name); pSetS(h, kOfxPropChangeReason, 0, kOfxChangeUserEdited); pSetD(h, kOfxPropTime, 0, t); printf("changed %s @%g -> %d\n", name, t, act(kOfxActionInstanceChanged, &in)); }
static void render(double t, const char *outfile) {
    PS in = {0}; OfxPropertySetHandle h = (OfxPropertySetHandle)&in; int w[4] = {0, 0, W, H}; pSetD(h, kOfxPropTime, 0, t); pSetIN(h, kOfxImageEffectPropRenderWindow, 4, w);
    memset(outbuf, 0, (size_t)W * H * 4 * BPC); OfxStatus s = act(kOfxImageEffectActionRender, &in);
    FILE *f = fopen(outfile, "wb"); fwrite(outbuf, 4 * BPC, (size_t)W * H, f); fclose(f); printf("render @%g -> %d %s\n", t, s, outfile);
}

/* usage: host plugin.so index W H frames.raw  then commands on stdin: set name value | changed name t | render t file | pen x y t */
int main(int argc, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("dlopen: %s\n", dlerror()); return 1; }
    int (*num)(void) = dlsym(lib, "OfxGetNumberOfPlugins"); OfxPlugin *(*get)(int) = dlsym(lib, "OfxGetPlugin");
    int idx = atoi(argv[2]); W = atoi(argv[3]); H = atoi(argv[4]); if (argc > 6) BPC = atoi(argv[6]); setvbuf(stdout, NULL, _IONBF, 0);
    printf("plugins: %d\n", num()); plug = get(idx); printf("id %s v%d.%d api %s\n", plug->pluginIdentifier, plug->pluginVersionMajor, plug->pluginVersionMinor, plug->pluginApi);
    FILE *f = fopen(argv[5], "rb"); fseek(f, 0, SEEK_END); long long sz = ftell(f); fseek(f, 0, SEEK_SET); NF = (int)(sz / ((long long)W * H * 4 * BPC)); frames = malloc(sz); fread(frames, 1, sz, f); fclose(f);
    outbuf = malloc((size_t)W * H * 4 * BPC); printf("frames %d\n", NF);
    plug->setHost(&host);
    printf("load %d\n", plug->mainEntry(kOfxActionLoad, NULL, NULL, NULL));
    printf("describe %d\n", act(kOfxActionDescribe, NULL));
    PS ctx = {0}; pSetS((OfxPropertySetHandle)&ctx, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);
    printf("describeInContext %d\n", act(kOfxImageEffectActionDescribeInContext, &ctx));
    for (int k = 0; k < FX.npar; k++) { Param *q = &FX.par[k]; Ent *e = ent(&q->props, kOfxParamPropDefault, 0); if (e) { q->d = e->d[0]; q->i = e->i[0]; q->c[0] = e->d[0]; q->c[1] = e->d[1]; q->c[2] = e->d[2]; if (e->s[0]) { free(q->s); q->s = strdup(e->s[0]); } }
        Ent *l = ent(&q->props, kOfxPropLabel, 0); printf("  param %-8s %-26s \"%s\"\n", q->name, q->type + 12, l ? l->s[0] : ""); }
    double r[2] = {0, NF - 1}; pSetDN((OfxPropertySetHandle)&FX.clipSrc, kOfxImageEffectPropFrameRange, 2, r); pSetD((OfxPropertySetHandle)&FX.props, kOfxImageEffectPropFrameRate, 0, argc > 7 ? atof(argv[7]) : 10.0);
    printf("createInstance %d\n", act(kOfxActionCreateInstance, NULL));
    char cmd[32], a[4096], b[4096];
    while (scanf("%31s", cmd) == 1) {
        if (!strcmp(cmd, "set")) { scanf("%4095s %4095[^\n]", a, b); Param *q = findPar(&FX, a); if (!q) { printf("no param %s\n", a); continue; } if (!strcmp(q->type, kOfxParamTypeRGB)) sscanf(b, "%lf %lf %lf", &q->c[0], &q->c[1], &q->c[2]); else if (!strcmp(q->type, kOfxParamTypeDouble)) q->d = atof(b); else if (!strcmp(q->type, kOfxParamTypeString)) { free(q->s); q->s = strdup(b); } else q->i = atoi(b); }
        else if (!strcmp(cmd, "changed")) { double t; scanf("%4095s %lf", a, &t); changed(a, t); }
        else if (!strcmp(cmd, "render")) { double t; scanf("%lf %4095s", &t, a); render(t, a); }
        else if (!strcmp(cmd, "show")) { scanf("%4095s", a); Param *q = findPar(&FX, a); printf("%s = [%s] %g %d\n", a, q->s, q->d, q->i); }
        else if (!strcmp(cmd, "pen")) { double x, y, t; scanf("%lf %lf %lf", &x, &y, &t); Ent *e = ent(&FX.props, kOfxImageEffectPluginPropOverlayInteractV1, 0);
            if (e) { PS in = {0}; OfxPropertySetHandle h = (OfxPropertySetHandle)&in; double p[2] = {x, y}; pSetP(h, kOfxPropEffectInstance, 0, &FX); pSetDN(h, kOfxInteractPropPenPosition, 2, p); pSetD(h, kOfxPropTime, 0, t);
                printf("pen -> %d\n", ((OfxPluginEntryPoint *)e->p[0])(kOfxInteractActionPenDown, NULL, h, NULL)); } }
    }
    printf("destroy %d\n", act(kOfxActionDestroyInstance, NULL));
    return 0;
}
