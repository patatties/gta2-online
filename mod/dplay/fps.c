/* Smooth frame rate for gta2.exe (single player and network games): the game keeps simulating at its own 30 ticks per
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
 * Network games (lockstep, 0x673E2C set) run RunGameFrame's network part, rewritten the same way:
 *   original: if timeGetTime() >= next tick: ExecuteGame, then 0x4626D0 (inputs, send our input, Draw at
 *   0x46278F, then the BLOCKING receive 0x462140 at 0x462794 that waits for every player's input), then
 *   next tick = start time + GetFrameDurationMs (game+0x34: 40 ms at Normal, 25 ticks/s). Nothing else.
 *   net_run_frame does exactly those calls in exactly that order (the simulation and the message order
 *   are untouched), and in addition:
 *   - the call at 0x46278F (Draw in 0x4626D0) goes to net_tick_draw: a blended draw, skipped when the last
 *     draw was less than one draw interval ago (keeps the draws evenly spaced at 25 ticks/s);
 *   - the call at 0x462794 (receive 0x462140) goes to net_receive, which only marks "inside the receive";
 *   - the call at 0x40C255 (NetPlay receive 0x40BEC0 = IDirectPlay::Receive, never waits; the poll inside
 *     ReceiveGameMessage 0x40C120's own up-to-500 ms wait loop) goes to recv_poll: after the original poll
 *     found no message, and only inside net_receive, an extra blended draw may happen while we wait for
 *     the other players;
 *   - between ticks (main loop, before the next tick time) extra draws or Sleep(1), as in single player.
 *   Blending in network games uses the measured tick interval (at least game+0x34, at most twice it), so
 *   the picture also moves evenly when the other players' messages make every tick a little late.
 *   Drop-in catch-up (session.c sets game+0x34 to 1 ms): no extra draws, and the per-tick draw is the
 *   game's own plain draw, at most 5 per second (the screen shows catchup.c's catch-up screen anyway).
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
#define A_CALL_NETDRAW  0x46278F       /* call Draw in do_network_and_local_inputs 0x4626D0 */
#define A_CALL_NETRECV  0x462794       /* call Net_Receive_Players_Inputs 0x462140 in 0x4626D0 */
#define A_NETRECV       0x462140       /* void Net_Receive_Players_Inputs(void): waits for every player */
#define A_CALL_DPRECV   0x40C255       /* call 0x40BEC0 in ReceiveGameMessage 0x40C120's wait loop */
#define A_DPRECV        0x40BEC0       /* bool __thiscall NetPlay::Receive(this, 4 args), ret 0x10, never waits */
#define NET_MIN_FRAME_MS 10            /* shorter network frame period = drop-in catch-up: no extra draws */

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
#define G_RNG           (*(BYTE *volatile *)0x5E8108)   /* +0: tick counter, 0 in a new game */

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
typedef BYTE (__thiscall *DpRecv_t)(void *, void *, void *, void *, void *);

/* ---- state ---- */
static int g_on;                       /* interpolation active (single player) */
static int g_late_input;               /* network games: input step right before the tick (GTA2_LATEINPUT) */
static int g_rb_hold;                  /* rollback.c: confirmed state put back, prediction not run yet: no draws */
static int g_net_on;                   /* network calls patched: interpolation in network games too */
static int g_in_recv;                  /* inside the blocking receive 0x462140 of a network tick */
static DWORD g_net_deadline;           /* network: timeGetTime() at which the next tick is due */
static long long g_net_period;         /* network: measured tick interval in us (smoothed), 0 = none yet */
static long long g_draw_us = 1000000 / 60;   /* target time between draws */
static long long g_qpc_freq, g_qpc_start; /* integer timing: Direct3D may switch the FPU to single precision */
static DWORD g_tick;                   /* our count of executed ticks */
static long long g_tick_time;          /* us of the last tick */
static long long g_last_draw;          /* end of the last draw (single player pacing) */
static long long g_draw_start;         /* start of the last draw (network pacing: draws start every g_draw_us) */
static int g_alpha;                    /* 0..256 during our draws, -1 = no blending */

static BYTE *g_cam_ptr;                /* view camera recorded at the last tick */
static LONG g_cam_prev[4], g_cam_cur[4];      /* x, y, z, zoom (zoom as left by zoom.c) */
static int g_cam_valid;                /* 2: prev and cur are both from this camera */

