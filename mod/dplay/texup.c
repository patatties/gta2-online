/* Smoother textures: every texture GTA2's renderer (d3ddll.dll) uploads is scaled up 4x with a pixel-art
 * scaler (Scale2x / EPX, twice) before it reaches the graphics card. Diagonal edges of tiles, cars, peds and
 * the HUD lose their stair steps while every pixel keeps one of the original colours: the look stays GTA2's,
 * transparent pixels stay exactly transparent (no colour fringes), and nothing in the game changes.
 *
 * How: d3ddll creates each texture as a pair of DirectDraw surfaces (system memory + video memory, the second
 * filled with IDirect3DTexture2::Load) and writes the 16-bit pixels with Lock/Unlock. The CreateSurface hook
 * (testmode.c, which owns the DirectDraw hooks) makes texture surfaces SCALE times wider and higher; Lock on
 * such a surface hands d3ddll a buffer of the original size, and Unlock scales that buffer into the real
 * surface. d3ddll's texture coordinates are 0..1, so the bigger texture covers the same polygon.
 *
 * On by default; GTA2 Manager > Video > "Smoother textures" switches it off (SmoothTextures in our key of the
 * settings file); GTA2_TEXTURES=original (or 0) / 2 / 4 overrides it for tests.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

enum { S_RELEASE = 2, S_GETSURFACEDESC = 22, S_LOCK = 25, S_UNLOCK = 32 };
#define DDSD_CAPS_ 0x1
#define DDSD_HEIGHT_ 0x2
#define DDSD_WIDTH_ 0x4
#define DDSCAPS_TEXTURE_ 0x1000
#define MAX_SIDE 256                 /* textures up to 256x256 are scaled (all of GTA2's) */

typedef ULONG (WINAPI *Release_t)(void *);
typedef HRESULT (WINAPI *GetDesc_t)(void *, void *);
typedef HRESULT (WINAPI *Lock_t)(void *, RECT *, void *, DWORD, HANDLE);
typedef HRESULT (WINAPI *Unlock_t)(void *, void *);

typedef struct {
    void *surf;
    WORD w, h;                       /* size d3ddll asked for */
    BYTE scale, bpp;                 /* bytes per pixel, known after the first Lock */
    BYTE *shadow;                    /* the buffer d3ddll writes while locked */
    BYTE *real; LONG pitch;          /* the real surface while locked */
    DWORD mask[4];                   /* r, g, b, a bit masks of the pixel format (from the Lock) */
} Tex;

#define MAP_SIZE 8192                /* open addressing, power of two */
static Tex g_map[MAP_SIZE];
static int g_count;
static CRITICAL_SECTION g_lock;
static int g_scale;                  /* 0 = off */
static DWORD g_uploads, g_up_us, g_last_log;

static unsigned slot_of(void *p) { return ((unsigned)(ULONG_PTR)p >> 4) * 2654435761u >> (32 - 13); }

static Tex *find(void *s)
{
    for (unsigned i = slot_of(s), n = 0; n < MAP_SIZE; i = (i + 1) & (MAP_SIZE - 1), n++) {
        if (g_map[i].surf == s) return &g_map[i];
        if (!g_map[i].surf) return NULL;
    }
    return NULL;
}

static void remove_tex(Tex *t)
{
    free(t->shadow);
    unsigned i = (unsigned)(t - g_map);
    memset(t, 0, sizeof *t);
    g_count--;
    /* re-insert the following cluster (linear probing delete) */
    for (unsigned j = (i + 1) & (MAP_SIZE - 1); g_map[j].surf; j = (j + 1) & (MAP_SIZE - 1)) {
        Tex e = g_map[j];
        memset(&g_map[j], 0, sizeof e);
        unsigned k = slot_of(e.surf);
        while (g_map[k].surf) k = (k + 1) & (MAP_SIZE - 1);
        g_map[k] = e;
    }
}

static Tex *add(void *s)
{
    Tex *old = find(s);
    if (old) remove_tex(old);
    if (g_count >= MAP_SIZE * 3 / 4) return NULL;
    unsigned i = slot_of(s);
    while (g_map[i].surf) i = (i + 1) & (MAP_SIZE - 1);
    g_count++;
    g_map[i].surf = s;
    return &g_map[i];
}

