/* Smooth frame rate for gta2.exe (single player): the game keeps simulating at its own 30 ticks per
 * second, and extra frames are drawn between two ticks with positions blended between the previous
 * and the current tick (interpolation). Game speed, scripts, timers and replays stay exactly as they
 * were, because the simulation itself is untouched.
 *
 * How GTA2 runs a frame (gta2.exe 9.6f, names from the gta2_re decompilation):
 *   main loop 0x4D159D calls RunGameFrame 0x462A30 on every pass of its PeekMessage loop. RunGameFrame
 *   runs ExecuteGame 0x461930 (one 33 ms tick), then on the next pass Draw 0x461960 (Game::Draw +
 *   Vid_FlipBuffers), then the input step 0x4626D0, then waits (busy) until the next tick.
 *
 * What this file changes (in memory, original bytes checked first):
 *   - the call at 0x4D159D goes to fps_run_frame: the same scheduling as RunGameFrame, plus extra
 *     draws while waiting for the next tick, and Sleep(1) instead of spinning when there is nothing
 *     to do. Network games (lockstep) call the original RunGameFrame unchanged.
 *   - the call at 0x4C4D53 (the only call of Sprite::Draw 0x4BE060) goes to spr_draw: during our draws
 *     the sprite is moved to its blended position, drawn, and put back exactly (position, rotation
 *     and its visual-shape cache).
 *   - around every draw, the view camera of the drawn player is moved to its blended position and zoom
 *     (composes with zoom.c, which scales the zoom once per tick before we record it) and
 *     restored (the whole camera struct) afterwards.
 * Every draw shows the state "alpha" of the way from the previous tick to the current one, so the
 * picture runs one tick (33 ms) behind the simulation; that is the price of interpolation.
 *
 * GTA2_FPS=30 (or 0) keeps the original loop (A/B tests); GTA2_FPS=n (31..500) sets the target draw
 * rate; default 60.
 */
#include "gta2online.h"
#include <string.h>
#include <mmsystem.h>   /* timeGetTime */

void fps_init(void);

/* ---- gta2.exe 9.6f addresses ---- */
#define A_CALL_RUNFRAME 0x4D159D       /* call RunGameFrame in the main loop */
#define A_CALL_SPRDRAW  0x4C4D53       /* call Sprite::Draw in the draw list */
#define A_RUNFRAME      0x462A30
#define A_EXECUTE       0x461930       /* bool ExecuteGame(void) */
#define A_DRAW          0x461960       /* void Draw(void): Game::Draw + flip */
#define A_INPUTS        0x4626D0       /* void do_network_and_local_inputs(void) */
#define A_SPRDRAW       0x4BE060       /* void __thiscall Sprite::Draw(Sprite*) */
#define A_FRAMEMS       0x45A460       /* s32 __thiscall Game::GetFrameDurationMs(Game*) */
#define A_CAM_BOUNDS    0x41E7A0       /* void __thiscall Camera::UpdateBoundaries(Camera*) */
#define A_FPSCOUNT      0x4C3760       /* void __thiscall FpsCounter::Update(FpsCounter*, drew, updated) */

#define G_NETGAME       (*(volatile int  *)0x673E2C)
#define G_NEXT_TICK     (*(volatile DWORD *)0x662748)
#define G_FRAMES_NODRAW (*(volatile BYTE *)0x662740)
#define G_INPUTS_PEND   (*(volatile BYTE *)0x6626E3)
#define G_FORCE_UPDATE  (*(volatile BYTE *)0x66274C)
#define G_SKIP_DRAW     (*(volatile BYTE *)0x5EAD88)
#define G_MAX_FRAMERATE (*(volatile BYTE *)0x595010)   /* "Frame Rate Limiter" */
#define G_MIN_FRAMERATE (*(volatile BYTE *)0x673598)   /* frame skipping */
#define G_FPSCOUNTER    (*(void *volatile *)0x671E9C)
#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)

