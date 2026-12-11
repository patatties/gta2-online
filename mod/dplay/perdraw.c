/* Things gta2.exe (9.6f) advances once per DRAWN frame, made to advance once per game tick, and the exploding
 * scores drawn smoothly and at the screen's real size.
 *
 * The original draws one frame per tick, so a few effects step inside the draw code. With fps.c's 60 fps drawing
 * (and the network game's extra draws while waiting for the other players) they ran twice as fast or faster:
 *
 * - The light transition (ambient level fade, MapRenderer + 0: level, + 4: target, + 8: step per frame): the map
 *   draw 0x472110 calls the fade step 0x46C1A0 once per draw (call at 0x47213A, only with lighting on). Now that
 *   call runs the step once for every tick since the last draw (none in an extra draw between two ticks).
 *
 * - Exploding scores (the numbers that fly up when you score; pool 0x66F5DC, three scores, drawn by
 *   0x4B98B0 from Game::Draw at 0x45A614 unless switched off in GTA2 Manager). The per-tick update 0x4B8F70
 *   counts each score down and then, every tick, spreads its digits (+0x3C, +0x40: offset multipliers), grows
 *   them (-counter at +0x38) and fades them (+0x36, 2 a tick). The draw 0x4B94B0 also pulls the score's world
 *   position (+0x28, +0x2C) towards the middle half of the screen, a quarter of the way per draw: at 60 fps
 *   twice as fast. And it was made for 640x480: the middle half, the digit offsets (21 pixels apart, 7 up) and
 *   the "on screen" test are 640x480 pixels while the projection (0x4B90E0) gives real screen pixels, so on a
 *   1920x1080 screen a score was pulled towards the top left and hidden past x 640 / y 480.
 *   The call at 0x45A614 now goes to scores_draw, which draws the same digits with the same sprite call
 *   (0x4CBA50, sprite type 6, id digit + 163, the score's palette and fade) and:
 *     * pulls once per tick (the first draw after a tick), towards the middle half of the REAL screen, by the
 *       same quarter: the screen distance in original 640-wide pixels of the drawn world (zoom.c's scale) / 255;
 *     * between two ticks draws the score at the blend of its last two pulled positions, and its spread, size
 *       and fade at the blend of the last two ticks (fps.c's draw alpha), so it flies out smoothly at 60 fps;
 *     * places the digits at the HUD's scale (as the target arrows, arrows.c: screen height / 480 on screens
 *       wider than 4:3, else width / 640), the same scale as their size, and tests "on screen" against the real
 *       screen.
 *   The scores' own state (counter, spread, fade) is still only changed by the game's per-tick update.
 *
 * Drawing only: nothing here is read by the simulation, so lockstep network games are untouched.
 * GTA2_PERDRAW=0 turns it off (the original per-draw behaviour, for A/B tests).
 * Test mode: GTA2_TEST_SCORE=<n> pushes a score of 1234 above the local player every n ticks.
 */
#include "gta2online.h"
#include <string.h>
#include <stdlib.h>

/* ---- gta2.exe 9.6f ---- */
#define VA_AMBIENT_CALL  0x47213A   /* MapRenderer::Draw 0x472110: call the ambient fade step (ecx = map renderer) */
#define VA_AMBIENT_STEP  0x46C1A0   /* void __thiscall (MapRenderer*) */
#define VA_SCORES_CALL   0x45A614   /* Game::Draw: call ExplodingScorePool draw (ecx = pool 0x66F5DC) */
#define VA_SCORES_DRAW   0x4B98B0
#define VA_SCORE_PUSH    0x4B91F0   /* void __thiscall (pool, Fix16 x, y, z, u32 score) */
#define VA_PROJECT       0x4B90E0   /* void __thiscall (Camera*, Fix16 x, y, z, Fix16 *sx, Fix16 *sy): screen pixels */
#define VA_DRAW_SPRITE   0x4CBA50   /* stdcall, 11 arguments (see draw_digit) */
#define VA_PLAYER_PED    0x4A5130   /* Ped *__thiscall (Player*) */
#define G_GAME           (*(BYTE *volatile *)0x5EB4FC)
#define G_SCORE_POOL     (*(BYTE *volatile *)0x66F5DC)
#define G_ANG0           (*(volatile WORD *)0x66F7A0)
#define GAME_LOCAL       0x38       /* Player* of this machine */
#define PLAYER_VIEW_CAM  0x14C
#define PED_POS          0x1AC
#define CAM_WIDTH        0x68
#define CAM_HEIGHT       0x6C
#define CAM_UI_SCALE     0xA8