/* ---------------------------------------------------------------- Scale2x (EPX), any pixel size */

#define PX(p, x) (bpp == 2 ? ((const WORD *)(p))[x] : ((const DWORD *)(p))[x])

/* src w x h (pitch sp) -> dst 2w x 2h (pitch dp) */
static void scale2x(const BYTE *src, LONG sp, BYTE *dst, LONG dp, int w, int h, int bpp)
{
    for (int y = 0; y < h; y++) {
        const BYTE *row = src + y * sp, *up = src + (y > 0 ? y - 1 : y) * sp, *dn = src + (y < h - 1 ? y + 1 : y) * sp;
        BYTE *o0 = dst + (2 * y) * dp, *o1 = o0 + dp;
        for (int x = 0; x < w; x++) {
            DWORD P = PX(row, x), A = PX(up, x), D = PX(dn, x);
            DWORD C = PX(row, x > 0 ? x - 1 : x), B = PX(row, x < w - 1 ? x + 1 : x);
            DWORD e0 = P, e1 = P, e2 = P, e3 = P;
            if (A != D && C != B) {
                if (C == A) e0 = A;
                if (A == B) e1 = B;
                if (D == C) e2 = C;
                if (B == D) e3 = D;
            }
            if (bpp == 2) {
                ((WORD *)o0)[2 * x] = (WORD)e0; ((WORD *)o0)[2 * x + 1] = (WORD)e1;
                ((WORD *)o1)[2 * x] = (WORD)e2; ((WORD *)o1)[2 * x + 1] = (WORD)e3;
            } else {
                ((DWORD *)o0)[2 * x] = e0; ((DWORD *)o0)[2 * x + 1] = e1;
                ((DWORD *)o1)[2 * x] = e2; ((DWORD *)o1)[2 * x + 1] = e3;
            }
        }
    }
}

/* ---------------------------------------------------------------- smooth scaler for explosion frames
 * Fire and smoke are soft pictures: EPX keeps their pixels as hard squares, which the explosion's 1.5x / 2x drawn
 * size makes very visible. Explosion frames (explo.c says when one is uploaded) are scaled with Catmull-Rom
 * bicubic filtering instead: the same picture and the same colours on average (brightness unchanged), without
 * the blocks. Frames drawn with transparent pixels (the first two, drawn solid) keep their outline: a pixel whose
 * nearest original pixel is transparent stays transparent. */
static int chan_shift(DWORD m) { int s = 0; if (!m) return 0; while (!(m & 1)) { m >>= 1; s++; } return s; }
static int chan_bits(DWORD m) { int b = 0; while (m) { b += m & 1; m >>= 1; } return b; }

static void cr_weights(float t, float *w)        /* Catmull-Rom weights for taps -1, 0, 1, 2 */
{
    float t2 = t * t, t3 = t2 * t;
    w[0] = 0.5f * (-t3 + 2 * t2 - t);
    w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
    w[2] = 0.5f * (-3 * t3 + 4 * t2 + t);
    w[3] = 0.5f * (t3 - t2);
}