static long long g_draw_cost = 2000;    /* us a draw takes (recent peak, decays): an extra draw must end before the tick */
/* Vertical sync (dgVoodoo's ForceVerticalSync, fullscreen): the flip in Draw waits for the screen's next refresh,
   so a draw "took" up to a whole refresh even when the picture itself was quick. Counted as cost, that left no
   room for an extra draw between two ticks (the user's 3440x1440 screen: 20+ ms a draw, 30 draws/s). The time
   inside the flip is measured on its own (the call at A_CALL_FLIP), and the decision uses the drawing time
   without it: the wait only moves the next tick a few ms, which the tick schedule (next tick += frame time)
   makes up. Should ticks fall a whole tick behind anyway (a slow screen, not vsync), the full cost is used again
   for VSYNC_BACKOFF_US. */
#define A_CALL_FLIP     0x461971       /* call dword ptr [0x595044] (Vid_FlipBuffers, stdcall 1 argument) in Draw */
#define A_FLIP_PTR      0x595044
#define VSYNC_BACKOFF_US 10000000LL
static long long g_render_cost = 2000;  /* the same without the time inside the flip */
static long long g_flip_us;            /* time inside the flip during the current draw */
static long long g_vsync_backoff_until;
static int g_flip_hooked;
/* Frame pacing with vsync: every picture stays on the screen for the same whole number of refreshes. Drawing every
   g_draw_us (16.7 ms) on a 144 Hz screen put each picture on the screen for 2 or 3 refreshes (13.9 / 20.8 ms):
   uneven steps, a judder. With vsync (the flips wait: their time is recorded) and a known refresh period
   (EnumDisplaySettings, or GTA2_TEST_VSYNC), a picture is shown for N = refresh rate / target fps refreshes (at
   least 1, rounded down so the rate is never below the target: 60 Hz 1, 120/144 Hz 2 = 60/72 fps, 240 Hz 4):
   the next draw starts so that its drawing ends a quarter refresh before the N-th refresh after the last flip
   (it cannot make an earlier one), and its blend is taken for the moment its flip will show it, not for when it starts. */
static long long g_flip_end;           /* end of the last flip (us) */
static long long g_flip_wait_avg;      /* time inside the flip per draw, smoothed */
static long long g_refresh_us;         /* the screen's refresh period, 0 = not known */
static int g_vsync;                    /* the flips wait for the screen (hysteresis on g_flip_wait_avg) */
static int g_refreshes;                /* N: refreshes per picture while vsync paced */
static struct { DWORD ticks, draws, extra, sleeps, sprites, snaps, misses, late, recv_draws, skipped, backoffs, nd_extra, nd_time, held_n, held_other; long long nd_to, prewait_us, tick_us, tick_max; long long draw_max, recv_us, flip_us; } g_st;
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

static long long g_test_vsync_us;      /* test mode: GTA2_TEST_VSYNC=<Hz> makes every flip wait for a pretend refresh */

static void refresh_update(void)       /* the screen's refresh period */
{
    if (g_test_vsync_us) { g_refresh_us = g_test_vsync_us; }
    else {
        DEVMODEA dm;
        memset(&dm, 0, sizeof dm);
        dm.dmSize = sizeof dm;
        g_refresh_us = EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? 1000000 / dm.dmDisplayFrequency : 0;
    }
    g_refreshes = g_refresh_us > 0 ? (int)((g_draw_us + g_refresh_us / 10) / g_refresh_us) : 0;
    if (g_refreshes < 1) g_refreshes = 1;
}

static int vsync_paced(long long t)
{
    return g_flip_hooked && g_vsync && g_refresh_us > 0 && g_flip_end && t >= g_vsync_backoff_until;
}

/* microseconds until the next draw may start (0 or less: now) */
static long long due_in(long long t)
{
    if (vsync_paced(t)) {
        long long r = g_refresh_us, n = g_refreshes;
        /* start so that the drawing (without the flip) ends a quarter refresh before the N-th refresh: late enough
           that it cannot make an earlier one, early enough to make that one (a draw cost up to 3/4 refresh slack) */
        long long at = g_flip_end;
        if (n > 1 && n * r - g_render_cost - r / 4 > 0) at += n * r - g_render_cost - r / 4;
        /* never faster than one picture per N refreshes, should the flips stop waiting (a hidden or minimised window) */
        long long min_start = g_draw_start + n * r - 1000;
        return (at > min_start ? at : min_start) - t;
    }
    return g_draw_start + g_draw_us - 500 - t;
}

