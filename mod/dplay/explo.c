/* Explosions and fire, drawn better (gta2.exe 9.6f): local drawing only, the simulation is untouched.
 *
 * A GTA2 explosion is a cloud of particles (Explosion::Emit* / Particle_4C, game RNG, part of the lockstep
 * simulation), each a sprite that steps through 16 frames of a fireball: sprite type 8 (code_obj2), sprite number
 * base+20..35 (small and item explosions, item ones drawn 1.5x) or base+56..71 (large, car explosions, drawn 2x),
 * base = object definition 112's first sprite (*(0x665B40) + 0x8CA4). Frames 0-1 are 32x32 and drawn solid, frames
 * 2-15 are 128x128 and drawn additive (d3ddll draw flag 0x200: ONE/ONE). The pictures reach the graphics card as
 * 16-bit ARGB4444 (16 shades a channel) and a frame lasts 1-2 ticks: blocky, banded, choppy.
 *
 * What this file does, all of it in how a sprite is drawn, never in what is simulated:
 *   1. New fireball frames. For every explosion frame a 512x512 (solid frames 256x256) 32-bit picture is made once
 *      per run on a worker thread: the original frame scaled up smoothly (bicubic, then blurred over the 4-bit
 *      bands) gives the shape, colours and brightness; turbulent flame detail (domain-warped fractal noise that
 *      evolves from frame to frame) is laid over it with an average of one, so the brightness and the size of the
 *      fire stay as they were (the user: you see from it which cars go up with it). Each particle shows the
 *      picture in one of 8 orientations (from its sprite id), so the cloud no longer repeats one blob.
 *   2. Between two frames the next one fades in while the current one fades out (weights adding up to one), in
 *      every drawn frame (60 per second with fps.c). The last frame fades out instead of vanishing.
 *   3. Fire lights its surroundings: every fire sprite (explosion particles and flash, burning cars, molotov flames,
 *      flamethrower; type 8 drawn additive) is a light source, and so are the flames on a burning person (a fire
 *      object, model 197, attached to the ped: a type-4 sprite drawn half-transparent), so someone set alight runs
 *      through the street like a bright torch for the seconds it burns (its own light: the fire light twice at
 *      full strength plus an additive orange halo, so it also shows on light surfaces by day). After the world is drawn and before
 *      the HUD, the sources of this frame are merged into at most MAX_LIGHTS lights and each is drawn as a soft
 *      round light that brightens what is under it in proportion to its own colour (blend DESTCOLOR/ONE: dark stays
 *      dark, lit surfaces glow orange), flickering a little. No ray tracing: a few quads a frame.
 *   4. The glowing tip of the idling player's cigarette (a 1x1 red sprite, base+3), where not covered by the ped, casts a small dim red light on the
 *      ground around it, in every frame the tip is drawn: the glow comes and goes with the tip.
 *   5. Headlights: a cone of light ahead of each front lamp of a car with its lights on, Dusk full, Noon soft (see
 *      "headlights" below). On even with "Smoother textures" off; GTA2_HEADLIGHTS=0 turns it off. A smashed lamp
 *      sputters for 0.7 s before it goes dark; an engine-damaged car's lamps flicker ("lamps that break").
 *   6. Gunfire lights: a muzzle flash (base+197..200) lights the street around the shooter in warm white, electro gun
 *      arcs (base+175..190) in violet blue, a rocket in flight (object model 128, a type-4 sprite) carries a warm light
 *      along. Coloured lights of one kind close together merge into one (add_coloured, drawn with the fire lights).
 * How: the call of gbh_DrawQuad (d3ddll, stdcall) in Sprite::Draw at 0x4BE458 (ebx = the Sprite) goes to our stub.
 * Explosion frames with a new picture ready are drawn by us through d3ddll's own Direct3D device (IDirect3DDevice3
 * at [[d3ddll+0x485E0]+0x28], DrawPrimitive of the same transformed vertices), every render state and the texture we
 * change put back afterwards, so d3ddll's own state caching stays right. Anything else goes to gbh_DrawQuad as
 * before (until a new picture is ready, the old frames with the fades). The lights: the call of Hud::DrawGui at
 * 0x45A61F (chained with fpscounter.c's hook) draws them first.
 *
 * On with GTA2 Manager > Video > "Smoother textures" (the same switch as the textures); GTA2_EXPLO=0 / 1 overrides it
 * for A/B tests, GTA2_FIRELIGHT=0 turns the lights off. Test mode: GTA2_TEST_EXPLODE=<type>[,<type>...] (19 item,
 * 20 large, 18 small, 5 molotov fire, 4 car fire) sets one off 2 blocks east of player 0 at tick 200 and every 200
 * ticks after it, the types in turn (GTA2_TEST_EXPLODE_DX=<blocks> moves it, 0 = on the player); GTA2_TEST_SHOTS=<folder>
 * adds screenshots at fixed times after each. GTA2_TEST_BURN=<ticks> sets player 0 on fire (Ped::SetOnFire) every
 * <ticks> from tick 300. */
#include "gta2online.h"
#include <math.h>
#include <string.h>

#define VA_QUAD_CALL  0x4BE458   /* FF 15 C4 52 59 00: call [0x5952C4] (gbh_DrawQuad) in Sprite::Draw 0x4BE060 */
#define VA_PDRAWQUAD  0x5952C4
#define VA_HUD_CALL   0x45A61F   /* call Hud::DrawGui 0x4CA440 (thiscall), maybe already fpscounter.c's hook */
#define VA_HUD        0x4CA440
#define VA_TEXCACHE   0x671978   /* TextureCache* */
#define VA_GETSPRTEX  0x4C2AC0   /* STexture* __thiscall TextureCache::GetSpriteTexture(type, sprite, palette type, remap) */
#define VA_OBJDEFS    0x665B40   /* object definitions*: +0x8CA4 = first sprite of definition 112 (explosions, fire) */
#define VA_OBJ5C      0x665788   /* Object_5C*: object manager */
#define VA_EXPLODE    0x485540   /* Object* __thiscall Object_5C::CreateExplosion(x, y, z, Ang16, kind, ped id) */
#define VA_GAME       0x5EB4FC
#define VA_SETONFIRE  0x435E90   /* void __thiscall Ped::SetOnFire(): bOnFire, attaches a fire object (197) to the Char */

#define SPR_OBJ    0x08          /* Object* for object sprites (type 1, 4, 5) */
#define OBJ_MODEL  0x18          /* Object: s32 model (object definition) */
#define OBJ_FIRE   197           /* the fire attached to a burning person (Char::DrawFlamesAndStartScreamTimer) */
#define OBJ_ROCKET 128           /* a rocket in flight (rocket_bullet) */
#define REL_ELECTRO0 175         /* electro gun arc particles: base+175..190 (4 pictures a step, 4 steps), additive */
#define REL_ELECTRO1 190
#define REL_FLASH0   197         /* muzzle flash: base+197 (car gun), 198..200 (a ped's gun, one per step), additive */
#define REL_FLASH1   200
#define SPR_ID     0x20          /* s16 instance id */
#define SPR_NUM    0x22          /* s16 sprite number within its type */
#define SPR_REMAP  0x24
#define SPR_TYPE   0x30
#define SPR_PAL    0x34
#define SPR_ZOOM   0x38
#define TEX_X      0x0C          /* STexture (d3ddll): u8 x, y in the 256-wide page; u16 width, height; page; palette */
#define TEX_Y      0x0D
#define TEX_W      0x0E
#define TEX_H      0x10
#define TEX_PAGE   0x14
#define TEX_PAL    0x18          /* WORD[512]: 256 solid colours, then 256 ARGB4444 for translucent drawing */

#define DF_SOLID   0x0080        /* d3ddll draw flags */
#define DF_ALPHA   0x0100        /* SRCALPHA / INVSRCALPHA */
#define DF_ADD     0x0200        /* ONE / ONE */
#define DF_DIFFUSE 0x2000        /* the vertex colours are used */

/* d3ddll.dll (the game's renderer) */
#define D3D_RVA_DRAWPRIM 0x31A4  /* A1 <&globals> ... 68 C4 01 00 00 6A 06: DrawPrimitive(TRIANGLEFAN, 0x1C4) in gbh_DrawQuad */
#define D3D_GLOB_DEVICE  0x28

typedef struct { float x, y, z, w; DWORD diff, spec; float u, v; } Vert;
typedef void (__stdcall *Quad_t)(int, void *, Vert *, int);
typedef void *(__thiscall *GetTex_t)(void *, int, int, int, int);
typedef void *(__thiscall *Explode_t)(void *, LONG, LONG, LONG, int, int, int);
typedef void (__fastcall *ThisNoArgs)(void *, void *);

BYTE *g_explo_spr;               /* the sprite Sprite::Draw is drawing (set by the stub) */
static BOOL g_on, g_lights_on, g_sprlog;
static DWORD g_qseq;             /* sprite quads drawn so far: which of two was drawn last */
static int g_uploading;
static volatile DWORD g_tick;
static int g_test_kinds[8], g_test_n, g_test_i RB_STATE, g_test_dx = 2, g_test_burn;
static DWORD g_ctick RB_STATE;          /* ticks, rollback state (restored with the game): the test events below */
static DWORD g_hud_next;         /* what the Hud::DrawGui call went to before us */
static struct { DWORD quads, faded, ours, misses, lights, srcs, embers, burning, hidden; } g_st;

int explo_uploading(void) { return g_uploading; }

/* ================================================================ Direct3D (d3ddll's device) */

#define VT(obj, i) ((*(void ***)(obj))[i])
typedef HRESULT (__stdcall *F1)(void *);
typedef HRESULT (__stdcall *F2)(void *, DWORD);
typedef HRESULT (__stdcall *F3)(void *, DWORD, DWORD);
typedef HRESULT (__stdcall *F4)(void *, DWORD, DWORD, DWORD);
typedef HRESULT (__stdcall *FP)(void *, void *);
typedef HRESULT (__stdcall *FIP)(void *, const void *, void **);
typedef HRESULT (__stdcall *FCreate)(void *, void *, void **, void *);
typedef HRESULT (__stdcall *FLock)(void *, RECT *, void *, DWORD, HANDLE);
typedef HRESULT (__stdcall *FDraw)(void *, DWORD, DWORD, void *, DWORD, DWORD);
enum { DEV_GETD3D = 11, DEV_GETRS = 21, DEV_SETRS = 22, DEV_DRAWPRIM = 28, DEV_GETTEX = 37, DEV_SETTEX = 38,
       DEV_GETTSS = 39, DEV_SETTSS = 40 };
enum { DD_CREATESURFACE = 6, SURF_LOCK = 25, SURF_UNLOCK = 32 };

static const GUID IID_DD4_ = { 0x9c59509a, 0x39bd, 0x11d1, { 0x8c, 0x4a, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5 } };
static const GUID IID_TEX2_ = { 0x93281502, 0x8cf8, 0x11d0, { 0x89, 0xab, 0x00, 0xa0, 0xc9, 0x05, 0x41, 0x29 } };

static void **g_glob_ptr;        /* d3ddll's pointer to its globals (from the code of gbh_DrawQuad) */
static void *g_dd4;              /* our reference to the DirectDraw object */
static BOOL g_d3d_bad;

static void *device(void)
{
    if (g_d3d_bad) return NULL;
    if (!g_glob_ptr) {
        BYTE *m = (BYTE *)GetModuleHandleA("d3ddll.dll");
        static const BYTE tail[7] = { 0x68, 0xC4, 0x01, 0x00, 0x00, 0x6A, 0x06 };
        if (!m || m[D3D_RVA_DRAWPRIM] != 0xA1 || memcmp(m + D3D_RVA_DRAWPRIM + 0x0D, tail, sizeof tail)) {
            g_d3d_bad = TRUE;
            gl_log("explo: unknown d3ddll.dll, new fire pictures and lights off");
            return NULL;
        }
        g_glob_ptr = *(void ***)(m + D3D_RVA_DRAWPRIM + 1);
    }
    BYTE *g = *(BYTE **)g_glob_ptr;
    return g ? *(void **)(g + D3D_GLOB_DEVICE) : NULL;
}