static void smooth_scale(Tex *t, int keyed)
{
    int w = t->w, h = t->h, bpp = t->bpp, s = t->scale;
    int sh[4], bits[4], max[4];
    for (int c = 0; c < 4; c++) { sh[c] = chan_shift(t->mask[c]); bits[c] = chan_bits(t->mask[c]); max[c] = bits[c] ? (1 << bits[c]) - 1 : 0; }
    BOOL alpha = bits[3] != 0;
    static float *px; static size_t cap;          /* decoded picture, premultiplied r, g, b, a in 0..1 */
    size_t need = (size_t)w * h * 4;
    if (need > cap) { free(px); px = malloc(need * sizeof *px); cap = px ? need : 0; }
    if (!px) return;
    for (int i = 0; i < w * h; i++) {
        DWORD v = bpp == 2 ? ((const WORD *)t->shadow)[i] : ((const DWORD *)t->shadow)[i];
        float a = alpha ? (float)((v & t->mask[3]) >> sh[3]) / max[3] : 1.0f;
        for (int c = 0; c < 3; c++) px[i * 4 + c] = max[c] ? (float)((v & t->mask[c]) >> sh[c]) / max[c] * a : 0;
        px[i * 4 + 3] = a;
    }
    float wt[4][4];                               /* per output sub-pixel phase (s at most 4) */
    int off[4];                                   /* first of the 4 source pixels, relative to the nearest one */
    for (int p = 0; p < s; p++) {
        float f = (p + 0.5f) / s - 0.5f;          /* position of the output pixel inside its source pixel */
        cr_weights(f < 0 ? f + 1 : f, wt[p]);
        off[p] = (f < 0 ? -1 : 0) - 1;
    }
    /* separable: rows first (w*s x h), then columns */
    static float *rows; static size_t rcap;
    size_t rneed = (size_t)w * s * h * 4;
    if (rneed > rcap) { free(rows); rows = malloc(rneed * sizeof *rows); rcap = rows ? rneed : 0; }
    if (!rows) return;
    for (int y = 0; y < h; y++)
        for (int ox = 0; ox < w * s; ox++) {
            int p = ox % s, x0 = ox / s + off[p];
            float acc[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                int xx = x0 + i; if (xx < 0) xx = 0; if (xx >= w) xx = w - 1;
                const float *q = &px[((size_t)y * w + xx) * 4];
                float k = wt[p][i];
                acc[0] += q[0] * k; acc[1] += q[1] * k; acc[2] += q[2] * k; acc[3] += q[3] * k;
            }
            memcpy(&rows[((size_t)y * w * s + ox) * 4], acc, sizeof acc);
        }
    for (int oy = 0; oy < h * s; oy++) {
        int py = oy % s, sy = oy / s, y0 = sy + off[py];
        BYTE *orow = t->real + (size_t)oy * t->pitch;
        for (int ox = 0; ox < w * s; ox++) {
            DWORD out = 0;
            const float *nearest = &px[((size_t)sy * w + ox / s) * 4];
            if (!(keyed && (alpha ? nearest[3] < 0.5f : (nearest[0] + nearest[1] + nearest[2]) == 0))) {
                float acc[4] = { 0, 0, 0, 0 };
                for (int j = 0; j < 4; j++) {
                    int yy = y0 + j; if (yy < 0) yy = 0; if (yy >= h) yy = h - 1;
                    const float *q = &rows[((size_t)yy * w * s + ox) * 4];
                    float k = wt[py][j];
                    acc[0] += q[0] * k; acc[1] += q[1] * k; acc[2] += q[2] * k; acc[3] += q[3] * k;
                }
                float a = acc[3] < 0 ? 0 : acc[3] > 1 ? 1 : acc[3];
                if (!alpha) a = 1;
                if (a > 0.0f) {
                    for (int c = 0; c < 3; c++) {
                        float v = acc[c] / a;
                        if (v < 0) v = 0;
                        if (v > 1) v = 1;
                        out |= (DWORD)(int)(v * max[c] + 0.5f) << sh[c];
                    }
                    if (alpha) out |= (DWORD)(int)(a * max[3] + 0.5f) << sh[3];
                }
                if (keyed && !alpha && !out) out = 1u << sh[2];   /* a dark pixel inside the outline is not "transparent" */
            }
            if (bpp == 2) ((WORD *)orow)[ox] = (WORD)out; else ((DWORD *)orow)[ox] = out;
        }
    }
}
/* shadow (w x h) -> real surface (scale*w x scale*h) */
static void upload(Tex *t)
{
    LARGE_INTEGER f, a, b;
    QueryPerformanceCounter(&a);
    int w = t->w, h = t->h, bpp = t->bpp;
    int ex = explo_uploading();
    if (ex) {
        static int logged;
        if (logged++ < 4) gl_log("textures: explosion frame %dx%d scaled %dx smooth (%s), masks %lx %lx %lx %lx", w, h, t->scale,
                                 ex == 2 ? "outline kept" : "additive", t->mask[0], t->mask[1], t->mask[2], t->mask[3]);
        smooth_scale(t, ex == 2);
    }
    else if (t->scale == 2) scale2x(t->shadow, w * bpp, t->real, t->pitch, w, h, bpp);
    else {                                          /* 4x: twice, through a temporary 2x picture */
        static BYTE *tmp; static size_t tcap;
        size_t need = (size_t)w * 2 * h * 2 * bpp;
        if (need > tcap) { free(tmp); tmp = malloc(need); tcap = tmp ? need : 0; }
        if (!tmp) return;
        scale2x(t->shadow, w * bpp, tmp, w * 2 * bpp, w, h, bpp);
        scale2x(tmp, w * 2 * bpp, t->real, t->pitch, w * 2, h * 2, bpp);
    }
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&f);
    g_uploads++;
    g_up_us += (DWORD)((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart);
    DWORD now = GetTickCount();
    if (now - g_last_log > 10000) {
        g_last_log = now;
        gl_log("textures: %lu uploads scaled %dx (%lu us in all), %d textures", g_uploads, g_scale, g_up_us, g_count);
    }
}

