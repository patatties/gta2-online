/* Rollback, drawing only: other players glide to their corrected place instead of jumping (GTA2_RB_SMOOTH).
 *
 * With prediction (rollback.c) every network tick draws a state predicted P ticks ahead of the confirmed one. Other
 * players' inputs in those ticks are a guess (rbinput.c), so when their real input arrives the new prediction puts
 * them somewhere else than the last one did: a correction. fps.c blends each sprite from where it was drawn at the
 * end of the last tick to where it is now, so a correction used to be crammed into one tick (40 ms): a visible jump
 * of up to half a block.
 *
 * Here, per other player (the sprite it is drawn with: its ped's, or the car's it drives):
 *   - rollback.c calls smooth_frame() at every tick of the prediction loop (the confirmed state is k = 0). At the
 *     frame where the last tick's prediction ended (E), the position predicted now for E is compared with the one
 *     predicted then: the difference c is the correction (what the draw would have to jump).
 *   - fps.c calls smooth_draw() for every blended sprite draw. For the tick of a correction the blend fps.c makes
 *     (from the old position at E to the new one at E+1) is moved by (1 - alpha) * c, so it runs from the new
 *     position at E instead, and an offset O(t) is added that starts at (offset left over) - c, so the very first
 *     draw is exactly where the last one ended. O fades out linearly over SMOOTH_TICKS ticks; per draw, with fps.c's
 *     alpha, so it glides at the draw rate.
 * Only drawing changes: fps.c moves the sprite for the draw and puts it back exactly, as it already does for the
 * blend. Nothing here is game memory or RB_STATE, nothing is read by the simulation. The local player is never
 * touched. Offsets drop to zero (a snap, as before) on corrections over SNAP_C, when the player's sprite changes
 * (in or out of a car, respawn), when the sprite was not blended (new, or off screen last tick), on a new game, and
 * whenever a tick ran without prediction (drop-in catch-up, classic netcode).
 *
 * GTA2_RB_SMOOTH=0 (tests): everything is measured, nothing applied (A/B). The 10 s rollback log line is followed by
 * "rollback: smoothing: ..." (corrections, their size, the largest offset drawn, per-draw steps and step changes of
 * other players). */
#include "gta2online.h"
#include <string.h>

#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define GAME_PLAYERS    0x04
#define GAME_LOCAL_PL   0x38
#define PL_PED          0x2C4
#define PED_CHAR        0x168          /* Char*: the ped's game object (Ped::GetSprite 0x434B80) */
#define PED_CAR         0x16C          /* Car* it is in, or 0 */
#define CHAR_SPRITE     0x80
#define CAR_SPRITE      0x50
#define SPR_ROT         0x00           /* Ang16, 0..1439 */
#define SPR_POS         0x14           /* Fix16 x, y, z */

#define BLOCK           16384
#define SNAP_C          (BLOCK * 3 / 2) /* a correction this large is a jump (respawn, teleport): no glide */
#define MAX_OFS         BLOCK           /* an offset never goes further than one block */
#define SMOOTH_TICKS    2               /* a correction fades out over this many ticks */

typedef struct {
    BYTE *pl, *spr;                    /* player and the sprite drawn for it at the last prediction's end */
    DWORD end_frame; LONG end[3]; int end_rot; BOOL have_end;   /* last prediction's end: frame and place */
    LONG now[3]; int now_rot; BOOL have_now;                    /* this prediction at end_frame */
    LONG oset[3]; int orot; DWORD otick;                        /* offset at the start of tick otick, fades out */
    LONG corr[3]; int crot; DWORD ctick;                        /* this tick's correction (1 - alpha) part */
    LONG last[3]; LONG step[3]; DWORD last_draw; BOOL have_last, have_step;   /* stats: per-draw steps */
} Sm;

static Sm g_sm[6];
static int g_apply = 1;                /* GTA2_RB_SMOOTH=0: measure only */
static BYTE *g_game;
static DWORD g_last_tick;              /* fps.c tick of the last smooth_frame end */
static struct { DWORD corr, snaps, resets; double sum; LONG max; LONG max_ofs; DWORD steps; double step_sum; LONG step_max, jerk_max; DWORD jerks_big; } g_st;

DWORD fps_tick(void);