#define GAME_DRAW_PLAYER 0x1C          /* Player* */
#define PLAYER_VIEW_CAM  0x14C         /* Camera, 0xBC bytes */
#define CAM_SIZE         0xBC
#define CAM_POS          0x98          /* Fix16 x, y, z, zoom */

#define SPR_ROT    0x00                /* Ang16 (s16, 0..1439) */
#define SPR_VSHAPE 0x04                /* SpriteShape*: corners cached while byte +0x48 is set */
#define SPR_X      0x14                /* Fix16 (14 fraction bits) */
#define SPR_Y      0x18
#define SPR_Z      0x1C
#define SPR_ID     0x20                /* s16 instance id, unique per live sprite */
#define SHAPE_SIZE 0x4C

#define FIX_ONE    (1 << 14)
#define SNAP_XY    (2 * FIX_ONE)       /* more than 2 blocks in one tick: a jump, not movement */
#define SNAP_Z     (FIX_ONE)

typedef BOOL (__cdecl *Execute_t)(void);
typedef void (__cdecl *Void_t)(void);
typedef void (__thiscall *SprDraw_t)(void *);
typedef int (__thiscall *FrameMs_t)(void *);
typedef void (__thiscall *CamBounds_t)(void *);
typedef void (__thiscall *FpsCount_t)(void *, int, int);

/* ---- state ---- */
static int g_on;                       /* interpolation active (single player) */
static long long g_draw_us = 1000000 / 60;   /* target time between draws */
static long long g_qpc_freq, g_qpc_start; /* integer timing: Direct3D may switch the FPU to single precision */
static DWORD g_tick;                   /* our count of executed ticks */
static long long g_tick_time;          /* us of the last tick */
static long long g_last_draw;
static int g_alpha;                    /* 0..256 during our draws, -1 = no blending */

static BYTE *g_cam_ptr;                /* view camera recorded at the last tick */
static LONG g_cam_prev[4], g_cam_cur[4];      /* x, y, z, zoom (zoom as left by zoom.c) */
static int g_cam_valid;                /* 2: prev and cur are both from this camera */

static long long g_draw_cost = 2000;    /* us a draw takes (recent peak, decays): an extra draw must end before the tick */
static struct { DWORD ticks, draws, extra, sleeps, sprites, snaps, misses, late; long long draw_max; } g_st;
static long long g_st_start;

static long long now_us(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    long long d = c.QuadPart - g_qpc_start;
    return d / g_qpc_freq * 1000000 + d % g_qpc_freq * 1000000 / g_qpc_freq;
}

static LONG lerp(LONG a, LONG b, int alpha)
{
    return a + (LONG)(((long long)(b - a) * alpha) >> 8);
}

/* ---- sprite positions per tick: open addressing on the sprite pointer ---- */
typedef struct {
    BYTE *spr;
    short id;
    DWORD tick;                        /* tick of cur */
    LONG cur[3], prev[3];
    short rcur, rprev;
} SprPos;

#define SPR_SLOTS 8192                 /* power of two */
#define SPR_PROBE 16
static SprPos g_spr[SPR_SLOTS];

static SprPos *spr_entry(BYTE *spr, short id)
{
    DWORD h = ((DWORD)(ULONG_PTR)spr >> 2) * 2654435761u;
    SprPos *free_slot = NULL;
    for (int i = 0; i < SPR_PROBE; i++) {
        SprPos *e = &g_spr[(h + i) & (SPR_SLOTS - 1)];
        if (e->spr == spr && e->id == id) return e;
        if (!free_slot && (!e->spr || g_tick - e->tick > 1)) free_slot = e;   /* empty or stale */
    }
    if (free_slot) {
        free_slot->spr = spr;
        free_slot->id = id;
        free_slot->tick = g_tick - 2;  /* forces "new" below */
    }
    return free_slot;
}