/* ---- sprite positions per tick: open addressing on the sprite pointer ---- */
typedef struct {
    BYTE *spr;
    short id;
    DWORD tick;                        /* tick of cur */
    LONG cur[3], prev[3];
    short rcur, rprev;
    BYTE hist;                         /* prev is where it was drawn last tick (else: new, or not drawn last tick) */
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
            e->hist = 1;
        } else {                       /* new or not drawn last tick: no history */
            memcpy(e->prev, pos, sizeof e->prev);
            e->rprev = *rot;
            e->hist = 0;
        }
        memcpy(e->cur, pos, sizeof e->cur);
        e->rcur = *rot;
        e->tick = g_tick;
    }
    int snap = labs(e->cur[0] - e->prev[0]) > SNAP_XY || labs(e->cur[1] - e->prev[1]) > SNAP_XY ||
               labs(e->cur[2] - e->prev[2]) > SNAP_Z;
    int moved = !snap && (memcmp(e->prev, e->cur, sizeof e->cur) || e->rprev != e->rcur);
    LONG want[3];
    short want_rot = *rot;
    memcpy(want, pos, sizeof want);
    if (moved) {
        for (int i = 0; i < 3; i++) want[i] = lerp(e->prev[i], e->cur[i], g_alpha);
        int d = e->rcur - e->rprev;    /* shortest way round */
        if (d > 720) d -= 1440;
        if (d < -720) d += 1440;
        int r = e->rprev + ((d * g_alpha) >> 8);
        if (r < 0) r += 1440;
        if (r >= 1440) r -= 1440;
        want_rot = (short)r;
    }
    /* rollback: other players glide over a correction of their predicted place (smooth.c) */
    int smoothed = G_NETGAME && smooth_draw(spr, g_tick, g_alpha, e->hist && !snap, want, &want_rot);
    if (snap) g_st.snaps++;
    if (!moved && !smoothed) { draw(spr); return; }

    LONG save_pos[3];
    short save_rot = *rot;
    memcpy(save_pos, pos, sizeof save_pos);
    BYTE *shape = *(BYTE **)(spr + SPR_VSHAPE);
    BYTE save_shape[SHAPE_SIZE];
    if (shape) memcpy(save_shape, shape, SHAPE_SIZE);

    memcpy(pos, want, sizeof want);
    *rot = want_rot;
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
    if (G_NETGAME && g_net_period > period) period = g_net_period < 2 * period ? g_net_period : 2 * period;
    long long t_img = now_us();
    if (vsync_paced(t_img)) {           /* the moment the flip will show it, less the N refreshes it stays: evenly spaced */
        long long r = g_refresh_us, disp = g_flip_end + g_refreshes * r;
        while (disp < t_img + g_render_cost) disp += r;
        t_img = disp - g_refreshes * r;
    }
    long long a = period > 0 ? (t_img - g_tick_time) * 256 / period : 256;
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
    g_draw_start = t0;
    g_flip_us = 0;
    ((Void_t)A_DRAW)();
    long long cost = now_us() - t0, render = cost - g_flip_us;
    g_draw_cost = cost > g_draw_cost * 7 / 8 ? cost : g_draw_cost * 7 / 8;
    g_render_cost = render > g_render_cost * 7 / 8 ? render : g_render_cost * 7 / 8;
    g_st.flip_us += g_flip_us;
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
    gl_log("fps: %lu ms: ticks/s %lu.%lu, draws/s %lu.%lu (extra %lu.%lu), sleeps/s %lu, late ticks %lu, longest draw %lu us, "
           "flip wait %lu us/draw, draw cost %lu us (without flip %lu), vsync backoffs %lu, blended sprites %lu, snaps %lu, table misses %lu",
           (unsigned long)ms, PER_S10(g_st.ticks) / 10, PER_S10(g_st.ticks) % 10, PER_S10(g_st.draws) / 10, PER_S10(g_st.draws) % 10,
           PER_S10(g_st.extra) / 10, PER_S10(g_st.extra) % 10, PER_S10(g_st.sleeps) / 10, g_st.late, (unsigned long)g_st.draw_max,
           (unsigned long)(g_st.draws ? g_st.flip_us / g_st.draws : 0), (unsigned long)g_draw_cost, (unsigned long)g_render_cost,
           g_st.backoffs, g_st.sprites, g_st.snaps, g_st.misses);
    refresh_update();
    if (g_flip_hooked && (g_vsync || g_st.held_n || g_st.held_other))
        gl_log("fps: vsync %s, refresh %lu us, %d refreshes per picture: pictures shown that long %lu, other %lu",
               g_vsync ? "on" : "off", (unsigned long)g_refresh_us, g_refreshes, g_st.held_n, g_st.held_other);
    if (G_NETGAME && G_GAME)
        gl_log("fps: network: frame %d ms, tick interval %lu us, waiting for players %lu ms/s, draws while waiting %lu, per-tick draws skipped %lu, "
               "no extra draw: catch-up %lu, too close to the tick %lu (avg %ld ms to go), rollback wait for the host %lu ms/s, tick step avg %lu us max %lu us",
               ((FrameMs_t)A_FRAMEMS)(G_GAME), (unsigned long)g_net_period, (unsigned long)(g_st.recv_us / ms),
               g_st.recv_draws, g_st.skipped, g_st.nd_extra, g_st.nd_time,
               g_st.nd_time ? (long)(g_st.nd_to / g_st.nd_time) : 0L, (unsigned long)(g_st.prewait_us / ms),
               (unsigned long)(g_st.ticks ? g_st.tick_us / g_st.ticks : 0), (unsigned long)g_st.tick_max);