/* ExplodingScore (0x50 bytes) */
#define SC_TOP     0x00             /* index of the highest digit, 0..8 */
#define SC_DIGITS  0x04             /* s32 [9], ones first */
#define SC_X       0x28             /* Fix16 x, y, z */
#define SC_Y       0x2C
#define SC_Z       0x30
#define SC_PALETTE 0x34             /* s16 */
#define SC_ALPHA   0x36             /* u8, 25 at the start, 2 less a tick while it explodes */
#define SC_COUNTER 0x38             /* s32: 2, 1, 0 still; then -1, -2, ... exploding */
#define SC_XMUL    0x3C
#define SC_YMUL    0x40
#define SC_NEXT    0x44
#define POOL_FIRST 0x08             /* first used score (pool + 4: the pool list, its first at + 4) */

#define ONE        (1 << 14)        /* Fix16 */
#define MAX_SCORES 8                /* the game's pool holds 3 */

typedef void (__fastcall *ThisNoArgs)(void *, void *);
typedef void (__fastcall *Project_t)(void *, void *, LONG, LONG, LONG, LONG *, LONG *);
typedef void (__stdcall *Sprite_t)(DWORD type, DWORD id, LONG x, LONG y, DWORD rot, LONG scale, const int *palette_type,
                                   DWORD palette, DWORD a9, DWORD alpha, DWORD a11);
typedef void (__fastcall *Push_t)(void *, void *, LONG, LONG, LONG, DWORD);
typedef void *(__fastcall *ThisPtr)(void *, void *);

/* ticks run since the last ambient step / the last score draw (not rollback's predicted ticks) */
static volatile LONG g_ticks_ambient, g_ticks_scores;
static int g_test_score;            /* GTA2_TEST_SCORE */
static struct { DWORD ticks, draws, ambient, pulls, digits, blended; } g_st;
static DWORD g_st_start;

static void after_tick(void)
{
    if (g_rb_predicting) return;
    g_ticks_ambient++;
    g_ticks_scores++;
    g_st.ticks++;
    if (g_test_score && g_st.ticks % (DWORD)g_test_score == 0 && G_GAME && G_SCORE_POOL) {
        BYTE *pl = *(BYTE **)(G_GAME + GAME_LOCAL);
        BYTE *ped = pl ? ((ThisPtr)VA_PLAYER_PED)(pl, NULL) : NULL;
        if (ped) {
            LONG *p = (LONG *)(ped + PED_POS);
            ((Push_t)VA_SCORE_PUSH)(G_SCORE_POOL, NULL, p[0], p[1], p[2], 1234);
            gl_log("perdraw: test score pushed at %ld,%ld", p[0] >> 14, p[1] >> 14);
        }
    }
}

static void stats(void)
{
    DWORD now = GetTickCount();
    if (!g_st_start) { g_st_start = now; return; }
    if (now - g_st_start < 10000) return;
    if (g_st.ambient || g_st.digits)
        gl_log("perdraw: %lu ms: %lu ticks, %lu draws, ambient steps %lu, score pulls %lu, digits drawn %lu (%lu blended)",
               (unsigned long)(now - g_st_start), g_st.ticks, g_st.draws, g_st.ambient, g_st.pulls, g_st.digits, g_st.blended);
    memset(&g_st, 0, sizeof g_st);
    g_st_start = now;
}

/* ---- light transition ---- */
static void __fastcall ambient_step(void *map, void *edx)
{
    LONG n = g_ticks_ambient;
    g_ticks_ambient = 0;
    if (n > 1000) n = 1000;
    for (LONG i = 0; i < n; i++) ((ThisNoArgs)VA_AMBIENT_STEP)(map, edx);
    g_st.ambient += n;
}

/* ---- exploding scores ---- */
/* digit offsets from the score's spot, 640x480 pixels, per highest digit index (the game's table) */
static const signed char k_sub[9][9] = {
    { 10 }, { 21, 0 }, { 31, 10, -11 }, { 42, 21, 0, -21 }, { 52, 31, 10, -11, -32 }, { 63, 42, 21, 0, -21, -42 },
    { 73, 52, 31, 10, -11, -32, -53 }, { 84, 63, 42, 21, 0, -21, -42, -63 }, { 94, 73, 52, 31, 10, -11, -32, -53, -74 },
};