static void __fastcall spr_draw(BYTE *spr, void *edx_unused)
{
    SprDraw_t draw = (SprDraw_t)A_SPRDRAW;
    if (g_alpha < 0 || !spr) { draw(spr); return; }

    LONG *pos = (LONG *)(spr + SPR_X);              /* x, y, z are consecutive */
    short *rot = (short *)(spr + SPR_ROT);
    SprPos *e = spr_entry(spr, *(short *)(spr + SPR_ID));
    if (!e) { g_st.misses++; draw(spr); return; }

    if (e->tick != g_tick) {
        if (e->tick == g_tick - 1) {   /* seen last tick: that is the previous position */
            memcpy(e->prev, e->cur, sizeof e->prev);
            e->rprev = e->rcur;
        } else {                       /* new or not drawn last tick: no history */
            memcpy(e->prev, pos, sizeof e->prev);
            e->rprev = *rot;
        }
        memcpy(e->cur, pos, sizeof e->cur);
        e->rcur = *rot;
        e->tick = g_tick;
    }
    if (labs(e->cur[0] - e->prev[0]) > SNAP_XY || labs(e->cur[1] - e->prev[1]) > SNAP_XY ||
        labs(e->cur[2] - e->prev[2]) > SNAP_Z) {
        g_st.snaps++;
        draw(spr);
        return;
    }
    if (!memcmp(e->prev, e->cur, sizeof e->cur) && e->rprev == e->rcur) { draw(spr); return; }

    LONG save_pos[3];
    short save_rot = *rot;
    memcpy(save_pos, pos, sizeof save_pos);
    BYTE *shape = *(BYTE **)(spr + SPR_VSHAPE);
    BYTE save_shape[SHAPE_SIZE];
    if (shape) memcpy(save_shape, shape, SHAPE_SIZE);

    for (int i = 0; i < 3; i++) pos[i] = lerp(e->prev[i], e->cur[i], g_alpha);
    int d = e->rcur - e->rprev;        /* shortest way round */
    if (d > 720) d -= 1440;
    if (d < -720) d += 1440;
    int r = e->rprev + ((d * g_alpha) >> 8);
    if (r < 0) r += 1440;
    if (r >= 1440) r -= 1440;
    *rot = (short)r;
    if (shape) shape[0x48] = 0;        /* corners must be computed for the blended position */
    g_st.sprites++;

    draw(spr);

    memcpy(pos, save_pos, sizeof save_pos);
    *rot = save_rot;
    BYTE *shape_now = *(BYTE **)(spr + SPR_VSHAPE);
    if (shape && shape_now == shape) memcpy(shape, save_shape, SHAPE_SIZE);
    else if (shape_now) shape_now[0x48] = 0;   /* made during the draw: recompute at the real position */
}

/* ---- camera ---- */
static BYTE *view_camera(void)
{
    BYTE *game = G_GAME;
    if (!game) return NULL;
    BYTE *player = *(BYTE **)(game + GAME_DRAW_PLAYER);
    return player ? player + PLAYER_VIEW_CAM : NULL;
}

static void cam_record(void)           /* after every tick */
{
    BYTE *cam = view_camera();
    if (!cam) { g_cam_valid = 0; return; }
    if (cam != g_cam_ptr) { g_cam_ptr = cam; g_cam_valid = 0; }
    memcpy(g_cam_prev, g_cam_cur, sizeof g_cam_prev);
    memcpy(g_cam_cur, cam + CAM_POS, sizeof g_cam_cur);
    if (g_cam_valid < 2) g_cam_valid++;
}