#undef PER_S10
    memset(&g_st, 0, sizeof g_st);
    g_st_start = t;
}

/* RunGameFrame 0x462A30, single-player part rewritten with extra draws; network games unchanged */
static BOOL __cdecl net_run_frame(void);

static BOOL __cdecl fps_run_frame(void)
{
    if (G_NETGAME && g_net_on && G_GAME) return net_run_frame();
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
        if (G_MAX_FRAMERATE && g_flip_hooked && (long)(time - G_NEXT_TICK) > 25) {   /* a whole tick behind: draws too slow */
            if (now_us() >= g_vsync_backoff_until) g_st.backoffs++;
            g_vsync_backoff_until = now_us() + VSYNC_BACKOFF_US;
        }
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
        long long wait = vsync_paced(now_us()) ? due_in(now_us()) : 0;
        if (wait <= 0) {
            draw_blended(0);
            G_FRAMES_NODRAW = 0;
            drew = TRUE;
        } else if (wait >= 1500) {     /* vsync pacing: the picture before stays its N refreshes */
            Sleep(1);
            g_st.sleeps++;
        }
    } else if (G_INPUTS_PEND && !G_MAX_FRAMERATE) {
        /* RunGameFrame reads the input right after the draw, then waits up to a whole tick: a key pressed in
           that wait counts only a tick later. With a tick rate, the pending input step is left to the tick
           branch above, right before ExecuteGame (same calls, same order: only read later, less input lag). */
        ((Void_t)A_INPUTS)();
        G_INPUTS_PEND = 0;
    } else if (G_MAX_FRAMERATE) {
        /* waiting for the next tick: extra frame, or rest */
        long long t = now_us();
        long to_tick = (long)(G_NEXT_TICK - timeGetTime());
        /* draws start every g_draw_us (with vsync the flip ends each one at a refresh, so pacing by the start); an
           extra draw only when its drawing (without a vsync wait) ends before the next tick: ticks must not slip */
        long long cost = g_flip_hooked && t >= g_vsync_backoff_until ? g_render_cost : g_draw_cost;
        if (due_in(t) <= 0 && (long long)to_tick * 1000 > cost + 1500) {
            draw_blended(1);
            drew = TRUE;
        } else if (to_tick >= 2 && due_in(t) >= 1500) {
            Sleep(1);
            g_st.sleeps++;
        }
    }

    void *counter = G_FPSCOUNTER;
    if (counter) ((FpsCount_t)A_FPSCOUNT)(counter, drew, updated);
    stats();
    return exit_requested;
}

/* ---- network games ---- */
static int net_extra_ok(void)          /* extra draws allowed (not during drop-in catch-up) */
{
    return ((FrameMs_t)A_FRAMEMS)(G_GAME) >= NET_MIN_FRAME_MS;
}