/* a 32-bit ARGB texture from pixels (w x h, 0xAARRGGBB); NULL if the card or driver says no */
static void *make_texture(const DWORD *px, int w, int h)
{
    void *dev = device();
    if (!dev) return NULL;
    if (!g_dd4) {
        void *d3d = NULL;
        if (FAILED(((FP)VT(dev, DEV_GETD3D))(dev, &d3d)) || !d3d) { g_d3d_bad = TRUE; return NULL; }
        HRESULT r = ((FIP)VT(d3d, 0))(d3d, &IID_DD4_, &g_dd4);
        ((F1)VT(d3d, 2))(d3d);
        if (FAILED(r) || !g_dd4) { g_dd4 = NULL; g_d3d_bad = TRUE; gl_log("explo: no IDirectDraw4 (%lx)", (unsigned long)r); return NULL; }
    }
    DWORD sd[0x7C / 4];
    memset(sd, 0, sizeof sd);
    sd[0] = 0x7C;
    sd[1] = 0x1 | 0x2 | 0x4 | 0x1000;              /* CAPS HEIGHT WIDTH PIXELFORMAT */
    sd[2] = (DWORD)h; sd[3] = (DWORD)w;
    sd[0x48 / 4] = 0x20; sd[0x4C / 4] = 0x40 | 0x1; /* DDPF_RGB | DDPF_ALPHAPIXELS */
    sd[0x54 / 4] = 32; sd[0x58 / 4] = 0xFF0000; sd[0x5C / 4] = 0xFF00; sd[0x60 / 4] = 0xFF; sd[0x64 / 4] = 0xFF000000u;
    sd[0x68 / 4] = 0x1000;                          /* DDSCAPS_TEXTURE */
    sd[0x6C / 4] = 0x10;                            /* DDSCAPS2_TEXTUREMANAGE */
    void *surf = NULL;
    HRESULT r = ((FCreate)VT(g_dd4, DD_CREATESURFACE))(g_dd4, sd, &surf, NULL);
    if (FAILED(r) || !surf) {
        sd[0x6C / 4] = 0;                           /* no texture management: plain video memory */
        r = ((FCreate)VT(g_dd4, DD_CREATESURFACE))(g_dd4, sd, &surf, NULL);
        if (FAILED(r) || !surf) { static int w_; if (w_++ < 3) gl_log("explo: texture %dx%d not made (%lx)", w, h, (unsigned long)r); return NULL; }
    }
    DWORD ld[0x7C / 4];
    memset(ld, 0, sizeof ld);
    ld[0] = 0x7C;
    if (SUCCEEDED(((FLock)VT(surf, SURF_LOCK))(surf, NULL, ld, 0x1 /* WAIT */, NULL))) {
        BYTE *dst = (BYTE *)(ULONG_PTR)ld[0x24 / 4];
        LONG pitch = (LONG)ld[0x10 / 4];
        for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * pitch, px + (size_t)y * w, (size_t)w * 4);
        ((FP)VT(surf, SURF_UNLOCK))(surf, NULL);
    }
    void *tex = NULL;
    r = ((FIP)VT(surf, 0))(surf, &IID_TEX2_, &tex);
    ((F1)VT(surf, 2))(surf);                         /* the texture interface keeps the surface */
    if (FAILED(r)) { gl_log("explo: no IDirect3DTexture2 (%lx)", (unsigned long)r); return NULL; }
    return tex;
}

/* render states and texture stage states we change; saved before our quads, put back after them */
static const DWORD g_rs[] = { 7 /* ZENABLE */, 14 /* ZWRITEENABLE */, 15 /* ALPHATESTENABLE */, 19 /* SRCBLEND */,
                              20 /* DESTBLEND */, 22 /* CULLMODE */, 27 /* ALPHABLENDENABLE */, 28 /* FOGENABLE */,
                              29 /* SPECULARENABLE */, 41 /* COLORKEYENABLE */ };
static const DWORD g_tss[] = { 1, 2, 3, 4, 5, 6, 13, 14, 16, 17, 18 };   /* COLOROP..ALPHAARG2, ADDRESSU/V, MAG/MIN/MIPFILTER */
#define NRS  (sizeof g_rs / sizeof g_rs[0])
#define NTSS (sizeof g_tss / sizeof g_tss[0])
static struct { DWORD rs[NRS], tss[NTSS]; void *tex; } g_saved;

static void save_state(void *dev)
{
    typedef HRESULT (__stdcall *GetRS_t)(void *, DWORD, DWORD *);
    typedef HRESULT (__stdcall *GetTSS_t)(void *, DWORD, DWORD, DWORD *);
    typedef HRESULT (__stdcall *GetTex_t2)(void *, DWORD, void **);
    for (unsigned i = 0; i < NRS; i++) { g_saved.rs[i] = 0; ((GetRS_t)VT(dev, DEV_GETRS))(dev, g_rs[i], &g_saved.rs[i]); }
    for (unsigned i = 0; i < NTSS; i++) { g_saved.tss[i] = 0; ((GetTSS_t)VT(dev, DEV_GETTSS))(dev, 0, g_tss[i], &g_saved.tss[i]); }
    g_saved.tex = NULL;
    ((GetTex_t2)VT(dev, DEV_GETTEX))(dev, 0, &g_saved.tex);
}

static void restore_state(void *dev)
{
    for (unsigned i = 0; i < NRS; i++) ((F3)VT(dev, DEV_SETRS))(dev, g_rs[i], g_saved.rs[i]);
    for (unsigned i = 0; i < NTSS; i++) ((F4)VT(dev, DEV_SETTSS))(dev, 0, g_tss[i], g_saved.tss[i]);
    ((F3)VT(dev, DEV_SETTEX))(dev, 0, (DWORD)(ULONG_PTR)g_saved.tex);
    if (g_saved.tex) ((F1)VT(g_saved.tex, 2))(g_saved.tex);
    g_saved.tex = NULL;
}

enum { BL_ADD, BL_ALPHA, BL_LIGHT };

/* our state for one kind of quad: texture times vertex colour, bilinear, no z, the given blending */
static void set_ours(void *dev, void *tex, int blend)
{
    F3 rs = (F3)VT(dev, DEV_SETRS);
    F4 ts = (F4)VT(dev, DEV_SETTSS);
    rs(dev, 7, 0); rs(dev, 14, 0); rs(dev, 15, 0); rs(dev, 22, 1 /* CULL_NONE */); rs(dev, 28, 0); rs(dev, 29, 0); rs(dev, 41, 0);
    rs(dev, 27, 1);
    if (blend == BL_ADD) { rs(dev, 19, 2 /* ONE */); rs(dev, 20, 2 /* ONE */); }
    else if (blend == BL_ALPHA) { rs(dev, 19, 5 /* SRCALPHA */); rs(dev, 20, 6 /* INVSRCALPHA */); }
    else { rs(dev, 19, 9 /* DESTCOLOR */); rs(dev, 20, 2 /* ONE */); }
    ts(dev, 0, 1, 4 /* MODULATE */); ts(dev, 0, 2, 2 /* TEXTURE */); ts(dev, 0, 3, 0 /* DIFFUSE */);
    ts(dev, 0, 4, 4 /* MODULATE */); ts(dev, 0, 5, 2); ts(dev, 0, 6, 0);
    ts(dev, 0, 13, 3 /* CLAMP */); ts(dev, 0, 14, 3);
    ts(dev, 0, 16, 2 /* LINEAR */); ts(dev, 0, 17, 2 /* LINEAR */); ts(dev, 0, 18, 1 /* NONE */);
    ((F3)VT(dev, DEV_SETTEX))(dev, 0, (DWORD)(ULONG_PTR)tex);
}

static void draw_fan(void *dev, Vert *v)
{
    ((FDraw)VT(dev, DEV_DRAWPRIM))(dev, 6 /* TRIANGLEFAN */, 0x1C4, v, 4, 8);
}

/* ================================================================ new fireball pictures */

#define SETS    2                /* explosion sprite sets: base+20 and base+56 */
#define FRAMES  16
typedef struct {
    volatile LONG state;         /* 0 none, 1 queued, 2 pixels ready, 3 texture made, 4 failed */
    int sw, sh;                  /* source size */
    WORD *src;                   /* ARGB4444 source pixels (copied on the game thread) */
    int w, h;                    /* our size */
    DWORD *px;                   /* our pixels (worker) */
    void *tex;                   /* IDirect3DTexture2 */
} Pic;
static Pic g_pic[SETS][FRAMES];
static HANDLE g_work_ev;
static volatile LONG g_queued;

/* value noise, 3D, with a smooth curve; hash of the lattice corner */
static float lattice(int x, int y, int z)
{
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)z * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

static float vnoise(float x, float y, float z)
{
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
    float fx = x - xi, fy = y - yi, fz = z - zi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    float r[2];
    for (int k = 0; k < 2; k++) {
        float a = lattice(xi, yi, zi + k), b = lattice(xi + 1, yi, zi + k);
        float c = lattice(xi, yi + 1, zi + k), d = lattice(xi + 1, yi + 1, zi + k);
        float ab = a + (b - a) * fx, cd = c + (d - c) * fx;
        r[k] = ab + (cd - ab) * fy;
    }
    return r[0] + (r[1] - r[0]) * fz;
}

static float fbm(float x, float y, float z, int oct)
{
    float s = 0, amp = 0.5f, norm = 0;
    for (int i = 0; i < oct; i++) {
        s += vnoise(x, y, z) * amp;
        norm += amp;
        x = x * 2.03f + 17.1f; y = y * 2.03f + 5.3f; z = z * 1.7f;
        amp *= 0.5f;
    }
    return s / norm;
}

static void cubic_w(float t, float *w)
{
    float t2 = t * t, t3 = t2 * t;
    w[0] = 0.5f * (-t3 + 2 * t2 - t); w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
    w[2] = 0.5f * (-3 * t3 + 4 * t2 + t); w[3] = 0.5f * (t3 - t2);
}

/* separable resample of a premultiplied RGBA float picture (sw x sh) to (w x h), Catmull-Rom */
static float *resample(const float *in, int sw, int sh, int w, int h)
{
    float *tmp = malloc((size_t)w * sh * 4 * sizeof *tmp), *out = malloc((size_t)w * h * 4 * sizeof *out);
    if (!tmp || !out) { free(tmp); free(out); return NULL; }
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < w; x++) {
            float fx = (x + 0.5f) * sw / w - 0.5f, wt[4];
            int x0 = (int)floorf(fx);
            cubic_w(fx - x0, wt);
            float acc[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                int xx = x0 - 1 + i; if (xx < 0) xx = 0; if (xx >= sw) xx = sw - 1;
                const float *q = &in[((size_t)y * sw + xx) * 4];
                for (int c = 0; c < 4; c++) acc[c] += q[c] * wt[i];
            }
            memcpy(&tmp[((size_t)y * w + x) * 4], acc, sizeof acc);
        }
    for (int y = 0; y < h; y++) {
        float fy = (y + 0.5f) * sh / h - 0.5f, wt[4];
        int y0 = (int)floorf(fy);
        cubic_w(fy - y0, wt);
        for (int x = 0; x < w; x++) {
            float acc[4] = { 0, 0, 0, 0 };
            for (int j = 0; j < 4; j++) {
                int yy = y0 - 1 + j; if (yy < 0) yy = 0; if (yy >= sh) yy = sh - 1;
                const float *q = &tmp[((size_t)yy * w + x) * 4];
                for (int c = 0; c < 4; c++) acc[c] += q[c] * wt[j];
            }
            for (int c = 0; c < 4; c++) out[((size_t)y * w + x) * 4 + c] = acc[c] < 0 ? 0 : acc[c];
        }
    }
    free(tmp);
    return out;
}

/* box blur, 3 passes (about a Gaussian), radius r, on all 4 channels */
static void blur(float *p, int w, int h, int r)
{
    if (r < 1) return;
    float *line = malloc((size_t)(w > h ? w : h) * 4 * sizeof *line);
    if (!line) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {               /* rows */
            float *row = &p[(size_t)y * w * 4], acc[4] = { 0, 0, 0, 0 };
            for (int i = -r; i <= r; i++) { int xx = i < 0 ? 0 : i >= w ? w - 1 : i; for (int c = 0; c < 4; c++) acc[c] += row[xx * 4 + c]; }
            for (int x = 0; x < w; x++) {
                for (int c = 0; c < 4; c++) line[x * 4 + c] = acc[c] / (2 * r + 1);
                int xo = x - r < 0 ? 0 : x - r, xi = x + r + 1 >= w ? w - 1 : x + r + 1;
                for (int c = 0; c < 4; c++) acc[c] += row[xi * 4 + c] - row[xo * 4 + c];
            }
            memcpy(row, line, (size_t)w * 4 * sizeof *line);
        }
        for (int x = 0; x < w; x++) {               /* columns */
            float acc[4] = { 0, 0, 0, 0 };
            for (int i = -r; i <= r; i++) { int yy = i < 0 ? 0 : i >= h ? h - 1 : i; for (int c = 0; c < 4; c++) acc[c] += p[((size_t)yy * w + x) * 4 + c]; }
            for (int y = 0; y < h; y++) {
                for (int c = 0; c < 4; c++) line[y * 4 + c] = acc[c] / (2 * r + 1);
                int yo = y - r < 0 ? 0 : y - r, yi = y + r + 1 >= h ? h - 1 : y + r + 1;
                for (int c = 0; c < 4; c++) acc[c] += p[((size_t)yi * w + x) * 4 + c] - p[((size_t)yo * w + x) * 4 + c];
            }
            for (int y = 0; y < h; y++) for (int c = 0; c < 4; c++) p[((size_t)y * w + x) * 4 + c] = line[y * 4 + c];
        }
    }
    free(line);
}