/* one draw at the current alpha; the camera and all sprites go back to their real state afterwards */
static void draw_blended(int extra)
{
    long long period = (long long)((FrameMs_t)A_FRAMEMS)(G_GAME) * 1000;
    long long a = period > 0 ? (now_us() - g_tick_time) * 256 / period : 256;
    if (a < 0) a = 0;
    if (a > 256) a = 256;
    g_alpha = (int)a;

    BYTE *cam = view_camera();
    BYTE save[CAM_SIZE];
    int cam_blend = 0;
    if (cam && cam == g_cam_ptr && g_cam_valid == 2 && !memcmp(cam + CAM_POS, g_cam_cur, sizeof g_cam_cur) &&
        labs(g_cam_cur[0] - g_cam_prev[0]) <= SNAP_XY && labs(g_cam_cur[1] - g_cam_prev[1]) <= SNAP_XY &&
        labs(g_cam_cur[2] - g_cam_prev[2]) <= SNAP_Z && memcmp(g_cam_prev, g_cam_cur, sizeof g_cam_cur)) {
        memcpy(save, cam, CAM_SIZE);
        LONG *p = (LONG *)(cam + CAM_POS);
        for (int i = 0; i < 4; i++) p[i] = lerp(g_cam_prev[i], g_cam_cur[i], g_alpha);
        if (p[3] <= 0) p[3] = g_cam_cur[3];
        ((CamBounds_t)A_CAM_BOUNDS)(cam);      /* screen scale + view bounds from the blended position */
        cam_blend = 1;
    }

    long long t0 = now_us();
    ((Void_t)A_DRAW)();
    long long cost = now_us() - t0;
    g_draw_cost = cost > g_draw_cost * 7 / 8 ? cost : g_draw_cost * 7 / 8;
    if (cost > g_st.draw_max) g_st.draw_max = cost;

    if (cam_blend) memcpy(cam, save, CAM_SIZE);
    g_alpha = -1;
    g_last_draw = now_us();
    g_st.draws++;
    if (extra) g_st.extra++;
}

static void stats(void)
{
    long long t = now_us();
    if (!g_st_start) { g_st_start = t; return; }
    if (t - g_st_start < 10000000) return;
    long long ms = (t - g_st_start) / 1000;   /* rates in 1/10 per second, integer only */
#define PER_S10(n) (unsigned long)((long long)(n) * 10000 / ms)
    gl_log("fps: %lu ms: ticks/s %lu.%lu, draws/s %lu.%lu (extra %lu.%lu), sleeps/s %lu, late ticks %lu, longest draw %lu us, blended sprites %lu, snaps %lu, table misses %lu",
           (unsigned long)ms, PER_S10(g_st.ticks) / 10, PER_S10(g_st.ticks) % 10, PER_S10(g_st.draws) / 10, PER_S10(g_st.draws) % 10,
           PER_S10(g_st.extra) / 10, PER_S10(g_st.extra) % 10, PER_S10(g_st.sleeps) / 10, g_st.late, (unsigned long)g_st.draw_max,
           g_st.sprites, g_st.snaps, g_st.misses);
#undef PER_S10
    memset(&g_st, 0, sizeof g_st);
    g_st_start = t;
}

