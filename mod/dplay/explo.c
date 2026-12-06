/* Smoother explosions (gta2.exe 9.6f): local drawing only, the simulation is untouched.
 *
 * A GTA2 explosion is a cloud of particles (Explosion::Emit* / Particle_4C, game RNG, part of the lockstep
 * simulation), each a sprite that steps through 16 frames of a fireball: sprite type 8 (code_obj2), sprite number
 * base+20..35 (small and item explosions, item ones drawn 1.5x) or base+56..71 (large, car explosions, drawn 2x),
 * base = object definition 112's first sprite (*(0x665B40) + 0x8CA4). Frames 0-1 are drawn solid, from frame 2 on
 * additive (d3ddll draw flag 0x200: ONE/ONE blending). A frame lasts 2 ticks (frames 0-5 and 11-15) or 1 tick
 * (6-10): a 15-30 frames per second flip book of small pictures blown up 1.5-2x, which looked blocky and choppy.
 *
 * Two changes, both in how a frame is drawn, never in what is simulated:
 *   - the frame pictures are scaled up with a smooth (bicubic) filter instead of the pixel-art scaler (texup.c,
 *     told by explo_uploading() while an explosion frame's texture is uploaded);
 *   - between two frames the next one fades in while the current one fades out, in every drawn frame (60 per
 *     second with fps.c): the weights add up to one, so the brightness and the size of the fire are the same as
 *     before (the user: you see from it which cars go up with it). The last frame fades out instead of vanishing.
 * How: the call of gbh_DrawQuad (d3ddll, stdcall) in Sprite::Draw at 0x4BE458 (ebx = the Sprite) goes to our
 * stub. For an explosion frame the quad is drawn once or twice with other diffuse colours; any other sprite is
 * drawn as before. The next frame's texture comes from the game's texture cache (TextureCache::GetSpriteTexture).
 * Where a frame is in its time is counted from the tick it was first drawn with that picture.
 *
 * On with GTA2 Manager > Video > "Smoother textures" (the same switch as the textures); GTA2_EXPLO=0 / 1 overrides
 * it for A/B tests. Test mode: GTA2_TEST_EXPLODE=<explosion type> (19 item, 20 large, 18 small) sets off one next
 * to player 0 at tick 200 and every 200 ticks after it. */
#include "gta2online.h"
#include <string.h>

#define VA_QUAD_CALL  0x4BE458   /* FF 15 C4 52 59 00: call [0x5952C4] (gbh_DrawQuad) in Sprite::Draw 0x4BE060 */
#define VA_PDRAWQUAD  0x5952C4
#define VA_TEXCACHE   0x671978   /* TextureCache* */
#define VA_GETSPRTEX  0x4C2AC0   /* STexture* __thiscall TextureCache::GetSpriteTexture(type, sprite, palette type, remap) */
#define VA_OBJDEFS    0x665B40   /* object definitions*: +0x8CA4 = first sprite of definition 112 (explosions) */
#define VA_OBJ5C      0x665788   /* Object_5C*: object manager */
#define VA_EXPLODE    0x485540   /* Object* __thiscall Object_5C::CreateExplosion(x, y, z, Ang16, kind, ped id) */
#define VA_GAME       0x5EB4FC

#define SPR_ID     0x20          /* s16 instance id */
#define SPR_NUM    0x22          /* s16 sprite number within its type */
#define SPR_REMAP  0x24
#define SPR_TYPE   0x30
#define SPR_PAL    0x34
#define SPR_ZOOM   0x38
#define TEX_W      0x0E          /* STexture: u16 width, height */
#define TEX_H      0x10

#define DF_SOLID   0x0080        /* d3ddll draw flags */
#define DF_ALPHA   0x0100        /* SRCALPHA / INVSRCALPHA */
#define DF_ADD     0x0200        /* ONE / ONE */
#define DF_DIFFUSE 0x2000        /* the vertex colours are used */

typedef struct { float x, y, z, w; DWORD diff, spec; float u, v; } Vert;
typedef void (__stdcall *Quad_t)(int, void *, Vert *, int);
typedef void *(__thiscall *GetTex_t)(void *, int, int, int, int);
typedef void *(__thiscall *Explode_t)(void *, LONG, LONG, LONG, int, int, int);

BYTE *g_explo_spr;               /* the sprite Sprite::Draw is drawing (set by the stub) */
static BOOL g_on;
static int g_uploading;
static DWORD g_tick;
static int g_test_kind;
static struct { DWORD quads, faded, misses; } g_st;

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

int explo_uploading(void) { return g_uploading; }

/* one quad with the given flags and vertex colour; the vertices are put back afterwards (d3ddll may change them) */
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