/* an extra draw if one is due; the next tick is due at g_net_deadline (timeGetTime ms) */
static int net_try_draw(int in_recv)
{
    if (g_rb_hold) return 0;
    long long t = now_us();
    if (due_in(t) > 0) return 0;
    if (!net_extra_ok()) { g_st.nd_extra++; return 0; }
    long to_tick = (long)(g_net_deadline - timeGetTime());
    /* the draw must end before the tick is due; once we are late anyway (waiting for the other players'
       messages), one draw per draw interval keeps the picture moving */
    if ((long long)to_tick * 1000 > g_draw_cost + 1500 || (in_recv && to_tick <= 0 && due_in(t) <= (vsync_paced(t) ? 0 : -500))) {
        draw_blended(1);
        if (in_recv) g_st.recv_draws++;
        return 1;
    }
    g_st.nd_time++;
    g_st.nd_to += to_tick;
    return 0;
}

/* the call at 0x46278F: the game's one draw per network tick */
static void __cdecl net_tick_draw(void)
{
    if (!G_NETGAME || !g_net_on || !G_GAME || !net_extra_ok()) {   /* catch-up: the game's plain draw */
        if (ses_catchup_progress() >= 0) {   /* drop-in catch-up: the picture is the catch-up screen (catchup.c), */
            static DWORD last;               /* so a few draws per second are enough and the recompute runs faster */
            DWORD now = GetTickCount();
            if (now - last < 200) { g_st.skipped++; return; }
            last = now;
        }
        g_alpha = -1;
        ((Void_t)A_DRAW)();
        g_draw_start = g_last_draw = now_us();
        g_st.draws++;
        return;
    }
    if (g_rb_hold) { g_st.skipped++; return; }   /* rollback: the state is behind the picture until the prediction runs */
    if (due_in(now_us()) > 0) { g_st.skipped++; return; }   /* drawn very recently (or, with vsync, the last picture's refreshes are not over) */
    draw_blended(0);
}

/* the call at 0x462794: the blocking receive of every player's input for the next tick */
static void __cdecl net_receive(void)
{
    long long t0 = now_us();
    g_in_recv = 1;
    ((Void_t)A_NETRECV)();
    g_in_recv = 0;
    g_st.recv_us += now_us() - t0;
}

/* the call at 0x40C255: one poll for a message inside ReceiveGameMessage's wait loop */
static BYTE __fastcall recv_poll(void *self, void *edx_unused, void *a, void *b, void *c, void *d)
{
    BYTE got = ((DpRecv_t)A_DPRECV)(self, a, b, c, d);
    if (!got && g_in_recv && G_NETGAME && g_net_on && G_GAME) net_try_draw(1);
    return got;
}

/* session.c, host-paced client: waiting for the host's input for its own place (inside 0x4626D0, before the
 * receive): extra blended draws as while waiting in the receive */
void fps_net_wait(void)
{
    if (G_NETGAME && g_net_on && G_GAME) net_try_draw(1);
}