typedef struct { BYTE *p; LONG prev[2], cur[2]; } Track;
static Track g_track[MAX_SCORES];

static LONG mul(LONG a, LONG b) { return (LONG)(((long long)a * b) >> 14); }

/* the HUD's scale (as widehud.c / arrows.c): screen height / 480 on screens wider than 4:3, else width / 640 */
static LONG hud_scale(BYTE *cam)
{
    int cw = *(int *)(cam + CAM_WIDTH), ch = *(int *)(cam + CAM_HEIGHT);
    if (cw > 0 && ch > 0 && cw * 3 > ch * 4) return (LONG)((long long)ch * ONE / 480);
    return *(LONG *)(cam + CAM_UI_SCALE);
}

static Track *track_of(BYTE *sc)
{
    Track *free_t = NULL;
    for (int i = 0; i < MAX_SCORES; i++) {
        if (g_track[i].p == sc) return &g_track[i];
        if (!g_track[i].p && !free_t) free_t = &g_track[i];
    }
    if (!free_t) { free_t = &g_track[0]; }
    memset(free_t, 0, sizeof *free_t);
    return free_t;
}

/* the game's pull towards the middle half of the screen, for the real screen size, once */
static void pull(BYTE *sc, BYTE *cam, int cw, int ch)
{
    LONG sx, sy, *pos = (LONG *)(sc + SC_X);
    ((Project_t)VA_PROJECT)(cam, NULL, pos[0], pos[1], pos[2], &sx, &sy);
    LONG ws = zoom_world_scale();          /* screen pixels per original 640-wide pixel of the drawn world */
    if (ws <= 0) ws = *(LONG *)(cam + CAM_UI_SCALE);
    if (ws <= 0) ws = ONE;
    LONG lo_x = cw * ONE / 4, hi_x = cw * 3 * (ONE / 4), lo_y = ch * ONE / 4, hi_y = ch * 3 * (ONE / 4);
    LONG dx = sx < lo_x ? lo_x - sx : sx > hi_x ? hi_x - sx : 0;
    LONG dy = sy < lo_y ? lo_y - sy : sy > hi_y ? hi_y - sy : 0;
    /* screen pixels -> original pixels (/ ws) -> the game's step (/ 255), as world Fix16 */
    pos[0] += (LONG)((long long)dx * ONE / ws / 255);
    pos[1] += (LONG)((long long)dy * ONE / ws / 255);
    g_st.pulls++;
}

static void draw_digit(BYTE *sc, int digit, int sub, LONG back, LONG s, LONG sx, LONG sy, LONG cw, LONG ch)
{
    static const int palette_type = 7;
    int xb = digit == 1 ? 4 : 0;
    LONG counter = *(LONG *)(sc + SC_COUNTER);
    LONG ox, oy, size;                      /* Fix16, 640x480 pixels; size in sprite scales */
    if (counter < 0) {                      /* exploding: spread and size from the tick before, plus alpha of a step */
        ox = (*(LONG *)(sc + SC_XMUL) * ONE - back) * (xb - sub);
        oy = -7 * (*(LONG *)(sc + SC_YMUL) * ONE - back);
        size = -counter * ONE - back;
    } else {
        ox = (xb - sub) * ONE;
        oy = -7 * ONE;
        size = ONE;
    }
    LONG x = sx + mul(ox, s), y = sy + mul(oy, s);
    if (x < 0 || x > cw * ONE || y < 0 || y > ch * ONE) return;
    int alpha = sc[SC_ALPHA] + ((back * 2 + ONE / 2) >> 14);
    if (alpha > 255) alpha = 255;
    ((Sprite_t)VA_DRAW_SPRITE)(6, (DWORD)(digit + 163), x, y, G_ANG0, mul(s, size), &palette_type,
                               *(WORD *)(sc + SC_PALETTE), 1, (DWORD)alpha, 1);
    g_st.digits++;
    if (back) g_st.blended++;
}