/* one new picture from one original frame (worker thread) */
static void build_pic(Pic *pc, int set, int frame)
{
    int sw = pc->sw, sh = pc->sh;
    BOOL solid = frame < 2;
    int w = solid ? 256 : 512, h = solid ? 256 : 512;
    float *in = malloc((size_t)sw * sh * 4 * sizeof *in);
    if (!in) { pc->state = 4; return; }
    for (int i = 0; i < sw * sh; i++) {             /* ARGB4444 -> premultiplied float */
        WORD v = pc->src[i];
        float a = solid ? ((v >> 12) & 15) / 15.0f : 1.0f;   /* additive frames: the alpha is not used, colour as it is */
        in[i * 4 + 0] = ((v >> 8) & 15) / 15.0f * a;
        in[i * 4 + 1] = ((v >> 4) & 15) / 15.0f * a;
        in[i * 4 + 2] = (v & 15) / 15.0f * a;
        in[i * 4 + 3] = a;
    }
    float *b = resample(in, sw, sh, w, h);
    free(in);
    if (!b) { pc->state = 4; return; }
    blur(b, w, h, w / sw / 2);                          /* the 4-bit steps and the old pixel grid go */
    DWORD *out = malloc((size_t)w * h * sizeof *out);
    if (!out) { free(b); pc->state = 4; return; }
    float t = frame * 0.23f + set * 7.7f;           /* the detail moves on from frame to frame */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float *q = &b[((size_t)y * w + x) * 4];
            float u = (float)x / w, v = (float)y / h;
            /* turbulent flame detail: fractal noise sampled through another noise (domain warping) */
            float wx = fbm(u * 3.0f + 1.7f, v * 3.0f + 9.2f, t, 3), wy = fbm(u * 3.0f + 8.3f, v * 3.0f + 2.8f, t, 3);
            float n = fbm(u * 9.0f + (wx - 0.5f) * 1.8f, v * 9.0f + (wy - 0.5f) * 1.8f, t * 1.3f, 5);
            n = (n - 0.5f) * 2.2f;                  /* about -1..1, average 0 */
            float r = q[0], g = q[1], bl = q[2], a = q[3];
            float lum = 0.3f * r + 0.5f * g + 0.2f * bl;
            if (solid) lum = a > 0 ? lum / a : 0;
            float amount = 4 * lum * (1 - lum);     /* most detail in the flames, little in the white core and the dark edge */
            if (amount < 0.15f) amount = 0.15f;
            float k = 1 + n * 0.7f * amount;
            if (k < 0) k = 0;
            r *= k; g *= k; bl *= k;
            if (solid) a = a * (1 + n * 0.5f * (1 - a) * 2);   /* a ragged outline */
            if (a > 1) a = 1;
            if (a < 0) a = 0;
            float m = r > g ? (r > bl ? r : bl) : (g > bl ? g : bl);
            float ref = solid ? (a > 0 ? a : 1) : 1;
            if (m > ref) {                          /* too bright for a channel: towards white-hot, same light in all */
                float ex = (m - ref) * 0.5f, sum = r + g + bl;
                r += ex; g += ex; bl += ex;
                float sc = sum / (r + g + bl);
                r *= sc; g *= sc; bl *= sc;
            }
            float ia = solid ? (a > 0.004f ? 1 / a : 0) : 1;
            int R = (int)(r * ia * 255 + 0.5f), G = (int)(g * ia * 255 + 0.5f), B = (int)(bl * ia * 255 + 0.5f);
            int A = solid ? (int)(a * 255 + 0.5f) : 255;
            if (R > 255) R = 255;
            if (G > 255) G = 255;
            if (B > 255) B = 255;
            out[(size_t)y * w + x] = (DWORD)A << 24 | (DWORD)R << 16 | (DWORD)G << 8 | (DWORD)B;
        }
    free(b);
    pc->w = w; pc->h = h; pc->px = out;
    InterlockedExchange(&pc->state, 2);
}

static DWORD WINAPI worker(void *arg)
{
    for (;;) {
        WaitForSingleObject(g_work_ev, INFINITE);
        for (int s = 0; s < SETS; s++)
            for (int f = 0; f < FRAMES; f++)
                if (g_pic[s][f].state == 1) build_pic(&g_pic[s][f], s, f);
    }
    return 0;
}

/* copy the original pictures of all frames (game thread) and hand them to the worker */
static void queue_pics(int type, int pal, int remap)
{
    BYTE *defs = *(BYTE **)VA_OBJDEFS;
    void *cache = *(void **)VA_TEXCACHE;
    if (!defs || !cache || g_queued) return;
    int base = *(short *)(defs + 0x8CA4), n = 0;
    static const int rel0[SETS] = { 20, 56 };
    for (int s = 0; s < SETS; s++)
        for (int f = 0; f < FRAMES; f++) {
            Pic *pc = &g_pic[s][f];
            if (pc->state) continue;
            BYTE *t = ((GetTex_t)VA_GETSPRTEX)(cache, type, base + rel0[s] + f, pal, remap);
            if (!t) continue;
            BYTE *page = *(BYTE **)(t + TEX_PAGE);
            WORD *palt = *(WORD **)(t + TEX_PAL);
            int w = *(WORD *)(t + TEX_W), h = *(WORD *)(t + TEX_H);
            if (!page || !palt || w < 4 || h < 4 || w > 256 || h > 256 || t[TEX_X] + w > 256) continue;
            pc->src = malloc((size_t)w * h * sizeof *pc->src);
            if (!pc->src) continue;
            const BYTE *p = page + t[TEX_Y] * 256 + t[TEX_X];
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) pc->src[y * w + x] = palt[256 + p[y * 256 + x]];
            pc->sw = w; pc->sh = h;
            pc->state = 1;
            n++;
        }
    if (n) {
        g_queued = 1;
        gl_log("explo: making %d new fireball pictures", n);
        SetEvent(g_work_ev);
    }
}

static void *pic_tex(int set, int f)
{
    Pic *pc = &g_pic[set][f];
    if (pc->state == 3) return pc->tex;
    if (pc->state != 2) return NULL;
    pc->tex = make_texture(pc->px, pc->w, pc->h);
    free(pc->px); pc->px = NULL;
    free(pc->src); pc->src = NULL;
    InterlockedExchange(&pc->state, pc->tex ? 3 : 4);
    static int logged;
    if (pc->tex && logged++ < 2) gl_log("explo: new fireball picture %d/%d in use (%dx%d, 32-bit)", set, f, pc->w, pc->h);
    return pc->tex;
}

/* ================================================================ lights */

#define MAX_SRC     256
#define MAX_LIGHTS  24
typedef struct { float x, y, r, i, m; int ember; float bx0, by0, bx1, by1; DWORD seq, col; } Light;   /* centre, fire size, strength, reach in fire sizes;
                                                             * ember: 1 a cigarette tip (small steady red glow),
                                                             * 2 a burning person (a bright torch), 4 a coloured light
                                                             * (muzzle flash, electro arc, rocket: radius r, colour col) */
static Light g_src[MAX_SRC];                     /* this frame's fire */
static int g_nsrc;
static void *g_light_tex, *g_ember_tex;
static BOOL g_light_failed, g_ember_failed;

static void add_source(const Vert *v, float strength, float reach)
{
    if (g_nsrc >= MAX_SRC || strength <= 0) return;
    float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
    for (int i = 1; i < 4; i++) {
        if (v[i].x < x0) x0 = v[i].x;
        if (v[i].x > x1) x1 = v[i].x;
        if (v[i].y < y0) y0 = v[i].y;
        if (v[i].y > y1) y1 = v[i].y;
    }
    float size = (x1 - x0) > (y1 - y0) ? (x1 - x0) : (y1 - y0);
    if (size < 1) return;
    Light *l = &g_src[g_nsrc++];
    l->x = (x0 + x1) / 2; l->y = (y0 + y1) / 2; l->r = size; l->i = strength; l->m = reach; l->ember = 0;
    g_st.srcs++;
}

/* the glowing tip of the player's cigarette (idle animation): a 1-texel red sprite; it lights the ground around it
 * exactly while it is drawn, so the glow comes and goes with the tip */
static void add_ember(const Vert *v, int tex_w, float strength)
{
    if (g_nsrc >= MAX_SRC || strength <= 0.05f) return;
    float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
    for (int i = 1; i < 4; i++) {
        if (v[i].x < x0) x0 = v[i].x;
        if (v[i].x > x1) x1 = v[i].x;
        if (v[i].y < y0) y0 = v[i].y;
        if (v[i].y > y1) y1 = v[i].y;
    }
    float texel = ((x1 - x0) > (y1 - y0) ? (x1 - x0) : (y1 - y0)) / (tex_w > 0 ? tex_w : 1);
    if (texel < 0.5f) return;
    float rad = texel * 20;                         /* a little more than a ped wide around the tip */
    if (rad < 18) rad = 18;
    if (rad > 220) rad = 220;
    Light *l = &g_src[g_nsrc++];
    l->x = (x0 + x1) / 2; l->y = (y0 + y1) / 2; l->r = rad; l->i = strength > 1 ? 1 : strength; l->m = 1; l->ember = 1;
    l->bx0 = x0; l->by0 = y0; l->bx1 = x1; l->by1 = y1; l->seq = g_qseq;
    g_st.embers++;
}

/* a coloured light at a sprite: muzzle flash, electro arc, rocket. Its reach is given in blocks (64 texels of the
 * sprite's own scale, so it follows the zoom and the resolution); the colour is the light at full strength */
#define COL_FLASH    0xFFD7A0u   /* muzzle flash: warm white */
#define COL_ELECTRO  0xA08CFFu   /* electro gun arcs: violet blue, the colour of the arcs */
#define COL_ROCKET   0xFFC890u   /* a rocket's exhaust */
static struct { DWORD flash, electro, rocket; } g_cst;
static DWORD rgb(float k, int r, int g, int b);
static void add_coloured(const Vert *v, const BYTE *tex, float blocks, float strength, DWORD col)
{
    if (g_nsrc >= MAX_SRC || strength <= 0.02f || !tex) return;
    int tw = *(WORD *)(tex + TEX_W), th = *(WORD *)(tex + TEX_H);
    if (tw <= 0 || th <= 0) return;
    float e1 = sqrtf((v[1].x - v[0].x) * (v[1].x - v[0].x) + (v[1].y - v[0].y) * (v[1].y - v[0].y));
    float e2 = sqrtf((v[3].x - v[0].x) * (v[3].x - v[0].x) + (v[3].y - v[0].y) * (v[3].y - v[0].y));
    float texel = (e1 + e2) / (float)(tw + th);     /* screen pixels per texel, whatever the rotation */
    if (texel < 0.2f) return;
    float rad = blocks * 64 * texel;
    if (rad > 900) rad = 900;
    Light *l = &g_src[g_nsrc++];
    l->x = (v[0].x + v[1].x + v[2].x + v[3].x) / 4; l->y = (v[0].y + v[1].y + v[2].y + v[3].y) / 4;
    l->r = rad; l->i = strength > 1 ? 1 : strength; l->m = 1; l->ember = 4; l->col = col;
}

static void make_light_tex(void)
{
    enum { N = 256 };
    DWORD *px = malloc(N * N * sizeof *px);
    if (!px) { g_light_failed = TRUE; return; }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float dx = (x + 0.5f) / N * 2 - 1, dy = (y + 0.5f) / N * 2 - 1, d = sqrtf(dx * dx + dy * dy);
            float f = d >= 1 ? 0 : (1 - d) * (1 - d) * 1.3f;   /* brightest at the fire, fading out softly, no edge */
            if (f > 1) f = 1;
            int c = (int)(f * 255 + 0.5f);
            px[y * N + x] = 0xFF000000u | (DWORD)c * 0x010101u;
        }
    g_light_tex = make_texture(px, N, N);
    free(px);
    if (!g_light_tex) g_light_failed = TRUE;
}