/* RunGameFrame 0x462A30, network part: the same calls in the same order, extra draws in between */
static BOOL __cdecl net_run_frame(void)
{
    BOOL exit_requested = FALSE;
    DWORD time = timeGetTime();

    if (time >= G_NEXT_TICK) {
        if ((long)(time - G_NEXT_TICK) > 2) g_st.late++;        /* tick started more than 2 ms late */
        long long tk0 = now_us();
        /* late input step: the inputs of the next tick are read, sent and received right before that tick instead
           of right after the previous one (40 ms earlier). The calls stay in the same order (ExecuteGame, input
           step, ExecuteGame, ...): the very first tick of a game still has no input step before it. */
        static BYTE *li_game; static DWORD li_execs, li_last_count; static BOOL li_late;
        DWORD count = G_RNG ? *(DWORD *)G_RNG : 0;
        if (G_GAME != li_game || (count == 0 && li_last_count != 0)) { li_game = G_GAME; li_execs = 0; }   /* a new game */
        li_last_count = count;
        if (li_execs == 0)                 /* decided once per game: switching mid-game would change the call order */
            li_late = g_late_input == 1 || (g_late_input == 2 && !ses_is_host()) || rb_wanted();
        BOOL want_late = li_late;
        BOOL rb = li_execs > 0 && want_late && rb_active();   /* rollback.c: predict after this tick */
        if (rb) {                          /* a client waits for the host's frame here, while the predicted picture */
            long long w0 = now_us();       /* can still be drawn (not after the restore below: no draws there) */
            DWORD nf = slots_last_frame() + 1;
            while (!ses_input_ready(nf) && now_us() - w0 < 500000) {
                net_try_draw(1);
                Sleep(1);
            }
            g_st.prewait_us += now_us() - w0;
        }
        if (li_execs > 0 && want_late) { rb_tick_start(); g_rb_hold = rb; }   /* the last tick may have left a predicted state */
        BOOL late_in = want_late && li_execs > 0;
        BOOL first_late = want_late && li_execs == 0;   /* first tick: no input step at all */
        li_execs++;
        if (late_in) {
            g_net_deadline = time + ((FrameMs_t)A_FRAMEMS)(G_GAME);
            ((Void_t)A_INPUTS)();
        }
        inlat_observe();                                           /* tests: GTA2_TEST_INPUTLAT */
        if (rb_proof()) rb_proof_tick(g_tick);                     /* tests: made-up ticks, undone (rollback.c) */
        exit_requested = ((Execute_t)A_EXECUTE)() & 0xFF;
        long long t = now_us();
        int frame_ms = ((FrameMs_t)A_FRAMEMS)(G_GAME);
        long long iv = t - g_tick_time;
        if (!g_net_period || frame_ms < NET_MIN_FRAME_MS) g_net_period = (long long)frame_ms * 1000;
        else if (iv > 0 && iv < 4LL * frame_ms * 1000) g_net_period += (iv - g_net_period) / 8;
        g_tick++;
        g_tick_time = t;
        g_st.ticks++;
        if (rb) { rb_tick_end(slots_last_frame(), exit_requested); g_rb_hold = 0; }   /* saved, P ticks predicted */
        else if (g_rb_hold) g_rb_hold = 0;
        cam_record();                        /* rollback: the predicted camera */
        if (rb && due_in(now_us()) <= 0) draw_blended(0);   /* the per-tick draw (the one in the input step was skipped) */
        g_net_deadline = time + frame_ms;    /* what the game sets below (unless 0x4626D0 changes the period) */
        if (!late_in && !first_late) {
            ((Void_t)A_INPUTS)();            /* inputs, send, draw (net_tick_draw), receive (net_receive) */
        }
        G_NEXT_TICK = time + ((FrameMs_t)A_FRAMEMS)(G_GAME);
        g_net_deadline = G_NEXT_TICK;
        long long tk = now_us() - tk0;
        g_st.tick_us += tk;
        if (tk > g_st.tick_max) g_st.tick_max = tk;
    } else {
        g_net_deadline = G_NEXT_TICK;
        if (!net_try_draw(0)) {
            long to_tick = (long)(G_NEXT_TICK - timeGetTime());
            if (to_tick >= 2 && due_in(now_us()) >= 1500) {
                Sleep(1);
                g_st.sleeps++;
            }
        }
    }

    void *counter = G_FPSCOUNTER;
    if (counter) ((FpsCount_t)A_FPSCOUNT)(counter, 0, 0);   /* the network path never reports drew/updated */
    stats();
    return exit_requested;
}

/* ---- patching ---- */
typedef void (__stdcall *Flip_t)(void *);
static void __stdcall flip_hook(void *arg)
{
    long long t = now_us();
    (*(Flip_t *)(ULONG_PTR)A_FLIP_PTR)(arg);
    if (g_test_vsync_us) {   /* test mode: wait for the next refresh of a pretend screen, as vsync does */
        long long next = (now_us() / g_test_vsync_us + 1) * g_test_vsync_us;
        while (now_us() < next) { if (next - now_us() > 1500) Sleep(1); }
    }
    long long end = now_us(), wait = end - t;
    g_flip_us += wait;
    g_flip_wait_avg += (wait - g_flip_wait_avg) / 8;
    if (!g_vsync && g_flip_wait_avg > 1000) g_vsync = 1;
    else if (g_vsync && g_flip_wait_avg < 300) g_vsync = 0;
    if (g_flip_end && g_refresh_us > 0 && g_vsync) {   /* how many refreshes the last picture was shown */
        long long k = (end - g_flip_end + g_refresh_us / 2) / g_refresh_us;
        if (k == g_refreshes) g_st.held_n++; else g_st.held_other++;
    }
    if (!g_refresh_us && !g_flip_end) refresh_update();
    g_flip_end = end;
}