static void __fastcall scores_draw(BYTE *pool, void *edx)
{
    BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_LOCAL) : NULL;
    g_st.draws++;
    stats();
    if (!pool || !pl) return;
    BYTE *cam = pl + PLAYER_VIEW_CAM;
    int cw = *(int *)(cam + CAM_WIDTH), ch = *(int *)(cam + CAM_HEIGHT);
    if (cw <= 0 || ch <= 0) { ((ThisNoArgs)VA_SCORES_DRAW)(pool, edx); return; }

    BOOL ticked = g_ticks_scores != 0;
    g_ticks_scores = 0;
    int alpha = fps_draw_alpha();           /* -1: not a blended draw (original loop, catch-up) */
    LONG s = hud_scale(cam);
    BYTE *seen[MAX_SCORES]; int nseen = 0;

    for (BYTE *sc = *(BYTE **)(pool + POOL_FIRST); sc; sc = *(BYTE **)(sc + SC_NEXT)) {
        if (nseen < MAX_SCORES) seen[nseen++] = sc;
        LONG *pos = (LONG *)(sc + SC_X);
        Track *t = track_of(sc);
        BOOL known = t->p == sc && pos[0] == t->cur[0] && pos[1] == t->cur[1];
        if (ticked) {                      /* first draw after a tick: the game's pull, once */
            if (known) { t->prev[0] = t->cur[0]; t->prev[1] = t->cur[1]; }
            else { t->prev[0] = pos[0]; t->prev[1] = pos[1]; }
            pull(sc, cam, cw, ch);
            t->p = sc;
            t->cur[0] = pos[0]; t->cur[1] = pos[1];
            known = TRUE;
        }
        LONG save[2] = { pos[0], pos[1] };
        LONG back = 0;                      /* Fix16 part of a step this picture is behind the last tick */
        if (alpha >= 0 && known) {
            pos[0] = t->prev[0] + (LONG)(((long long)(t->cur[0] - t->prev[0]) * alpha) >> 8);
            pos[1] = t->prev[1] + (LONG)(((long long)(t->cur[1] - t->prev[1]) * alpha) >> 8);
        }
        if (alpha >= 0 && *(LONG *)(sc + SC_COUNTER) <= -2) back = (LONG)(256 - alpha) << 6;   /* -1: as the tick before */

        LONG sx, sy;
        ((Project_t)VA_PROJECT)(cam, NULL, pos[0], pos[1], pos[2], &sx, &sy);
        DWORD top = *(DWORD *)(sc + SC_TOP);
        if (top <= 8)
            for (DWORD j = 0; j <= top; j++)
                draw_digit(sc, *(int *)(sc + SC_DIGITS + 4 * (top - j)), k_sub[top][j], back, s, sx, sy, cw, ch);
        pos[0] = save[0]; pos[1] = save[1];
    }
    for (int i = 0; i < MAX_SCORES; i++) {  /* forget scores that are gone */
        if (!g_track[i].p) continue;
        int k = 0;
        while (k < nseen && seen[k] != g_track[i].p) k++;
        if (k == nseen) g_track[i].p = NULL;
    }
}

static BOOL call_is(DWORD at, DWORD target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    return p[0] == 0xE8 && at + 5 + *(LONG *)(p + 1) == target;
}

static void set_call(DWORD at, void *target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    LONG rel = (LONG)((DWORD)(ULONG_PTR)target - (at + 5));
    DWORD old;
    VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
}

void perdraw_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_SCORE", v, sizeof v))
        g_test_score = atoi(v) > 0 ? atoi(v) : 0;
    if (GetEnvironmentVariableA("GTA2_PERDRAW", v, sizeof v) && v[0] == '0') {   /* test scores still pushed: A/B */
        if (g_test_score) tick_add(NULL, after_tick);
        gl_log("perdraw: off (GTA2_PERDRAW=0)");
        return;
    }
    BOOL amb = call_is(VA_AMBIENT_CALL, VA_AMBIENT_STEP), sco = call_is(VA_SCORES_CALL, VA_SCORES_DRAW);
    if (!amb && !sco) { gl_log("perdraw: unknown gta2.exe, unchanged"); return; }
    if (!tick_add(NULL, after_tick)) { gl_log("perdraw: no tick hook, unchanged"); return; }
    if (amb) set_call(VA_AMBIENT_CALL, (void *)ambient_step);
    if (sco) set_call(VA_SCORES_CALL, (void *)scores_draw);
    gl_log("perdraw: light transition %s, exploding scores %s", amb ? "once per tick" : "unchanged (unknown code)",
           sco ? "pulled once per tick, blended between ticks, at the real screen size" : "unchanged (unknown code)");
}