static void make_ember_tex(void)                    /* full in the middle (the tip lights what is right under it) */
{
    enum { N = 64 };
    DWORD *px = malloc(N * N * sizeof *px);
    if (!px) { g_ember_failed = TRUE; return; }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float dx = (x + 0.5f) / N * 2 - 1, dy = (y + 0.5f) / N * 2 - 1, d = sqrtf(dx * dx + dy * dy);
            float f = d >= 1 ? 0 : powf(1 - d, 1.6f);
            int c = (int)(f * 255 + 0.5f);
            px[y * N + x] = 0xFF000000u | (DWORD)c * 0x010101u;
        }
    g_ember_tex = make_texture(px, N, N);
    free(px);
    if (!g_ember_tex) g_ember_failed = TRUE;
}

static float flicker(float t, int k)
{
    return 0.82f + 0.18f * vnoise(t * 9.0f, (float)k * 3.1f, 0.5f) + 0.06f * (vnoise(t * 23.0f, (float)k * 1.7f, 4.5f) - 0.5f);
}

/* the lights of this frame's fire, drawn over the finished world before the HUD (fires near the ground are drawn
 * between the map tiles, so a light drawn earlier would be covered); the light is brightest at the fire and fades out */
/* the peds drawn this frame (sprite type 3): an ember under an opaque texel of one of them is hidden */
#define MAX_PEDQ 1024
typedef struct { Vert v[4]; BYTE *tex; DWORD seq; } PedQuad;      /* tex NULL: cigarette smoke (covers all its quad) */
static PedQuad g_pedq[MAX_PEDQ];
static int g_npedq;

static int g_pedq_max, g_pedq_over;

/* test (GTA2_TEST_SPRLOG=1): every sprite quad of the frame, to see what is drawn over the cigarette tip */
typedef struct { float x0, y0, x1, y1; short type, num; int flags, tw, th; } AnyQuad;
static AnyQuad g_anyq[2048];
static int g_nanyq;

static void note_any(BYTE *spr, int flags, BYTE *tex, const Vert *v)
{
    if (g_nanyq >= 2048 || !spr || !tex) return;
    AnyQuad *a = &g_anyq[g_nanyq++];
    a->x0 = a->x1 = v[0].x; a->y0 = a->y1 = v[0].y;
    for (int i = 1; i < 4; i++) {
        if (v[i].x < a->x0) a->x0 = v[i].x;
        if (v[i].x > a->x1) a->x1 = v[i].x;
        if (v[i].y < a->y0) a->y0 = v[i].y;
        if (v[i].y > a->y1) a->y1 = v[i].y;
    }
    a->type = (short)*(int *)(spr + SPR_TYPE); a->num = *(short *)(spr + SPR_NUM); a->flags = flags;
    a->tw = *(WORD *)(tex + TEX_W); a->th = *(WORD *)(tex + TEX_H);
}

static void note_ped(void *tex, const Vert *v)
{
    if (g_npedq >= MAX_PEDQ) { g_pedq_over++; return; }
    PedQuad *p = &g_pedq[g_npedq++];
    memcpy(p->v, v, sizeof p->v);
    p->seq = g_qseq;
    p->tex = tex;
}

/* is screen point (x, y) on an opaque texel of quad p? The quad is a parallelogram (v0, v1, v3), its u / v run
 * linearly over it; normalised to the sprite's own range they give the texel, whatever the rotation or flip */
static BOOL ped_covers(const PedQuad *p, float x, float y)
{
    const Vert *v = p->v;
    float ax = v[1].x - v[0].x, ay = v[1].y - v[0].y, bx = v[3].x - v[0].x, by = v[3].y - v[0].y;
    float det = ax * by - ay * bx;
    if (det > -1e-3f && det < 1e-3f) return FALSE;
    float dx = x - v[0].x, dy = y - v[0].y;
    float s = (dx * by - dy * bx) / det, t = (ax * dy - ay * dx) / det;
    if (s < 0 || s >= 1 || t < 0 || t >= 1) return FALSE;
    if (!p->tex) return TRUE;                       /* the smoke puff in front of the tip */
    float u = v[0].u + s * (v[1].u - v[0].u) + t * (v[3].u - v[0].u);
    float w = v[0].v + s * (v[1].v - v[0].v) + t * (v[3].v - v[0].v);
    float u0 = v[0].u, u1 = v[0].u, w0 = v[0].v, w1 = v[0].v;
    for (int i = 1; i < 4; i++) {
        if (v[i].u < u0) u0 = v[i].u;
        if (v[i].u > u1) u1 = v[i].u;
        if (v[i].v < w0) w0 = v[i].v;
        if (v[i].v > w1) w1 = v[i].v;
    }
    if (u1 - u0 < 1e-6f || w1 - w0 < 1e-6f) return FALSE;
    BYTE *t_ = p->tex, *page = *(BYTE **)(t_ + TEX_PAGE);
    int tw = *(WORD *)(t_ + TEX_W), th = *(WORD *)(t_ + TEX_H);
    if (!page || tw <= 0 || th <= 0 || tw > 256 || th > 256 || t_[TEX_X] + tw > 256) return FALSE;
    int tx = (int)((u - u0) / (u1 - u0) * tw), ty = (int)((w - w0) / (w1 - w0) * th);
    if (tx < 0) tx = 0;
    if (tx >= tw) tx = tw - 1;
    if (ty < 0) ty = 0;
    if (ty >= th) ty = th - 1;
    return page[(t_[TEX_Y] + ty) * 256 + t_[TEX_X] + tx] != 0;
}

/* does the tip show a red pixel? It is drawn over the ped, but it is often smaller than a pixel (at 640x480 about
 * 0.7 px): it lights only the pixels whose centre (integer coordinates, top-left rule) lies in its box, and during the
 * inhale its box often holds none. A pixel under a smoke puff is not red either. Glow only with a red pixel left. */
static BOOL ember_hidden(const Light *l)
{
    BOOL hid = TRUE;
    int px0 = (int)ceilf(l->bx0), py0 = (int)ceilf(l->by0);
    for (int py = py0; py < l->by1 && py < py0 + 8 && hid; py++)
        for (int px = px0; px < l->bx1 && px < px0 + 8 && hid; px++) {
            BOOL smoke = FALSE;
            for (int i = 0; i < g_npedq && !smoke; i++)
                if (!g_pedq[i].tex && g_pedq[i].seq > l->seq && ped_covers(&g_pedq[i], (float)px, (float)py)) smoke = TRUE;   /* drawn after the tip */
            if (!smoke) hid = FALSE;
        }
    if (g_sprlog) {                                 /* test: the nearest ped quad, every 10 ticks */
        static DWORD last;
        if (g_tick - last >= 10) {
            last = g_tick;
            int best = -1;
            float bd = 1e9f;
            for (int i = 0; i < g_npedq; i++) {
                if (!g_pedq[i].tex) continue;
                float cx = (g_pedq[i].v[0].x + g_pedq[i].v[2].x) / 2 - l->x, cy = (g_pedq[i].v[0].y + g_pedq[i].v[2].y) / 2 - l->y;
                if (cx * cx + cy * cy < bd) { bd = cx * cx + cy * cy; best = i; }
            }
            if (best >= 0) {
                const Vert *v = g_pedq[best].v;
                gl_log("sprlog: t%lu tip %.1f,%.1f %s; %d ped quads; nearest %.1f,%.1f %.1f,%.1f %.1f,%.1f %.1f,%.1f uv %.3f,%.3f %.3f,%.3f %.3f,%.3f %.3f,%.3f",
                       g_tick, l->x, l->y, hid ? "hidden" : "shown", g_npedq, v[0].x, v[0].y, v[1].x, v[1].y, v[2].x, v[2].y,
                       v[3].x, v[3].y, v[0].u, v[0].v, v[1].u, v[1].v, v[2].u, v[2].v, v[3].u, v[3].v);
            } else gl_log("sprlog: t%lu tip %.1f,%.1f %s; no ped quads", g_tick, l->x, l->y, hid ? "hidden" : "shown");
            for (int i = 0; i < g_nanyq; i++) {
                const AnyQuad *a = &g_anyq[i];
                if (l->x < a->x0 - 2 || l->x > a->x1 + 2 || l->y < a->y0 - 2 || l->y > a->y1 + 2) continue;
                gl_log("sprlog: t%lu   over tip: #%d type %d num %d flags %x %dx%d box %.1f,%.1f-%.1f,%.1f", g_tick, i,
                       a->type, a->num, a->flags, a->tw, a->th, a->x0, a->y0, a->x1, a->y1);
            }
            for (int i = 0; i < g_npedq; i++) {   /* the opacity of the ped quads around the tip, 5x5 screen px */
                if (!g_pedq[i].tex) continue;
                char m[40];
                int k = 0;
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -2; dx <= 2; dx++) m[k++] = ped_covers(&g_pedq[i], l->x + dx, l->y + dy) ? '#' : '.';
                    m[k++] = '/';
                }
                m[k] = 0;
                if (strchr(m, '#')) gl_log("sprlog: t%lu   ped quad %d around tip %s", g_tick, i, m);
            }
        }
    }
    return hid;
}