/* ---------------------------------------------------------------- surface hooks */

static ULONG WINAPI h_Release(void *self)
{
    ULONG r = ((Release_t)dd_vorig(self, S_RELEASE))(self);
    if (!r) {
        EnterCriticalSection(&g_lock);
        Tex *t = find(self);
        if (t) remove_tex(t);
        LeaveCriticalSection(&g_lock);
    }
    return r;
}

static HRESULT WINAPI h_GetSurfaceDesc(void *self, void *desc)
{
    HRESULT r = ((GetDesc_t)dd_vorig(self, S_GETSURFACEDESC))(self, desc);
    if (SUCCEEDED(r) && desc) {
        EnterCriticalSection(&g_lock);
        Tex *t = find(self);
        if (t) {
            DWORD *d = desc;
            d[2] = t->h; d[3] = t->w;
            if (t->bpp) d[4] = (DWORD)(t->w * t->bpp);
        }
        LeaveCriticalSection(&g_lock);
    }
    return r;
}

static HRESULT WINAPI h_Lock(void *self, RECT *rect, void *desc, DWORD flags, HANDLE ev)
{
    HRESULT r = ((Lock_t)dd_vorig(self, S_LOCK))(self, rect, desc, flags, ev);
    if (FAILED(r) || !desc) return r;
    EnterCriticalSection(&g_lock);
    Tex *t = find(self);
    if (t) {
        DWORD *d = desc;
        int bpp = (int)(d[0x54 / 4] / 8);
        if (rect || (bpp != 2 && bpp != 4)) {      /* never seen from d3ddll: this texture stays as it is */
            static int warned;
            if (warned++ < 5) gl_log("textures: lock %s (%d bits): left unscaled", rect ? "of a part" : "of an unknown format", bpp * 8);
            LeaveCriticalSection(&g_lock);
            return r;
        }
        if (!t->shadow || t->bpp != bpp) { free(t->shadow); t->shadow = malloc((size_t)t->w * t->h * bpp); t->bpp = (BYTE)bpp; }
        if (t->shadow) {
            t->real = (BYTE *)(ULONG_PTR)d[0x24 / 4];
            t->pitch = (LONG)d[0x10 / 4];
            for (int c = 0; c < 4; c++) t->mask[c] = d[0x58 / 4 + c];
            if (!(d[0x4C / 4] & 1)) t->mask[3] = 0;     /* DDPF_ALPHAPIXELS not set: no alpha channel */
            /* what is there now, at the original size (d3ddll may change only some pixels) */
            for (int y = 0; y < t->h; y++) {
                const BYTE *s = t->real + (size_t)y * t->scale * t->pitch;
                BYTE *o = t->shadow + (size_t)y * t->w * bpp;
                for (int x = 0; x < t->w; x++) memcpy(o + x * bpp, s + (size_t)x * t->scale * bpp, bpp);
            }
            d[2] = t->h; d[3] = t->w;
            d[0x10 / 4] = (DWORD)(t->w * bpp);
            d[0x24 / 4] = (DWORD)(ULONG_PTR)t->shadow;
        }
    }
    LeaveCriticalSection(&g_lock);
    return r;
}