void __stdcall explo_quad(int flags, void *tex, Vert *v, int colour)
{
    Quad_t q = *(Quad_t *)VA_PDRAWQUAD;
    BYTE *spr = g_explo_spr;
    BYTE *defs = *(BYTE **)VA_OBJDEFS;
    if (!g_on || !spr || !tex || !v || !defs || *(int *)(spr + SPR_TYPE) != 8 || spr[SPR_ZOOM]) { q(flags, tex, v, colour); return; }
    int num = *(short *)(spr + SPR_NUM), rel = num - *(short *)(defs + 0x8CA4), f;
    if (rel >= 20 && rel <= 35) f = rel - 20;
    else if (rel >= 56 && rel <= 71) f = rel - 56;
    else { q(flags, tex, v, colour); return; }
    g_st.quads++;

    Vert orig[4];
    memcpy(orig, v, sizeof orig);
    int kind = f < 2 ? 2 : 1;                       /* texture: outline kept for the solid frames */
    Phase *e = phase_of(spr, *(short *)(spr + SPR_ID), (short)num);
    int a = fps_draw_alpha();
    if (!e || a < 0) { if (!e) g_st.misses++; quad(q, flags, tex, v, orig, 0, kind, colour); return; }

    int hold = (f < 6 || f > 10) ? 2 : 1;
    long wl = ((long)(g_tick - e->start) * 256 + a) / hold;
    int w = wl < 0 ? 0 : wl > 256 ? 256 : (int)wl;  /* how far into the next frame */
    void *next = NULL;
    if (f < 15) {
        next = ((GetTex_t)VA_GETSPRTEX)(*(void **)VA_TEXCACHE, *(int *)(spr + SPR_TYPE), num + 1,
                                        *(int *)(spr + SPR_PAL), *(short *)(spr + SPR_REMAP));
        if (next && (*(WORD *)((BYTE *)next + TEX_W) != *(WORD *)((BYTE *)tex + TEX_W) ||
                     *(WORD *)((BYTE *)next + TEX_H) != *(WORD *)((BYTE *)tex + TEX_H))) next = NULL;
        if (!next) w = 0;                           /* unknown next picture: as before */
    }
    if (w == 0) { quad(q, flags, tex, v, orig, 0, kind, colour); return; }
    g_st.faded++;
    int other = flags & ~(DF_SOLID | DF_ALPHA | DF_ADD | DF_DIFFUSE);
    int next_kind = f + 1 < 2 ? 2 : 1;
    if (flags & DF_ADD) {                           /* additive: the two pictures share the light */
        DWORD al = orig[0].diff & 0xFF000000u;
        quad(q, flags, tex, v, orig, grey(al >> 24, 256 - w), kind, colour);
        if (next) quad(q, other | DF_SOLID | DF_ADD | DF_DIFFUSE, next, v, orig, grey(al >> 24, w), next_kind, colour);
    } else if (f + 1 < 2) {                         /* solid to solid: the next one over it, more opaque */
        quad(q, flags, tex, v, orig, 0, kind, colour);
        quad(q, other | DF_SOLID | DF_ALPHA | DF_DIFFUSE, next, v, orig, ((DWORD)(255 * w / 256) << 24) | 0xFFFFFF, next_kind, colour);
    } else {                                        /* solid to additive: the solid one fades out */
        quad(q, other | DF_SOLID | DF_ALPHA | DF_DIFFUSE, tex, v, orig, ((DWORD)(255 * (256 - w) / 256) << 24) | 0xFFFFFF, kind, colour);
        quad(q, other | DF_SOLID | DF_ADD | DF_DIFFUSE, next, v, orig, grey(0xFF, w), next_kind, colour);
    }
}

/* the stub the call at VA_QUAD_CALL goes to: remember the sprite, then the stdcall function (same arguments) */
__asm__(".text\n.globl _explo_stub\n_explo_stub:\n\tmovl %ebx, _g_explo_spr\n\tjmp _explo_quad@16\n");
void explo_stub(void);

static void before_tick(void)
{
    g_tick++;
    if (g_test_kind && g_tick >= 200 && g_tick % 200 == 0) {
        BYTE *game = *(BYTE **)VA_GAME, *pl = game ? *(BYTE **)(game + 4) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        void *mgr = *(void **)VA_OBJ5C;
        if (ped && mgr) {
            void *o = ((Explode_t)VA_EXPLODE)(mgr, *(LONG *)(ped + 0x1AC) + 3 * 0x4000, *(LONG *)(ped + 0x1B0), *(LONG *)(ped + 0x1B4),
                                              0, g_test_kind, 0);
            gl_log("explo test: explosion %d at tick %lu: %p", g_test_kind, g_tick, o);
        }
    }
    if (g_tick % 1800 == 0 && g_st.quads) {
        gl_log("explo: %lu explosion quads drawn, %lu with a fade to the next frame, %lu untracked", g_st.quads, g_st.faded, g_st.misses);
        memset(&g_st, 0, sizeof g_st);
    }
}

void explo_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    BYTE *p = (BYTE *)VA_QUAD_CALL;
    static const BYTE want[6] = { 0xFF, 0x15, 0xC4, 0x52, 0x59, 0x00 };
    if (memcmp(p, want, sizeof want)) { gl_log("explo: unknown gta2.exe (bytes at %x), explosions as they were", VA_QUAD_CALL); return; }
    BOOL env = GetEnvironmentVariableA("GTA2_EXPLO", v, sizeof v) && v[0];
    g_on = env ? v[0] != '0' : texup_wanted();
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_EXPLODE", v, sizeof v))
        g_test_kind = atoi(v);
    if (!tick_add(before_tick, NULL)) return;
    if (!g_on) { gl_log("explo: explosions as they were (%s)", env ? "GTA2_EXPLO=0" : "Smoother textures off"); if (!g_test_kind) return; }
    BYTE code[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    LONG rel = (LONG)((DWORD)(ULONG_PTR)explo_stub - (VA_QUAD_CALL + 5));
    memcpy(code + 1, &rel, 4);
    DWORD old;
    VirtualProtect(p, sizeof code, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p, code, sizeof code);
    VirtualProtect(p, sizeof code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
    gl_log("explo: smoother explosions (smooth frames, fades between frames)%s", g_test_kind ? ", test explosions" : "");
}