static void draw_lights(void)
{
    int n = g_nsrc;
    Light *src = g_src;
    g_nsrc = 0;
    for (int i = 0; i < n; i++)                     /* a cigarette tip under the smoke gives no light */
        if (src[i].ember == 1 && ember_hidden(&src[i])) { src[i].ember = 3; g_st.hidden++; }
    if (g_npedq > g_pedq_max) g_pedq_max = g_npedq;
    g_npedq = 0;
    g_nanyq = 0;
    if (!g_lights_on || !n) return;
    if (!g_light_tex && !g_light_failed) make_light_tex();
    if (!g_light_tex) return;
    BOOL embers = FALSE, burning = FALSE, coloured = FALSE;
    /* merge: a source inside an existing light's half radius joins it */
    Light L[MAX_LIGHTS];
    int nl = 0;
    for (int i = 0; i < n; i++) {
        const Light *s = &src[i];
        int j;
        if (s->ember == 3) continue;                /* a hidden cigarette tip */
        if (s->ember == 4) { coloured = TRUE; continue; }   /* flashes, arcs, rockets: drawn on their own below */
        if (s->ember == 1) { embers = TRUE; continue; }  /* drawn on their own, after the fire */
        if (s->ember == 2) { burning = TRUE; continue; }
        for (j = 0; j < nl; j++) {
            float dx = s->x - L[j].x, dy = s->y - L[j].y, rr = (L[j].r > s->r ? L[j].r : s->r) * 0.6f;
            if (dx * dx + dy * dy < rr * rr) break;
        }
        if (j < nl) {
            float wsum = L[j].i + s->i;
            L[j].x = (L[j].x * L[j].i + s->x * s->i) / wsum;
            L[j].y = (L[j].y * L[j].i + s->y * s->i) / wsum;
            float hi = L[j].r > s->r ? L[j].r : s->r;
            L[j].r = hi * 1.04f < hi + s->r * 0.15f ? hi * 1.04f : hi + s->r * 0.15f;
            L[j].i = 1 - (1 - L[j].i) * (1 - s->i);  /* saturates towards 1 */
            if (s->m > L[j].m) L[j].m = s->m;
        } else if (nl < MAX_LIGHTS) {
            L[nl++] = *s;
        }
    }
    void *dev = device();
    if (!dev) return;
    save_state(dev);
    set_ours(dev, g_light_tex, BL_LIGHT);
    float t = GetTickCount() / 1000.0f;
    for (int j = 0; j < nl; j++) {
        Light *l = &L[j];
        float rad = l->r * l->m;
        float k = 0.8f * l->i * flicker(t, (int)(l->x / 64) * 31 + (int)(l->y / 64));
        if (k > 1) k = 1;
        int R = (int)(255 * k), G = (int)(150 * k), B = (int)(60 * k);   /* warm fire colour */
        DWORD c = 0xFF000000u | (DWORD)R << 16 | (DWORD)G << 8 | (DWORD)B;
        Vert v[4] = {
            { l->x - rad, l->y - rad, 0, 1, c, 0, 0, 0 }, { l->x + rad, l->y - rad, 0, 1, c, 0, 1, 0 },
            { l->x + rad, l->y + rad, 0, 1, c, 0, 1, 1 }, { l->x - rad, l->y + rad, 0, 1, c, 0, 0, 1 } };
        draw_fan(dev, v);
        g_st.lights++;
    }
    if ((embers || burning) && !g_ember_tex && !g_ember_failed) make_ember_tex();
    if (burning) {
        /* a burning person: a bright torch, also in daylight. Twice the fire light at full strength (what is under
         * it gets up to about 3x brighter, warm), then an additive orange halo that shows on light surfaces too
         * (multiplying a nearly white street changes little). Several pieces of one burning person: one light each,
         * close ones merge first so a person does not get brighter for having more flame sprites */
        Light B[MAX_LIGHTS];
        int nb = 0;
        for (int i = 0; i < n; i++) {
            const Light *s = &src[i];
            if (s->ember != 2) continue;
            int j;
            for (j = 0; j < nb; j++) {
                float dx = s->x - B[j].x, dy = s->y - B[j].y, rr = (B[j].r > s->r ? B[j].r : s->r);
                if (dx * dx + dy * dy < rr * rr) break;
            }
            if (j < nb) { if (s->r > B[j].r) B[j].r = s->r; }
            else if (nb < MAX_LIGHTS) B[nb++] = *s;
        }
        for (int pass = 0; pass < 3; pass++) {
            if (pass == 2 && !g_ember_tex) break;
            set_ours(dev, pass < 2 ? g_light_tex : g_ember_tex, pass < 2 ? BL_LIGHT : BL_ADD);
            for (int j = 0; j < nb; j++) {
                Light *l = &B[j];
                float fl = flicker(t, (int)(l->x / 64) * 31 + (int)(l->y / 64) + 7);
                float rad = pass < 2 ? l->r * l->m : l->r * 2.6f;
                float k = pass < 2 ? fl : 0.55f * fl;
                if (k > 1) k = 1;
                int R = (int)(255 * k), G = (int)((pass < 2 ? 150 : 120) * k), B_ = (int)((pass < 2 ? 60 : 35) * k);
                DWORD c = 0xFF000000u | (DWORD)R << 16 | (DWORD)G << 8 | (DWORD)B_;
                Vert v[4] = {
                    { l->x - rad, l->y - rad, 0, 1, c, 0, 0, 0 }, { l->x + rad, l->y - rad, 0, 1, c, 0, 1, 0 },
                    { l->x + rad, l->y + rad, 0, 1, c, 0, 1, 1 }, { l->x - rad, l->y + rad, 0, 1, c, 0, 0, 1 } };
                draw_fan(dev, v);
                if (pass == 0) g_st.lights++;
            }
        }
    }
    if (embers && g_ember_tex) {
        set_ours(dev, g_ember_tex, BL_LIGHT);
        for (int i = 0; i < n; i++) {
            const Light *l = &src[i];
            if (l->ember != 1) continue;
            float rad = l->r;
            /* red: what is under it gets up to twice as red at the centre, a little green/blue (warm, not orange) */
            float k = l->i;
            DWORD c = 0xFF000000u | (DWORD)(250 * k) << 16 | (DWORD)(45 * k) << 8 | (DWORD)(20 * k);
            Vert v[4] = {
                { l->x - rad, l->y - rad, 0, 1, c, 0, 0, 0 }, { l->x + rad, l->y - rad, 0, 1, c, 0, 1, 0 },
                { l->x + rad, l->y + rad, 0, 1, c, 0, 1, 1 }, { l->x - rad, l->y + rad, 0, 1, c, 0, 0, 1 } };
            draw_fan(dev, v);
        }
    }
    if (coloured) {
        /* muzzle flashes, electro arcs, rockets: sources of one colour close together (the many particles of one arc,
         * the frames of one flash) merge into one light, so a burst does not get brighter for having more sprites.
         * Pass 0 brightens what is under it in its colour (dark stays dark); pass 1 a small added halo, so a flash also
         * shows on a light street */
        Light C[MAX_LIGHTS];
        int nc = 0;
        for (int i = 0; i < n; i++) {
            const Light *s = &src[i];
            if (s->ember != 4) continue;
            int j;
            for (j = 0; j < nc; j++) {
                float dx = s->x - C[j].x, dy = s->y - C[j].y, rr = (C[j].r > s->r ? C[j].r : s->r) * 0.5f;
                if (C[j].col == s->col && dx * dx + dy * dy < rr * rr) break;
            }
            if (j < nc) {
                float wsum = C[j].i + s->i;
                C[j].x = (C[j].x * C[j].i + s->x * s->i) / wsum;
                C[j].y = (C[j].y * C[j].i + s->y * s->i) / wsum;
                if (s->r > C[j].r) C[j].r = s->r;
                C[j].i = 1 - (1 - C[j].i) * (1 - s->i * 0.5f);
            } else if (nc < MAX_LIGHTS) C[nc++] = *s;
        }
        for (int pass = 0; pass < 2; pass++) {
            set_ours(dev, g_light_tex, pass == 0 ? BL_LIGHT : BL_ADD);
            for (int j = 0; j < nc; j++) {
                const Light *l = &C[j];
                float k = l->i * (pass == 0 ? 1.0f : 0.22f), rad = pass == 0 ? l->r : l->r * 0.4f;
                if (l->col == COL_ELECTRO) k *= 0.75f + 0.25f * vnoise(t * 40.0f, (float)j, 2.5f);   /* crackle */
                DWORD c = rgb(k, l->col >> 16 & 255, l->col >> 8 & 255, l->col & 255);
                Vert v[4] = {
                    { l->x - rad, l->y - rad, 0, 1, c, 0, 0, 0 }, { l->x + rad, l->y - rad, 0, 1, c, 0, 1, 0 },
                    { l->x + rad, l->y + rad, 0, 1, c, 0, 1, 1 }, { l->x - rad, l->y + rad, 0, 1, c, 0, 0, 1 } };
                draw_fan(dev, v);
                if (pass == 0) g_st.lights++;
            }
        }
    }
    restore_state(dev);
}

/* ================================================================ headlights */

/* A car with its headlights on (Car+0xA4 bit 1, set when the engine starts) gets a cone of light ahead of each front
 * lamp, and a soft red glow at each rear lamp (brighter while it brakes, Car+0xA4 bit 0); a car in reverse (CarPhysics
 * +0x94) shows one weak white reversing lamp. All drawn right after the car
 * itself (roofs and bridges drawn later cover it, as they cover the car). The original only makes the lamps glow with
 * Dusk lighting (a second, unlit pass of the lamp pixels) and shows nothing but a lamp graphic at Noon, so a stolen car
 * seemed to drive with its lights off. Dusk: a full beam (brightens what it falls on, plus a little added light so
 * dark asphalt shows it too). Noon: the same, soft.
 * Where the lamps are: the game's own lamp graphics of that car's sprite. Every car sprite has deltas (pixel runs laid
 * over the sprite): delta 6 is the right headlight, delta 5 the right brake light; the left ones are the same deltas
 * mirrored (delta bits 23 / 22; sprite_delta::Delta_5ABA40 in 10.5 terms). The centre of a delta's pixels is the lamp,
 * and the side of the sprite the headlights are on is the front, whichever way a model is drawn. A model without a
 * headlight delta gets no light. A smashed corner (damage deltas 0-3, the game's own rule for its lamp graphics) has
 * no light. Drawing only: what the car is and does is untouched. GTA2_HEADLIGHTS=0 turns it off. */
#define VA_LIGHTING  0x595011    /* u8: 1 Dusk (lit world, lamps drawn in a second pass), 0 Noon (9.6f; gLighting_626A09) */
#define VA_GTX       0x670684    /* gtx_0x106C*: the style (sprites, deltas) */
#define VA_GETDELTA  0x4BF230    /* sprite_delta* __thiscall gtx::get_delta(u16 sprite, u8 delta) */
#define VA_SPRINDEX  0x4BF280    /* sprite_index* __thiscall gtx::get_sprite_index(u16 sprite): +4 u8 width, +5 height */
#define VA_TRUEIDX   0x4BA230    /* u16 __thiscall Sprite::GetTrueSpriteIdx() */
#define CAR_DAMAGE   0x08        /* Car: u32 delta bits (damage and lamp graphics) */
#define CAR_LIGHTS   0xA4        /* Car: u8 light flags, bit 0 brake lights, bit 1 headlights */
#define DELTA_BRAKE  5
#define DELTA_HEAD   6
#define CAR_PHYSICS  0x58        /* Car: CarPhysics* */
#define PHYS_BACKGAS 0x94        /* CarPhysics: u8 backward gas (reversing; brake held while moving forward is the foot brake) */
#define MAX_HL       64
typedef void *(__thiscall *GetDelta_t)(void *, int, int);
typedef BYTE *(__thiscall *SprIndex_t)(void *, int);
typedef int (__thiscall *TrueIdx_t)(void *);
/* a lamp: screen position, unit direction ahead of the car, car size (length capped at 1.8 widths), car width;
 * tail: 0 a headlight, 1 a rear lamp, 2 a rear lamp while braking, 3 the reversing lamp */
typedef struct { float x, y, dx, dy, len, wid, k; int tail; } Lamp;   /* k: brightness 0..1 (a damaged lamp flickers) */
static Lamp g_hl[MAX_HL];
static int g_nhl;
static BOOL g_head_on, g_head_test, g_rev_test;
static void *g_cone_tex;
static BOOL g_cone_failed;
static DWORD g_hl_frames;

/* per sprite: the right head / brake lamp centres in sprite pixels (state 1 known, 2 no headlight delta) */
#define LP_N 4096
typedef struct { BYTE state, tail; float w, h, hx, hy, tx, ty; } LampPos;
static LampPos g_lp[LP_N];

/* the centre of a delta's pixels: runs of { u16 offset from the end of the previous run, u8 length, pixels } in a
 * 256-wide page (sprite_delta::Delta 0x5ABA00 in 10.5 terms) */
static BOOL delta_centre(void *gtx, int idx, int d, float *cx, float *cy)
{
    BYTE *sd = ((GetDelta_t)VA_GETDELTA)(gtx, idx, d);
    if (!sd) return FALSE;
    BYTE *p = *(BYTE **)sd;
    int len = *(WORD *)(sd + 4);
    if (!p || len <= 0) return FALSE;
    BYTE *end = p + len;
    DWORD pos = 0;
    double sx = 0, sy = 0;
    int n = 0;
    while (p + 3 <= end) {
        pos += *(WORD *)p;
        int l = p[2];
        p += 3;
        for (int i = 0; i < l; i++) { sx += (pos + i) & 255; sy += (pos + i) >> 8; n++; }
        pos += l;
        p += l;
    }
    if (!n) return FALSE;
    *cx = (float)(sx / n) + 0.5f;
    *cy = (float)(sy / n) + 0.5f;
    return TRUE;
}

static const LampPos *lamp_pos(BYTE *spr)
{
    void *gtx = *(void **)VA_GTX;
    if (!gtx) return NULL;
    int idx = ((TrueIdx_t)VA_TRUEIDX)(spr) & 0xFFFF;
    if (idx >= LP_N) return NULL;
    LampPos *lp = &g_lp[idx];
    if (lp->state) return lp->state == 1 ? lp : NULL;
    lp->state = 2;
    BYTE *si = ((SprIndex_t)VA_SPRINDEX)(gtx, idx);
    if (!si || !si[4] || !si[5]) return NULL;
    lp->w = si[4]; lp->h = si[5];
    if (!delta_centre(gtx, idx, DELTA_HEAD, &lp->hx, &lp->hy)) return NULL;
    lp->tail = (BYTE)delta_centre(gtx, idx, DELTA_BRAKE, &lp->tx, &lp->ty);
    lp->state = 1;
    static int logged;
    if (logged++ < 12)
        gl_log("explo: car sprite %d (%.0fx%.0f): headlight at %.1f,%.1f, brake light %s%.1f,%.1f", idx, lp->w, lp->h,
               lp->hx, lp->hy, lp->tail ? "at " : "none ", lp->tx, lp->ty);
    return lp;
}

/* Lamps that break. A corner smashed (damage bit set) takes its lamp out, but not at once: it sputters for about
 * 0.7 s (on, off, dim) and then stays dark, as the game's lamp graphic does. A car whose engine is damaged (smoking,
 * Car+0x8C damage level 3; burning 4) has lamps that flicker now and then, worse while it burns. Drawing only: what we
 * remember per car (its smashed corners, when each broke) is ours, never the game's, and only changes what is drawn. */
#define CAR_ID       0x6C        /* Car: s32 id (a reused Car slot gets a new one) */
#define CAR_DMGLEVEL 0x8C        /* Car: u8 damage level, 3 smoking (>= 16000 damage), 4 on fire (>= 25000) */
#define SPUTTER_MS   700
#define CARMEM_N     256
typedef struct { BYTE *car; int id; DWORD bits, broke[4], seen; } CarMem;
static CarMem g_carmem[CARMEM_N];
static struct { DWORD sputter, flicker; } g_lst;

static DWORD hash32(DWORD h)
{
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return h;
}