/* "call dword ptr [A_FLIP_PTR]" (6 bytes) -> "call flip_hook; nop" */
static void hook_flip(void)
{
    static const BYTE orig[6] = { 0xFF, 0x15, 0x44, 0x50, 0x59, 0x00 };
    BYTE *p = (BYTE *)(ULONG_PTR)A_CALL_FLIP, repl[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    if (memcmp(p, orig, 6)) { gl_log("fps: patch skipped (bytes differ): flip call"); return; }
    LONG rel = (LONG)((DWORD)(ULONG_PTR)flip_hook - (A_CALL_FLIP + 5));
    memcpy(repl + 1, &rel, 4);
    DWORD old;
    VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p, repl, 6);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    g_flip_hooked = 1;
}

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

/* smooth.c: our count of executed ticks (the draws after tick n blend towards it) */
DWORD fps_tick(void) { return g_tick; }

/* explo.c: how far the picture being drawn is from the previous tick to the current one (0..256), -1 outside our
   blended draws (the original 30 fps loop, drop-in catch-up) */
int fps_draw_alpha(void) { return g_alpha; }

/* rollback.c: the confirmed state was put back outside a tick (a window message): no draws until the next tick
 * has predicted again */
void fps_rb_hold(void) { g_rb_hold = 1; }

/* draw rate gta2.exe aims for in single player from GTA2_FPS (same rule as fps_init); 0 = original 30 fps loop */
int fps_target(void)
{
    char v[16];
    int target = GetEnvironmentVariableA("GTA2_FPS", v, sizeof v) && v[0] ? atoi(v) : portreg_get_own("Smooth60fps", 1) ? 60 : 30;
    return target <= 30 ? 0 : target > 500 ? 500 : target;
}

void fps_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;

    char v[16] = "";
    int target = fps_target();          /* GTA2_FPS, else the "60 fps" switch in GTA2 Manager's Video tab */
    if (!target) { gl_log("fps: original 30 fps loop (%s)", v[0] || GetEnvironmentVariableA("GTA2_FPS", v, sizeof v) ? "GTA2_FPS" : "switched off in GTA2 Manager"); return; }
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
    hook_flip();
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_VSYNC", v, sizeof v) && atoi(v) > 0)
        g_test_vsync_us = 1000000 / atoi(v);
    refresh_update();
    /* network games: all three network calls or none (then network games keep the original loop) */
    BYTE *n1 = (BYTE *)A_CALL_NETDRAW, *n2 = (BYTE *)A_CALL_NETRECV, *n3 = (BYTE *)A_CALL_DPRECV;
    if (n1[0] == 0xE8 && A_CALL_NETDRAW + 5 + *(LONG *)(n1 + 1) == A_DRAW &&
        n2[0] == 0xE8 && A_CALL_NETRECV + 5 + *(LONG *)(n2 + 1) == A_NETRECV &&
        n3[0] == 0xE8 && A_CALL_DPRECV + 5 + *(LONG *)(n3 + 1) == A_DPRECV) {
        patch_call(A_CALL_NETDRAW, A_DRAW, (void *)net_tick_draw, "network Draw call");
        patch_call(A_CALL_NETRECV, A_NETRECV, (void *)net_receive, "network receive call");
        patch_call(A_CALL_DPRECV, A_DPRECV, (void *)recv_poll, "network message poll call");
        g_net_on = 1;
        g_late_input = GetEnvironmentVariableA("GTA2_LATEINPUT", v, sizeof v) ? atoi(v) : 1;   /* default on; 0 off, 2 (tests): clients only */
    } else gl_log("fps: network calls differ, network games keep the original loop");
    patch_call(A_CALL_RUNFRAME, A_RUNFRAME, (void *)fps_run_frame, "RunGameFrame call");
    g_on = 1;
    gl_log("fps: interpolated drawing on, target %d fps (simulation unchanged: 30 ticks/s in single player, "
           "network games at their own rate; network games: %s%s)", target, g_net_on ? "on" : "off", g_late_input ? ", input step right before the tick" : "");
}