/* RunGameFrame 0x462A30, single-player part rewritten with extra draws; network games unchanged */
static BOOL __cdecl fps_run_frame(void)
{
    if (G_NETGAME || !g_on || !G_GAME) {
        g_alpha = -1;
        return ((Execute_t)A_RUNFRAME)();
    }

    BOOL exit_requested = FALSE, drew = FALSE, updated = FALSE;
    DWORD time = timeGetTime();

    if ((!G_MAX_FRAMERATE && !G_FRAMES_NODRAW) || time >= G_NEXT_TICK) updated = TRUE;
    if (G_FRAMES_NODRAW >= 8 || (!G_MIN_FRAMERATE && G_FRAMES_NODRAW)) updated = FALSE;
    if (G_FORCE_UPDATE || G_SKIP_DRAW) updated = TRUE;

    if (updated) {
        if (G_MAX_FRAMERATE && (long)(time - G_NEXT_TICK) > 2) g_st.late++;   /* tick started more than 2 ms late */
        if (!G_MIN_FRAMERATE) G_NEXT_TICK = time;
        if (G_INPUTS_PEND) {
            ((Void_t)A_INPUTS)();
            G_INPUTS_PEND = 0;
        }
        exit_requested = ((Execute_t)A_EXECUTE)() & 0xFF;
        int frame_ms = ((FrameMs_t)A_FRAMEMS)(G_GAME);
        G_FORCE_UPDATE = 0;
        G_NEXT_TICK += frame_ms;
        G_FRAMES_NODRAW++;
        G_INPUTS_PEND = 1;
        g_tick++;
        g_tick_time = now_us();
        g_st.ticks++;
        cam_record();
    } else if (G_FRAMES_NODRAW) {
        draw_blended(0);
        G_FRAMES_NODRAW = 0;
        drew = TRUE;
    } else if (G_INPUTS_PEND) {
        ((Void_t)A_INPUTS)();
        G_INPUTS_PEND = 0;
    } else if (G_MAX_FRAMERATE) {
        /* waiting for the next tick: extra frame, or rest */
        long long t = now_us();
        long to_tick = (long)(G_NEXT_TICK - timeGetTime());
        /* only when the draw (which may wait for vsync) ends before the next tick: ticks must not slip */
        if (t - g_last_draw >= g_draw_us - 500 && (long long)to_tick * 1000 > g_draw_cost + 1500) {
            draw_blended(1);
            drew = TRUE;
        } else if (to_tick >= 2 && g_last_draw + g_draw_us - t >= 2000) {
            Sleep(1);
            g_st.sleeps++;
        }
    }

    void *counter = G_FPSCOUNTER;
    if (counter) ((FpsCount_t)A_FPSCOUNT)(counter, drew, updated);
    stats();
    return exit_requested;
}

/* ---- patching ---- */
static BOOL patch_call(DWORD at, DWORD old_target, void *new_target, const char *what)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    if (p[0] != 0xE8 || at + 5 + *(LONG *)(p + 1) != old_target) {
        gl_log("fps: patch skipped (bytes differ): %s", what);
        return FALSE;
    }
    LONG rel = (LONG)((DWORD)(ULONG_PTR)new_target - (at + 5));
    DWORD old;
    VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return TRUE;
}

/* draw rate gta2.exe aims for in single player from GTA2_FPS (same rule as fps_init); 0 = original 30 fps loop */
int fps_target(void)
{
    char v[16];
    int target = GetEnvironmentVariableA("GTA2_FPS", v, sizeof v) && v[0] ? atoi(v) : 60;
    return target <= 30 ? 0 : target > 500 ? 500 : target;
}

void fps_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;

    int target = 60;
    char v[16];
    if (GetEnvironmentVariableA("GTA2_FPS", v, sizeof v) && v[0]) target = atoi(v);
    if (target <= 30) { gl_log("fps: GTA2_FPS=%s, original 30 fps loop", v); return; }
    if (target > 500) target = 500;
    g_draw_us = 1000000 / target;

    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpc_freq = f.QuadPart;
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    g_qpc_start = c.QuadPart;
    g_alpha = -1;

    /* both or nothing: the sprite wrapper only blends during our own draws */
    BYTE *a = (BYTE *)A_CALL_RUNFRAME, *b = (BYTE *)A_CALL_SPRDRAW;
    if (a[0] != 0xE8 || A_CALL_RUNFRAME + 5 + *(LONG *)(a + 1) != A_RUNFRAME ||
        b[0] != 0xE8 || A_CALL_SPRDRAW + 5 + *(LONG *)(b + 1) != A_SPRDRAW) {
        gl_log("fps: gta2.exe is not the expected version, smooth frame rate off");
        return;
    }
    patch_call(A_CALL_SPRDRAW, A_SPRDRAW, (void *)spr_draw, "Sprite::Draw call");
    patch_call(A_CALL_RUNFRAME, A_RUNFRAME, (void *)fps_run_frame, "RunGameFrame call");
    g_on = 1;
    gl_log("fps: interpolated drawing on, target %d fps (simulation stays at 30 ticks/s; network games unchanged)", target);
}