static CarMem *car_mem(BYTE *car, DWORD now)
{
    int id = *(int *)(car + CAR_ID);
    DWORD h = hash32((DWORD)(ULONG_PTR)car);
    CarMem *free_slot = NULL;
    for (int i = 0; i < 8; i++) {
        CarMem *m = &g_carmem[(h + i) & (CARMEM_N - 1)];
        if (m->car == car && m->id == id) { m->seen = now; return m; }
        if (!free_slot && (!m->car || now - m->seen > 3000)) free_slot = m;
    }
    if (!free_slot) return NULL;
    memset(free_slot, 0, sizeof *free_slot);
    free_slot->car = car; free_slot->id = id; free_slot->seen = now;
    free_slot->bits = *(DWORD *)(car + CAR_DAMAGE) & 0xF;   /* first seen: corners already smashed stay dark */
    return free_slot;
}

/* a breaking lamp, `ms` after it broke: mostly off at the end, flashing on and off before (25 ms steps) */
static float sputter(DWORD seed, DWORD ms)
{
    float left = 1 - (float)ms / SPUTTER_MS;
    DWORD r = hash32(seed * 31 + ms / 25);
    if ((r & 255) > (DWORD)(255 * left * 0.9f)) return 0;
    return 0.35f + 0.65f * ((r >> 8 & 255) / 255.0f);
}

/* an engine-damaged car's lamp: full most of the time, short dips (smoking) or dips and blackouts (burning) */
static float lamp_flicker(DWORD seed, int level, DWORD now)
{
    if (level < 3) return 1;
    DWORD r = hash32(seed * 131 + now / 60);
    int chance = level >= 4 ? 70 : 20;              /* in 256, per 60 ms */
    if ((int)(r & 255) >= chance) return 1;
    return level >= 4 && (r >> 8 & 3) == 0 ? 0 : 0.25f + 0.4f * ((r >> 10 & 255) / 255.0f);
}

/* test (GTA2_TEST_SMASH=<tick>): the car drawn nearest the middle of the screen gets its front right lamp smashed at
 * that tick, the front left one 60 ticks later, a smoking engine (damage level 3) after 120 and fire level after 240 */
static int g_test_smash;
static float g_scx, g_scy, g_sbest;
static BYTE *g_scar, *g_scar_next;
static int g_scar_id;

static void car_lamps(BYTE *spr, const Vert *v)
{
    BYTE *car = *(BYTE **)(spr + SPR_OBJ);
    if (!car || spr[SPR_ZOOM]) return;
    if (g_test_smash) {
        float dx = (v[0].x + v[2].x) / 2 - g_scx, dy = (v[0].y + v[2].y) / 2 - g_scy, d = dx * dx + dy * dy;
        if (!g_scar_next || d < g_sbest) { g_sbest = d; g_scar_next = car; }
    }
    BYTE fl = car[CAR_LIGHTS];
    BOOL head = (fl & 2) || g_head_test, brake = (fl & 1) != 0;
    BYTE *phys = *(BYTE **)(car + CAR_PHYSICS);
    BOOL rev = (phys && phys[PHYS_BACKGAS]) || g_rev_test;   /* in reverse (CarPhysics::HandleUserInputs) */
    DWORD dmg = *(DWORD *)(car + CAR_DAMAGE), now = GetTickCount();
    CarMem *cm = car_mem(car, now);                 /* which corners broke when, also while the lamps are off */
    if (cm) {
        DWORD newly = dmg & 0xF & ~cm->bits;
        for (int c = 0; c < 4; c++) if (newly >> c & 1) cm->broke[c] = now ? now : 1;
        cm->bits = dmg & 0xF;                       /* a repaired car (respray) has its lamps back */
        for (int c = 0; c < 4; c++) if (!(cm->bits >> c & 1)) cm->broke[c] = 0;
    }
    if (!head && !brake && !rev) return;
    const LampPos *lp = lamp_pos(spr);
    if (!lp) return;
    /* the quad's corners by texture position: a (0,0), b (w,0), d (0,h) */
    float umax = 0, vmax = 0;
    for (int i = 0; i < 4; i++) { if (v[i].u > umax) umax = v[i].u; if (v[i].v > vmax) vmax = v[i].v; }
    int a = -1, b = -1, d = -1;
    for (int i = 0; i < 4; i++) {
        BOOL r = v[i].u > umax / 2, lo = v[i].v > vmax / 2;
        if (!r && !lo) a = i; else if (r && !lo) b = i; else if (!r && lo) d = i;
    }
    if (a < 0 || b < 0 || d < 0) return;
    float ux = v[b].x - v[a].x, uy = v[b].y - v[a].y, vx = v[d].x - v[a].x, vy = v[d].y - v[a].y;
    float wid = sqrtf(ux * ux + uy * uy), len = sqrtf(vx * vx + vy * vy);
    if (len < 4 || wid < 2) return;
    /* ahead: along the sprite's length, towards the end the headlights are on */
    float s = lp->hy < lp->h / 2 ? -1.0f : 1.0f, dx = vx / len * s, dy = vy / len * s;
    float size = wid * 1.8f < len ? wid * 1.8f : len;   /* a bus or truck: the light of a car its width */
    int level = car[CAR_DMGLEVEL];
    for (int m = 0; m < 2; m++) {                   /* m 0: the delta as drawn (right), 1: mirrored (left) */
        for (int k = 0; k < 2 && g_nhl < MAX_HL; k++) {   /* k 0: headlight, 1: rear lamp */
            if (k == 0 && !head) continue;
            if (k == 1 && (!lp->tail || (!head && !brake))) continue;
            /* smashed corner: front right 2 / left 3, rear right 1 / left 0 (the bits that stop the lamp graphics) */
            int corner = k == 0 ? (m ? 3 : 2) : (m ? 0 : 1);
            float bright = lamp_flicker((DWORD)(ULONG_PTR)car + (DWORD)corner, level, now);
            if (bright < 1) g_lst.flicker++;
            if (dmg >> corner & 1) {
                DWORD ms = cm && cm->broke[corner] ? now - cm->broke[corner] : SPUTTER_MS;
                if (ms >= SPUTTER_MS) continue;     /* broken: dark */
                bright *= sputter((DWORD)(ULONG_PTR)car + (DWORD)corner, ms);
                g_lst.sputter++;
            }
            if (bright <= 0.01f) continue;
            float px = k == 0 ? lp->hx : lp->tx, py = k == 0 ? lp->hy : lp->ty;
            if (m) px = lp->w - px;
            float fs = px / lp->w, ft = py / lp->h;
            Lamp *l = &g_hl[g_nhl++];
            l->x = v[a].x + ux * fs + vx * ft; l->y = v[a].y + uy * fs + vy * ft;
            l->dx = dx; l->dy = dy; l->len = size; l->wid = wid;
            l->tail = k == 0 ? 0 : brake ? 2 : 1;
            l->k = bright;
        }
    }
    if (rev && g_nhl < MAX_HL) {
        /* one reversing lamp, a little right of the middle of the rear, at the brake lights' height (or at the end
         * opposite the headlights) */
        float px = lp->w * 0.56f, py = lp->tail ? lp->ty : lp->h - lp->hy;
        float fs = px / lp->w, ft = py / lp->h;
        Lamp *l = &g_hl[g_nhl++];
        l->x = v[a].x + ux * fs + vx * ft; l->y = v[a].y + uy * fs + vy * ft;
        l->dx = dx; l->dy = dy; l->len = size; l->wid = wid;
        l->tail = 3;
        l->k = lamp_flicker((DWORD)(ULONG_PTR)car + 7, level, now);
    }
}

static void make_cone_tex(void)
{
    enum { N = 128 };                               /* u across the beam (-1..1), v along it (0 at the lamp .. 1) */
    DWORD *px = malloc(N * N * sizeof *px);
    if (!px) { g_cone_failed = TRUE; return; }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float t = (y + 0.5f) / N, s = (x + 0.5f) / N * 2 - 1;
            float w = 0.12f + 0.88f * t;            /* the cone widens away from the lamp */
            float a = fabsf(s) / w;
            float across = a >= 1 ? 0 : (1 - a * a) * (1 - a * a);
            float along = (1 - t) * (1 - t) * (t * 10 < 1 ? t * 10 : 1);   /* soft start at the lamp, fading out */
            float fl = across * along * 1.6f;
            if (fl > 1) fl = 1;
            int c = (int)(fl * 255 + 0.5f);
            px[y * N + x] = 0xFF000000u | (DWORD)c * 0x010101u;
        }
    g_cone_tex = make_texture(px, N, N);
    free(px);
    if (!g_cone_tex) g_cone_failed = TRUE;
}

static void spot(void *dev, float x, float y, float r, DWORD c)
{
    Vert v[4] = {
        { x - r, y - r, 0, 1, c, 0, 0, 0 }, { x + r, y - r, 0, 1, c, 0, 1, 0 },
        { x + r, y + r, 0, 1, c, 0, 1, 1 }, { x - r, y + r, 0, 1, c, 0, 0, 1 } };
    draw_fan(dev, v);
}

static DWORD rgb(float k, int r, int g, int b)
{
    if (k > 1) k = 1;
    return 0xFF000000u | (DWORD)(r * k) << 16 | (DWORD)(g * k) << 8 | (DWORD)(b * k);
}

static void draw_headlights(void)
{
    int n = g_nhl;
    g_nhl = 0;
    if (!g_head_on || !n) return;
    if (!g_cone_tex && !g_cone_failed) make_cone_tex();
    if (!g_light_tex && !g_light_failed) make_light_tex();
    if (!g_cone_tex || !g_light_tex) return;
    void *dev = device();
    if (!dev) return;
    BOOL dusk = *(BYTE *)VA_LIGHTING != 0;
    g_hl_frames++;
    save_state(dev);
    /* headlights. pass 0: the beam brightens what it falls on; pass 1: a little added light (shows on dark asphalt
     * and, at Noon, on a light street); pass 2: the lamp itself, a small additive glow */
    for (int pass = 0; pass < 3; pass++) {
        float k = pass == 0 ? (dusk ? 1.0f : 0.35f) : pass == 1 ? (dusk ? 0.18f : 0.10f) : (dusk ? 0.8f : 0.4f);
        set_ours(dev, pass < 2 ? g_cone_tex : g_light_tex, pass == 0 ? BL_LIGHT : BL_ADD);
        for (int i = 0; i < n; i++) {
            const Lamp *l = &g_hl[i];
            if (l->tail) continue;
            DWORD c = rgb(k * l->k, 255, 240, 205);
            float px_ = -l->dy, py_ = l->dx;        /* across the beam */
            if (pass < 2) {
                float L = l->len * 1.7f, W = l->len * 0.8f;    /* reach and half width at the far end */
                float x0 = l->x - l->dx * l->len * 0.05f, y0 = l->y - l->dy * l->len * 0.05f;
                float x1 = x0 + l->dx * L, y1 = y0 + l->dy * L;
                Vert v[4] = {
                    { x0 - px_ * W, y0 - py_ * W, 0, 1, c, 0, 0, 0 }, { x0 + px_ * W, y0 + py_ * W, 0, 1, c, 0, 1, 0 },
                    { x1 + px_ * W, y1 + py_ * W, 0, 1, c, 0, 1, 1 }, { x1 - px_ * W, y1 - py_ * W, 0, 1, c, 0, 0, 1 } };
                draw_fan(dev, v);
            } else {
                spot(dev, l->x, l->y, l->len * 0.09f, c);
            }
        }
    }
    /* rear lamps: a soft red glow just behind the lamp (brightens the street red), and the lamp itself; brighter
     * while braking */
    for (int pass = 0; pass < 2; pass++) {
        set_ours(dev, g_light_tex, pass == 0 ? BL_LIGHT : BL_ADD);
        for (int i = 0; i < n; i++) {
            const Lamp *l = &g_hl[i];
            if (!l->tail) continue;
            if (l->tail == 3) {                     /* the reversing lamp: weak white */
                float k = (pass == 0 ? (dusk ? 0.45f : 0.2f) : (dusk ? 0.55f : 0.35f)) * l->k;
                DWORD c = rgb(k, 245, 245, 235);
                if (pass == 0) spot(dev, l->x - l->dx * l->wid * 0.3f, l->y - l->dy * l->wid * 0.3f, l->wid * 0.5f, c);
                else spot(dev, l->x, l->y, l->wid * 0.12f, c);
                continue;
            }
            BOOL br = l->tail == 2;
            float k = pass == 0 ? (dusk ? (br ? 0.95f : 0.45f) : (br ? 0.55f : 0.2f))
                                : (dusk ? (br ? 0.8f : 0.35f) : (br ? 0.6f : 0.25f));
            k *= l->k;
            DWORD c = rgb(k, 255, 28, 18);
            if (pass == 0) spot(dev, l->x - l->dx * l->wid * 0.25f, l->y - l->dy * l->wid * 0.25f, l->wid * (br ? 0.6f : 0.45f), c);
            else spot(dev, l->x, l->y, l->wid * (br ? 0.17f : 0.12f), c);
        }
    }
    restore_state(dev);
}