static int ang_diff(int a, int b)      /* a - b, the short way round */
{
    int d = a - b;
    while (d > 720) d -= 1440;
    while (d < -720) d += 1440;
    return d;
}

static BYTE *player_sprite(BYTE *pl)
{
    BYTE *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
    if (!ped) return NULL;
    BYTE *car = *(BYTE **)(ped + PED_CAR);
    if (car) return *(BYTE **)(car + CAR_SPRITE);
    BYTE *ch = *(BYTE **)(ped + PED_CHAR);
    return ch ? *(BYTE **)(ch + CHAR_SPRITE) : NULL;
}

static void forget(Sm *s) { memset(s, 0, sizeof *s); }

void smooth_reset(void)
{
    for (int i = 0; i < 6; i++) if (g_sm[i].pl) g_st.resets++;
    memset(g_sm, 0, sizeof g_sm);
}

/* rollback.c, inside the prediction loop: the state now is frame f (k = 0: the confirmed one, last: the end) */
void smooth_frame(DWORD f, BYTE *game, int np, int last)
{
    if (game != g_game) { smooth_reset(); g_game = game; }
    BYTE *local = *(BYTE **)(game + GAME_LOCAL_PL);
    DWORD tick = fps_tick();
    BYTE *local_spr = player_sprite(local);           /* a passenger in the local player's car: never moved */
    if (np > 6) np = 6;
    for (int i = 0; i < 6; i++) {
        Sm *s = &g_sm[i];
        BYTE *pl = i < np ? *(BYTE **)(game + GAME_PLAYERS + 4 * i) : NULL;
        if (!pl || pl == local) { if (s->pl) forget(s); continue; }
        if (s->pl != pl) { forget(s); s->pl = pl; }
        BYTE *spr = player_sprite(pl);
        if (spr == local_spr) spr = NULL;
        if (s->have_end && s->end_frame == f && spr && spr == s->spr) {
            memcpy(s->now, spr + SPR_POS, sizeof s->now);
            s->now_rot = *(short *)(spr + SPR_ROT);
            s->have_now = TRUE;
        }
        if (!last) continue;
        /* the end of this prediction: the correction of the place drawn last tick, then remember this end */
        if (s->have_now && tick == g_last_tick + 1) {
            LONG c[3]; int cr = ang_diff(s->now_rot, s->end_rot);
            LONG size = 0;
            for (int k = 0; k < 3; k++) { c[k] = s->now[k] - s->end[k]; size += labs(c[k]); }
            /* what is left of the offset at the start of this tick */
            LONG left[3]; int lrot = 0;
            int age = (int)(tick - s->otick);
            for (int k = 0; k < 3; k++) left[k] = age < SMOOTH_TICKS ? s->oset[k] * (SMOOTH_TICKS - age) / SMOOTH_TICKS : 0;
            if (age < SMOOTH_TICKS) lrot = s->orot * (SMOOTH_TICKS - age) / SMOOTH_TICKS;
            if (labs(c[0]) > SNAP_C || labs(c[1]) > SNAP_C || labs(c[2]) > SNAP_C) {
                g_st.snaps++;
                memset(s->oset, 0, sizeof s->oset); s->orot = 0; memset(s->corr, 0, sizeof s->corr); s->crot = 0;
            } else if (size || cr) {
                g_st.corr++; g_st.sum += size; if (size > g_st.max) g_st.max = size;
                for (int k = 0; k < 3; k++) {
                    s->oset[k] = left[k] - c[k];
                    if (s->oset[k] > MAX_OFS) s->oset[k] = MAX_OFS;
                    if (s->oset[k] < -MAX_OFS) s->oset[k] = -MAX_OFS;
                }
                s->orot = lrot - cr; s->otick = tick;
                memcpy(s->corr, c, sizeof c); s->crot = cr; s->ctick = tick;
            }
        } else if (!s->have_now) {
            memset(s->oset, 0, sizeof s->oset); s->orot = 0;   /* nothing to compare: no glide (sprite changed, a gap) */
        }
        s->have_now = FALSE;
        s->spr = spr;
        s->have_end = spr != NULL;
        if (spr) { memcpy(s->end, spr + SPR_POS, sizeof s->end); s->end_rot = *(short *)(spr + SPR_ROT); s->end_frame = f; }
    }
    if (last) g_last_tick = tick;
}