static HRESULT WINAPI h_Unlock(void *self, void *rect)
{
    EnterCriticalSection(&g_lock);
    Tex *t = find(self);
    if (t && t->real && t->shadow) { upload(t); t->real = NULL; }
    LeaveCriticalSection(&g_lock);
    return ((Unlock_t)dd_vorig(self, S_UNLOCK))(self, rect);
}

/* ---------------------------------------------------------------- CreateSurface (called by testmode.c) */

/* scale for a texture: at most MAX_OUT texels a side (4x on GTA2's 128x128 textures made lights draw wrong, 2x is fine) */
#define MAX_OUT 256
static int scale_for(DWORD w, DWORD h)
{
    int s = g_scale;
    while (s > 1 && (w * s > MAX_OUT || h * s > MAX_OUT)) s /= 2;
    return s;
}

/* before CreateSurface: a texture gets a bigger copy of its description (returned), else desc itself */
void *texup_before_create(void *desc, DWORD *copy, size_t cap)
{
    if (!g_scale || !desc) return desc;
    DWORD *d = desc, size = d[0];
    if ((size != 0x6C && size != 0x7C) || size > cap * 4) return desc;
    if ((d[1] & (DDSD_CAPS_ | DDSD_WIDTH_ | DDSD_HEIGHT_)) != (DDSD_CAPS_ | DDSD_WIDTH_ | DDSD_HEIGHT_)) return desc;
    if (!(d[0x68 / 4] & DDSCAPS_TEXTURE_) || !d[2] || !d[3] || d[2] > MAX_SIDE || d[3] > MAX_SIDE) return desc;
    memcpy(copy, d, size);
    int s = scale_for(d[3], d[2]);
    if (s < 2) return desc;
    copy[2] = d[2] * s; copy[3] = d[3] * s;
    return copy;
}

/* after CreateSurface: remember a scaled texture */
void texup_after_create(void *desc, void *used, void **out, HRESULT r)
{
    if (!g_scale || !out) return;
    if (FAILED(r) || !*out) return;
    EnterCriticalSection(&g_lock);
    Tex *old = find(*out);
    if (old) remove_tex(old);                       /* an address used again */
    if (used != desc) {
        DWORD *d = desc;
        Tex *t = add(*out);
        if (t) {
            t->w = (WORD)d[3]; t->h = (WORD)d[2]; t->scale = (BYTE)scale_for(d[3], d[2]);
            dd_vpatch(*out, S_LOCK, (void *)h_Lock);
            dd_vpatch(*out, S_UNLOCK, (void *)h_Unlock);
            dd_vpatch(*out, S_GETSURFACEDESC, (void *)h_GetSurfaceDesc);
            dd_vpatch(*out, S_RELEASE, (void *)h_Release);
        }
    }
    LeaveCriticalSection(&g_lock);
}

BOOL texup_on(void) { return g_scale != 0; }

/* on or off: GTA2_TEXTURES (original/0, 2, 4) wins, else the "Smoother textures" switch in GTA2 Manager's Video tab */
static int wanted_scale(char *why, size_t cap)
{
    char v[32];
    if (GetEnvironmentVariableA("GTA2_TEXTURES", v, sizeof v) && v[0]) {
        snprintf(why, cap, "GTA2_TEXTURES=%s", v);
        return !_stricmp(v, "original") || !strcmp(v, "0") ? 0 : atoi(v) == 2 ? 2 : 4;
    }
    snprintf(why, cap, "GTA2 Manager setting");
    return portreg_get_own("SmoothTextures", 1) ? 4 : 0;
}

/* GTA2 Manager's Improvements tab: what the next game start will do */
BOOL texup_wanted(void) { char why[64]; return wanted_scale(why, sizeof why) != 0; }

void texup_init(void)
{
    char exe[MAX_PATH], why[64];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    InitializeCriticalSection(&g_lock);
    g_scale = wanted_scale(why, sizeof why);
    if (g_scale) gl_log("textures: smoother, scaled up to %dx with a pixel-art scaler (%s)", g_scale, why);
    else gl_log("textures: original (%s)", why);
}