static void __fastcall hud_hook(void *hud, void *edx)
{
    draw_lights();
    ((ThisNoArgs)g_hud_next)(hud, edx);
}

/* ================================================================ sprites */

/* when a sprite got its current frame */
typedef struct { BYTE *spr; short id, num; DWORD start, last; } Phase;
#define PHASES 512               /* power of two */
static Phase g_ph[PHASES];

static Phase *phase_of(BYTE *spr, short id, short num)
{
    DWORD h = ((DWORD)(ULONG_PTR)spr >> 2) * 2654435761u;
    Phase *free_slot = NULL;
    for (int i = 0; i < 8; i++) {
        Phase *e = &g_ph[(h + i) & (PHASES - 1)];
        if (e->spr == spr && e->id == id) {
            if (e->num != num || g_tick - e->last > 2) { e->num = num; e->start = g_tick; }
            e->last = g_tick;
            return e;
        }
        if (!free_slot && (!e->spr || g_tick - e->last > 2)) free_slot = e;
    }
    if (!free_slot) return NULL;
    free_slot->spr = spr; free_slot->id = id; free_slot->num = num;
    free_slot->start = free_slot->last = g_tick;
    return free_slot;
}

/* one quad through gbh_DrawQuad with the given flags and vertex colour; vertices put back afterwards */
static void quad(Quad_t q, int flags, void *tex, Vert *v, const Vert *orig, DWORD diff, int upload_kind, int colour)
{
    memcpy(v, orig, 4 * sizeof *v);
    if (diff) for (int i = 0; i < 4; i++) v[i].diff = diff;
    g_uploading = upload_kind;
    q(flags, tex, v, colour);
    g_uploading = 0;
}

static DWORD grey(DWORD alpha, int w)   /* white scaled by w/256, for additive quads */
{
    DWORD c = (DWORD)(255 * w / 256);
    return (alpha << 24) | c * 0x010101u;
}

/* our own quad: the sprite's corners, our picture in orientation o (0..7), colour diff */
static void our_quad(void *dev, void *tex, const Vert *orig, int o, DWORD diff, int blend)
{
    Vert v[4];
    memcpy(v, orig, sizeof v);
    float umax = 0, vmax = 0;
    for (int i = 0; i < 4; i++) { if (orig[i].u > umax) umax = orig[i].u; if (orig[i].v > vmax) vmax = orig[i].v; }
    for (int i = 0; i < 4; i++) {
        float u = umax > 0 && orig[i].u > umax / 2 ? 1.0f : 0.0f, w = vmax > 0 && orig[i].v > vmax / 2 ? 1.0f : 0.0f;
        if (o & 1) u = 1 - u;
        if (o & 2) w = 1 - w;
        if (o & 4) { float s = u; u = w; w = s; }
        v[i].u = u; v[i].v = w; v[i].diff = diff; v[i].spec = 0;
        v[i].z = 0; v[i].w = 1;                     /* the game's z / w are its own (d3ddll makes depth and rhw from them) */
    }
    set_ours(dev, tex, blend);
    draw_fan(dev, v);
}

/* test probe (GTA2_TEST=1, GTA2_TEST_SPRLOG=1): every sprite (type, number) seen for the first time after tick 300 is
 * logged with its size, draw flags, screen centre and its reddest pixel: to find what is drawn while the player idles */

static void sprlog(BYTE *spr, int flags, BYTE *t, const Vert *v)
{
    static DWORD seen[2048];
    static int nseen, nlog;
    if (g_tick < 300 || nlog >= 600 || !spr || !t) return;
    DWORD key = (DWORD)(*(int *)(spr + SPR_TYPE) & 0xFF) << 16 | (WORD)*(short *)(spr + SPR_NUM);
    for (int i = 0; i < nseen; i++) if (seen[i] == key) return;
    if (nseen < 2048) seen[nseen++] = key;
    BYTE *page = *(BYTE **)(t + TEX_PAGE);
    WORD *palt = *(WORD **)(t + TEX_PAL);
    int w = *(WORD *)(t + TEX_W), h = *(WORD *)(t + TEX_H), best = -99, bx = 0, by = 0, nred = 0;
    WORD bc = 0;
    if (page && palt && w <= 256 && h <= 256 && t[TEX_X] + w <= 256)
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            BYTE i = page[(t[TEX_Y] + y) * 256 + t[TEX_X] + x];
            if (!i) continue;
            WORD c = palt[256 + i];
            int r = c >> 8 & 15, g = c >> 4 & 15, b = c & 15, red = r - (g > b ? g : b);
            if (r >= 10 && red >= 6) nred++;
            if (red > best) { best = red; bx = x; by = y; bc = c; }
        }
    nlog++;
    gl_log("sprlog: t%lu type %d num %d (rel %d) flags %x remap %d %dx%d at %.0f,%.0f zoom %d; reddest %04x at %d,%d, %d red",
           g_tick, *(int *)(spr + SPR_TYPE), *(short *)(spr + SPR_NUM),
           *(BYTE **)VA_OBJDEFS ? *(short *)(spr + SPR_NUM) - *(short *)(*(BYTE **)VA_OBJDEFS + 0x8CA4) : 0,
           flags, *(short *)(spr + SPR_REMAP), w, h, (v[0].x + v[2].x) / 2, (v[0].y + v[2].y) / 2, spr[SPR_ZOOM], bc, bx, by, nred);
}

void __stdcall explo_quad(int flags, void *tex, Vert *v, int colour)
{
    Quad_t q = *(Quad_t *)VA_PDRAWQUAD;
    BYTE *spr = g_explo_spr;
    g_qseq++;
    if (g_sprlog && v) sprlog(spr, flags, tex, v);
    if (g_sprlog && spr && v && tex && *(int *)(spr + SPR_TYPE) == 3) note_ped(tex, v);   /* test log only */
    if (g_sprlog && v) note_any(spr, flags, tex, v);
    if (g_head_on && spr && v && *(int *)(spr + SPR_TYPE) == 2) {
        /* a car: drawn, then the light of its headlights right over it (so roofs drawn later cover the beam) */
        g_nhl = 0;
        car_lamps(spr, v);
        q(flags, tex, v, colour);
        if (g_nhl) draw_headlights();
        return;
    }
    BYTE *defs = *(BYTE **)VA_OBJDEFS;
    if (g_on && spr && tex && v && *(int *)(spr + SPR_TYPE) == 4) {
        /* the flames on a burning person: a fire object (model 197) attached to the ped's sprite, a code_obj1 sprite
         * (type 4) drawn half-transparent, not additive; the person lights the street around it like a small torch */
        BYTE *obj = *(BYTE **)(spr + SPR_OBJ);
        if (obj && *(int *)(obj + OBJ_MODEL) == OBJ_FIRE && g_nsrc < MAX_SRC) {
            int before = g_nsrc;
            add_source(v, 1, 4.5f);
            if (g_nsrc > before) g_src[g_nsrc - 1].ember = 2;
            g_st.burning++;
        } else if (obj && *(int *)(obj + OBJ_MODEL) == OBJ_ROCKET && g_lights_on) {
            /* a rocket in flight carries its exhaust's light along (its smoke puffs stay behind) */
            add_coloured(v, tex, 1.3f, 0.55f * flicker(GetTickCount() / 1000.0f, *(short *)(spr + SPR_ID)), COL_ROCKET);
            g_cst.rocket++;
        }
        q(flags, tex, v, colour);
        return;
    }
    if (!g_on || !spr || !tex || !v || !defs || *(int *)(spr + SPR_TYPE) != 8 || spr[SPR_ZOOM]) { q(flags, tex, v, colour); return; }
    int num = *(short *)(spr + SPR_NUM), rel = num - *(short *)(defs + 0x8CA4), f, set;
    if (rel >= 20 && rel <= 35) { f = rel - 20; set = 0; }
    else if (rel >= 56 && rel <= 71) { f = rel - 56; set = 1; }
    else if ((rel == 3 || rel == 17) && *(WORD *)((BYTE *)tex + TEX_W) <= 2 && *(WORD *)((BYTE *)tex + TEX_H) <= 2) {
        /* the cigarette (idle animation), one texel each: base+3 (solid, pure red) is the glowing tip, base+17 (white,
         * fading while it rises) the smoke, which gives no light. The tip is drawn for about 2.3 s per puff, but often
         * smaller than a pixel or under the smoke: whether it shows a red pixel is decided when the lights are drawn,
         * after the smoke of this frame is known (ember_hidden) */
        if (g_sprlog) {
            static DWORD last[2];
            int k = rel == 17;
            if (g_tick - last[k] >= 10) {
                last[k] = g_tick;
                gl_log("sprlog: t%lu cigarette rel %d flags %x diffuse %08lx at %.0f,%.0f", g_tick, rel, flags,
                       (unsigned long)v[0].diff, (v[0].x + v[2].x) / 2, (v[0].y + v[2].y) / 2);
            }
        }
        if (rel == 3) add_ember(v, *(WORD *)((BYTE *)tex + TEX_W), 1);
        else if (g_lights_on && v[0].diff >> 24 >= 0x80) note_ped(NULL, v);   /* fresh (dense) smoke hides the tip */
        q(flags, tex, v, colour);
        return;
    }
    else if (rel >= REL_FLASH0 && rel <= REL_FLASH1 && (flags & DF_ADD)) {
        /* a gun fires: a short bright flash lights the street around the shooter, fading over its three steps */
        if (g_lights_on) { add_coloured(v, tex, 2.0f, 0.95f - 0.22f * (rel > 198 ? rel - 198 : 0), COL_FLASH); g_cst.flash++; }
        q(flags, tex, v, colour);
        return;
    }
    else if (rel >= REL_ELECTRO0 && rel <= REL_ELECTRO1 && (flags & DF_ADD)) {
        /* electro gun: the arc lights its surroundings violet blue, fading as the arc does */
        if (g_lights_on) { add_coloured(v, tex, 1.5f, 0.9f * (1 - 0.2f * ((rel - REL_ELECTRO0) / 4)), COL_ELECTRO); g_cst.electro++; }
        q(flags, tex, v, colour);
        return;
    }
    else {                                          /* other fire: as before, and a light if it glows */
        /* glowing (additive) particles: flash, flames of burning cars, molotov and flamethrower; the fire
         * frames base+96.. are also drawn half-transparent (flags 0x100) for some fires */
        if ((flags & DF_ADD) || (rel >= 96 && rel <= 110 && (flags & 0x100)))
            add_source(v, rel == 37 ? 0.9f : 0.8f, rel == 37 ? 1.9f : 3.0f);   /* small flames reach further */
        q(flags, tex, v, colour);
        return;
    }
    g_st.quads++;
    add_source(v, f < 8 ? 0.75f : 0.75f * (16 - f) / 8, 1.9f);   /* the light reaches about 2 fireball sizes */
    if (!g_queued) queue_pics(*(int *)(spr + SPR_TYPE), *(int *)(spr + SPR_PAL), *(short *)(spr + SPR_REMAP));

    Vert orig[4];
    memcpy(orig, v, sizeof orig);
    int kind = f < 2 ? 2 : 1;                       /* texup: outline kept for the solid frames */
    Phase *e = phase_of(spr, *(short *)(spr + SPR_ID), (short)num);
    int a = fps_draw_alpha();
    int hold = (f < 6 || f > 10) ? 2 : 1;
    int w = 0;                                      /* how far into the next frame, 0..256 */
    if (e && a >= 0) {
        long wl = ((long)(g_tick - e->start) * 256 + a) / hold;
        w = wl < 0 ? 0 : wl > 256 ? 256 : (int)wl;
    } else if (!e) g_st.misses++;

    /* ours: both pictures (this frame and, while fading, the next one) made */
    void *mine = pic_tex(set, f), *mine_next = f < 15 && w > 0 ? pic_tex(set, f + 1) : NULL;
    if (mine && (w == 0 || f == 15 || mine_next)) {
        void *dev = device();
        if (dev) {
            int o = (unsigned)(*(short *)(spr + SPR_ID) * 2654435761u) >> 29;
            save_state(dev);
            BOOL add = (flags & DF_ADD) != 0, next_add = f + 1 >= 2;
            if (add) {
                our_quad(dev, mine, orig, o, grey(0xFF, 256 - w), BL_ADD);
                if (mine_next && w) our_quad(dev, mine_next, orig, o, grey(0xFF, w), BL_ADD);
            } else if (!w) {
                our_quad(dev, mine, orig, o, 0xFFFFFFFFu, BL_ALPHA);
            } else if (!next_add) {
                our_quad(dev, mine, orig, o, 0xFFFFFFFFu, BL_ALPHA);
                our_quad(dev, mine_next, orig, o, ((DWORD)(255 * w / 256) << 24) | 0xFFFFFF, BL_ALPHA);
            } else {
                our_quad(dev, mine, orig, o, ((DWORD)(255 * (256 - w) / 256) << 24) | 0xFFFFFF, BL_ALPHA);
                our_quad(dev, mine_next, orig, o, grey(0xFF, w), BL_ADD);
            }
            restore_state(dev);
            g_st.ours++;
            if (w) g_st.faded++;
            return;
        }
    }

    /* the original pictures, with fades */
    void *next = NULL;
    if (f < 15 && w) {
        next = ((GetTex_t)VA_GETSPRTEX)(*(void **)VA_TEXCACHE, *(int *)(spr + SPR_TYPE), num + 1,
                                        *(int *)(spr + SPR_PAL), *(short *)(spr + SPR_REMAP));
        if (next && (*(WORD *)((BYTE *)next + TEX_W) != *(WORD *)((BYTE *)tex + TEX_W) ||
                     *(WORD *)((BYTE *)next + TEX_H) != *(WORD *)((BYTE *)tex + TEX_H))) next = NULL;
        if (!next) w = 0;
    }
    if (w == 0) { quad(q, flags, tex, v, orig, 0, kind, colour); return; }
    g_st.faded++;
    int other = flags & ~(DF_SOLID | DF_ALPHA | DF_ADD | DF_DIFFUSE);
    int next_kind = f + 1 < 2 ? 2 : 1;
    if (flags & DF_ADD) {
        DWORD al = orig[0].diff & 0xFF000000u;
        quad(q, flags, tex, v, orig, grey(al >> 24, 256 - w), kind, colour);
        if (next) quad(q, other | DF_SOLID | DF_ADD | DF_DIFFUSE, next, v, orig, grey(al >> 24, w), next_kind, colour);
    } else if (f + 1 < 2) {
        quad(q, flags, tex, v, orig, 0, kind, colour);
        quad(q, other | DF_SOLID | DF_ALPHA | DF_DIFFUSE, next, v, orig, ((DWORD)(255 * w / 256) << 24) | 0xFFFFFF, next_kind, colour);
    } else {
        quad(q, other | DF_SOLID | DF_ALPHA | DF_DIFFUSE, tex, v, orig, ((DWORD)(255 * (256 - w) / 256) << 24) | 0xFFFFFF, kind, colour);
        quad(q, other | DF_SOLID | DF_ADD | DF_DIFFUSE, next, v, orig, grey(0xFF, w), next_kind, colour);
    }
}