/* fps.c, a blended draw of a sprite at tick `tick`, alpha 0..256; pos/rot = what fps.c is about to draw (the blend);
 * blended: fps.c blends this sprite from where it was drawn last tick (else: no glide, the entry snaps).
 * Returns nonzero when pos/rot were changed. */
int smooth_draw(BYTE *spr, DWORD tick, int alpha, int blended, LONG pos[3], short *rot)
{
    Sm *s = NULL;
    for (int i = 0; i < 6; i++) if (g_sm[i].spr == spr && g_sm[i].pl) { s = &g_sm[i]; break; }
    if (!s) return 0;
    if (!blended || tick != g_last_tick) {                /* off screen last tick, or a tick without prediction */
        memset(s->oset, 0, sizeof s->oset); s->orot = 0; s->ctick = 0;
        s->have_last = s->have_step = FALSE;
        return 0;
    }
    LONG o[3]; int orot = 0;
    int age256 = (int)(tick - s->otick) * 256 + alpha;    /* time since the offset was set, 1/256 ticks */
    int fade = age256 < SMOOTH_TICKS * 256 ? SMOOTH_TICKS * 256 - age256 : 0;
    for (int k = 0; k < 3; k++) o[k] = (LONG)((long long)s->oset[k] * fade / (SMOOTH_TICKS * 256));
    orot = s->orot * fade / (SMOOTH_TICKS * 256);
    if (s->ctick == tick) {
        for (int k = 0; k < 3; k++) o[k] += (LONG)((long long)s->corr[k] * (256 - alpha) / 256);
        orot += s->crot * (256 - alpha) / 256;
    }
    LONG drawn[3];
    for (int k = 0; k < 3; k++) drawn[k] = pos[k] + (g_apply ? o[k] : 0);
    /* stats: size of the offset, steps between two draws and how much a step differs from the one before */
    LONG osz = labs(o[0]) + labs(o[1]);
    if (osz > g_st.max_ofs) g_st.max_ofs = osz;
    if (s->have_last) {
        LONG st[3]; for (int k = 0; k < 3; k++) st[k] = drawn[k] - s->last[k];
        LONG ssz = labs(st[0]) + labs(st[1]);
        g_st.steps++; g_st.step_sum += ssz; if (ssz > g_st.step_max) g_st.step_max = ssz;
        if (s->have_step) {
            LONG j = labs(st[0] - s->step[0]) + labs(st[1] - s->step[1]);
            if (j > g_st.jerk_max) g_st.jerk_max = j;
            if (j > BLOCK / 8) g_st.jerks_big++;
        }
        memcpy(s->step, st, sizeof st); s->have_step = TRUE;
    }
    memcpy(s->last, drawn, sizeof drawn); s->have_last = TRUE;
    if (!g_apply || (!o[0] && !o[1] && !o[2] && !orot)) return 0;
    memcpy(pos, drawn, sizeof drawn);
    int r = *rot + orot;
    while (r < 0) r += 1440;
    while (r >= 1440) r -= 1440;
    *rot = (short)r;
    return 1;
}

/* rollback.c, every 10 s with its own line */
void smooth_log(void)
{
    gl_log("rollback: smoothing %s: %lu corrections of other players (avg %.0f, max %ld), %lu snaps, %lu resets, largest offset drawn %ld; "
           "other players' draw steps %lu, avg %.0f max %ld, step change max %ld, %lu over 1/8 block (Fix16, 16384 = a block)",
           g_apply ? "on" : "off (measured only)", (unsigned long)g_st.corr, g_st.corr ? g_st.sum / g_st.corr : 0.0, (long)g_st.max,
           (unsigned long)g_st.snaps, (unsigned long)g_st.resets, (long)g_st.max_ofs, (unsigned long)g_st.steps,
           g_st.steps ? g_st.step_sum / g_st.steps : 0.0, (long)g_st.step_max, (long)g_st.jerk_max, (unsigned long)g_st.jerks_big);
    memset(&g_st, 0, sizeof g_st);
}

void smooth_init(void)
{
    char v[8];
    if (GetEnvironmentVariableA("GTA2_RB_SMOOTH", v, sizeof v) && v[0] == '0') g_apply = 0;
}