/* the stub the call at VA_QUAD_CALL goes to: remember the sprite, then the stdcall function (same arguments) */
__asm__(".text\n.globl _explo_stub\n_explo_stub:\n\tmovl %ebx, _g_explo_spr\n\tjmp _explo_quad@16\n");
void explo_stub(void);

/* ================================================================ ticks, setup */

/* test mode: GTA2_TEST_SHOTS=<folder> asks testmode.c for screenshots at fixed times after each test explosion */
static char g_shot_dir[MAX_PATH], g_shot_req[MAX_PATH];
static DWORD g_last_boom;
static int g_last_kind;

static void test_shots(void)
{
    static const int at[] = { 3, 9, 16, 24, 34, 48, 66, 90, 130 };
    if (!g_shot_dir[0] || !g_last_boom) return;
    for (unsigned i = 0; i < sizeof at / sizeof at[0]; i++)
        if (g_tick == g_last_boom + (DWORD)at[i]) {
            HANDLE h = CreateFileA(g_shot_req, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) return;
            char path[MAX_PATH + 64];
            int n = wsprintfA(path, "%s\\x%lu_k%d_t%03d.bmp", g_shot_dir, g_last_boom, g_last_kind, at[i]);
            DWORD wr;
            WriteFile(h, path, (DWORD)n, &wr, NULL);
            CloseHandle(h);
        }
}

static void before_tick(void)
{
    g_tick++;
    g_ctick++;
    test_shots();
    if (g_test_n && g_ctick >= 200 && g_ctick % 200 == 0) {
        BYTE *game = *(BYTE **)VA_GAME, *pl = game ? *(BYTE **)(game + 4) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        void *mgr = *(void **)VA_OBJ5C;
        if (ped && mgr) {
            int kind = g_test_kinds[g_test_i++ % g_test_n];
            void *o = ((Explode_t)VA_EXPLODE)(mgr, *(LONG *)(ped + 0x1AC) + g_test_dx * 0x4000, *(LONG *)(ped + 0x1B0), *(LONG *)(ped + 0x1B4),
                                              0, kind, 0);
            if (!g_rb_predicting) gl_log("explo test: explosion %d at tick %lu: %p", kind, g_ctick, o);
            g_last_boom = g_tick; g_last_kind = kind;
        }
    }
    if (g_test_burn && g_ctick >= 300 && g_ctick % g_test_burn == 0) {   /* test: player 0 catches fire */
        BYTE *game = *(BYTE **)VA_GAME, *pl = game ? *(BYTE **)(game + 4) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        if (ped) { ((ThisNoArgs)VA_SETONFIRE)(ped, NULL); if (!g_rb_predicting) gl_log("explo test: player set on fire at tick %lu", g_ctick); }
    }
    if (g_test_smash) {
        if (g_scar_next) { if (g_scar != g_scar_next) { g_scar = g_scar_next; g_scar_id = *(int *)(g_scar + CAR_ID); } g_scar_next = NULL; }
        int at = (int)g_ctick - g_test_smash;
        if (g_scar && *(int *)(g_scar + CAR_ID) == g_scar_id && (at == 0 || at == 60 || at == 120 || at == 240)) {
            if (at == 0) *(DWORD *)(g_scar + CAR_DAMAGE) |= 0x4;
            if (at == 60) *(DWORD *)(g_scar + CAR_DAMAGE) |= 0x8;
            if (at >= 120) g_scar[CAR_DMGLEVEL] = at == 120 ? 3 : 4;
            if (!g_rb_predicting) gl_log("explo test: car %d at tick %lu: damage bits %lx, level %d", g_scar_id, g_ctick,
                                         *(DWORD *)(g_scar + CAR_DAMAGE), g_scar[CAR_DMGLEVEL]);
        }
    }
    if (g_tick % 300 == 0 && (g_cst.flash || g_cst.electro || g_cst.rocket || g_lst.sputter || g_lst.flicker)) {
        gl_log("explo: coloured lights: muzzle flash %lu, electro arc %lu, rocket %lu sprites; lamps sputtering %lu, flickering %lu",
               g_cst.flash, g_cst.electro, g_cst.rocket, g_lst.sputter, g_lst.flicker);
        memset(&g_cst, 0, sizeof g_cst); memset(&g_lst, 0, sizeof g_lst);
    }
    if (g_tick % 1800 == 0 && g_st.embers)
    {
        gl_log("explo: cigarette tip in %lu frames, %lu of them without a red pixel (sub-pixel or under smoke: no glow); up to %d ped quads a frame%s",
               g_st.embers, g_st.hidden, g_pedq_max, g_pedq_over ? " (some not checked)" : "");
        g_st.embers = g_st.hidden = 0; g_pedq_max = g_pedq_over = 0;
    }
    if (g_tick % 1800 == 0 && g_hl_frames) { gl_log("explo: headlight beams in %lu frames (%s)", g_hl_frames, *(BYTE *)VA_LIGHTING ? "Dusk" : "Noon"); g_hl_frames = 0; }
    if (g_tick % 1800 == 0 && g_st.burning) gl_log("explo: burning ped light in %lu frames", g_st.burning);
    if (g_tick % 1800 == 0 && (g_st.quads || g_st.lights)) {
        gl_log("explo: %lu explosion quads (%lu with new pictures, %lu fading, %lu untracked), %lu fire light sources -> %lu lights",
               g_st.quads, g_st.ours, g_st.faded, g_st.misses, g_st.srcs, g_st.lights);
        memset(&g_st, 0, sizeof g_st);
    }
}

static BOOL patch_call5(DWORD at, void *to, DWORD *old_target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    if (p[0] != 0xE8) return FALSE;
    if (old_target) *old_target = at + 5 + *(LONG *)(p + 1);
    LONG rel = (LONG)((DWORD)(ULONG_PTR)to - (at + 5));
    DWORD old;
    VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return TRUE;
}

void explo_init(void)
{
    char exe[MAX_PATH], v[64];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    BYTE *p = (BYTE *)VA_QUAD_CALL;
    static const BYTE want[6] = { 0xFF, 0x15, 0xC4, 0x52, 0x59, 0x00 };
    if (memcmp(p, want, sizeof want)) { gl_log("explo: unknown gta2.exe (bytes at %x), explosions as they were", VA_QUAD_CALL); return; }
    BOOL env = GetEnvironmentVariableA("GTA2_EXPLO", v, sizeof v) && v[0];
    g_on = env ? v[0] != '0' : texup_wanted();
    g_lights_on = g_on && !(GetEnvironmentVariableA("GTA2_FIRELIGHT", v, sizeof v) && v[0] == '0');
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_EXPLODE", v, sizeof v))
        for (char *s = v; *s && g_test_n < 8; ) {
            int k = atoi(s);
            if (k > 0) g_test_kinds[g_test_n++] = k;
            while (*s && *s != ',') s++;
            if (*s == ',') s++;
        }
    if (g_test_n && GetEnvironmentVariableA("GTA2_TEST_EXPLODE_DX", v, sizeof v)) g_test_dx = atoi(v);
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_BURN", v, sizeof v))
        g_test_burn = atoi(v);                      /* every N ticks */
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_SPRLOG", v, sizeof v) && v[0] == '1')
        g_sprlog = TRUE;
    if (g_test_n && GetEnvironmentVariableA("GTA2_TEST_SHOTS", g_shot_dir, sizeof g_shot_dir)) {
        char d[MAX_PATH];
        if (!GetEnvironmentVariableA("GTA2_TEST_DIR", d, sizeof d)) g_shot_dir[0] = 0;
        else wsprintfA(g_shot_req, "%s\\gta2-test-%lu.shot", d, GetCurrentProcessId());
    }
    g_head_on = !(GetEnvironmentVariableA("GTA2_HEADLIGHTS", v, sizeof v) && v[0] == '0');
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1') {
        if (GetEnvironmentVariableA("GTA2_TEST_HEADLIGHTS", v, sizeof v) && v[0] == '1') g_head_test = TRUE;   /* every car lit */
        if (GetEnvironmentVariableA("GTA2_TEST_REVERSE", v, sizeof v) && v[0] == '1') g_rev_test = TRUE;       /* every car reversing */
        if (GetEnvironmentVariableA("GTA2_TEST_SMASH", v, sizeof v)) g_test_smash = atoi(v);   /* tick: lamps break */
        g_scx = 320; g_scy = 240;                   /* the middle of the test window (GTA2_TEST_WINDOW=WxH, else 640x480) */
        if (GetEnvironmentVariableA("GTA2_TEST_WINDOW", v, sizeof v) && strchr(v, 'x')) { g_scx = atoi(v) / 2.0f; g_scy = atoi(strchr(v, 'x') + 1) / 2.0f; }
    }
    if (!tick_add(before_tick, NULL)) return;
    if (!g_on) { gl_log("explo: explosions as they were (%s)", env ? "GTA2_EXPLO=0" : "Smoother textures off"); if (!g_test_n && !g_sprlog && !g_head_on) return; }
    BYTE code[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    LONG rel = (LONG)((DWORD)(ULONG_PTR)explo_stub - (VA_QUAD_CALL + 5));
    memcpy(code + 1, &rel, 4);
    DWORD old;
    VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    if (g_on) {
        g_work_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
        HANDLE th = g_work_ev ? CreateThread(NULL, 0, worker, NULL, 0, NULL) : NULL;
        if (th) { SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(th); }
        else g_queued = 1;                          /* no worker: the original pictures with fades */
    }
    if (g_lights_on && !patch_call5(VA_HUD_CALL, (void *)hud_hook, &g_hud_next)) {
        g_lights_on = FALSE;
        gl_log("explo: Hud::DrawGui call not found, no fire lights");
    }
    if (g_head_on) gl_log("explo: headlight beams on");
    if (!g_on) return;
    gl_log("explo: new fireballs, fades between frames%s%s", g_lights_on ? ", fire lights" : "", g_test_n ? ", test explosions" : "");
}
