/* Bots: computer players that fill the empty places of a network game (gta2.exe 9.6f). A host option
 * ("Bots" in the host lobby, lobbyui.c; 0 = none).
 *
 * A bot is a player like any other: the host presses its buttons. Nothing of the simulation changes and no
 * machine but the host knows or cares who presses them: the bot's input travels in the place's own frame
 * messages (session.c "bots": 01 <frame> <buttons> / 09 <frame>, the same messages an open slot's place sends
 * with no buttons), is recorded for drop-in and predicted by rollback like a human's, so lockstep holds by
 * construction (and is proven with the desync detector, mod/test/bots.ps1 -Sync).
 *
 * What the host does here, once per real tick (tick.c, never in a predicted tick), for every place a bot plays:
 * read the game (read only: the bot's ped, the other players' peds, the pickups, the map) and decide the buttons
 * its place sends with the host's next frame. The decision uses no game function and no random number of the
 * game; its own little random generator is local to the host, which is fine: only the buttons matter.
 *
 * What a bot does (on foot; it does not drive yet and leaves a car it ends up in):
 *   - without a gun (or with only a pistol and a better one near): walks to the nearest weapon pickup that lies
 *     there (the script generators, see pickups.c);
 *   - otherwise hunts the nearest living player, human or bot: walks to it along its own route (botnav.c),
 *     and when it sees it (same level, within 7 blocks, nothing in between) turns to it, keeps its distance and
 *     fires in bursts, after a short reaction time; without a gun it runs up and punches;
 *   - with nobody to hunt it wanders;
 *   - stuck (a parked car, a lamp post, a ledge the map does not show): it backs off, turns, jumps, takes another
 *     way, and after a few times gives that goal up for a while.
 *   - a goal it gets no closer to in 12 s (a pickup on a roof, a player the map shows no way to) is left for a
 *     while; a pickup with no way to it at all at once.
 * Turning is done as a person does: hold the key for big corrections, tap it for small ones.
 *
 * Game data read (names from the gta2_re decompilation, offsets as in slots.c / syncprobe.c / pickups.c):
 *   Game [0x5EB4FC]: +4 Player*[6], +0x23 count. Player: +0x28 wasted, +0x8E in use, +0x2C4 ped, +0x718
 *   Weapon*[15]. Ped: +0x1AC x, y, z (Fix16, 0x4000 = one block), +0x168 Char, +0x16C car, +0x170 weapon in hand,
 *   +0x208 invulnerable ticks (u16), +0x216 health (s16), +0x278 state (9 dead, 10 in a car). Char: +0x80 Sprite;
 *   Sprite: +0 rotation (0..1439, quarter degrees). Weapon: +0 ammo (u16), +0x1C type (0 = pistol).
 *   Map [0x662C08] -> +0 compressed map: +0 base[256][256], +0x40000 column words, +0x40004 blocks, +0x40008
 *   columns, +0x4000C block data (Map::GetBlock 0x4653C0 reads exactly this). Water: the game's own test of a lid
 *   tile (Sprite::IsOnWater 0x4BAA90 -> style [0x670684] 0x49E540(tile)).
 *   Which way a rotation points and which key turns which way is measured from the bots' own movement (the first
 *   guess: a ped facing r moves along (sin r, cos r), and Left turns towards larger r), as is the turn per tick.
 *
 * GTA2_AIBOTS=<n> sets the number of bots without the lobby (tests); GTA2_TEST=1 logs every bot every 10 s. */
#include "gta2online.h"
#include "botnav.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define G_NETGAME   (*(volatile int *)0x673E2C)
#define G_GAME      (*(BYTE *volatile *)0x5EB4FC)
#define G_RNG       (*(BYTE *volatile *)0x5E8108)
#define G_MAP       (*(BYTE *volatile *)0x662C08)
#define G_STYLE     (*(void *volatile *)0x670684)
#define G_GENPOOL   (*(BYTE *volatile *)0x5EBB30)
#define A_WATER_TILE 0x49E540

#define GAME_PLAYERS  0x04
#define GAME_NPLAYERS 0x23
#define PL_WASTED     0x28
#define PL_IN_USE     0x8E
#define PL_PED        0x2C4
#define PL_WEAPONS    0x718
#define PED_CHAR      0x168
#define PED_CAR       0x16C
#define PED_WEAPON    0x170
#define PED_POS       0x1AC
#define PED_INVULN    0x208
#define PED_HEALTH    0x216
#define PED_STATE     0x278
#define CHAR_SPRITE   0x80
#define WPN_AMMO      0x00
#define WPN_TYPE      0x1C
#define GEN_SIZE      0x2C
#define GEN_COUNT     0x14A0
#define GEN_TYPE      0x00
#define GEN_X         0x04
#define GEN_OBJ       0x24
#define GEN_ID        0x28
#define OBJ_ID        0x14
#define OBJ_MODEL     0x18

enum { B_FWD = 1, B_BACK = 2, B_LEFT = 4, B_RIGHT = 8, B_ATTACK = 0x10, B_ENTER = 0x20, B_JUMP = 0x40, B_NEXT = 0x100 };
enum { TURN = 1440 };                 /* rotation units in a full turn */
#define ROUTE_MAX 700
#define TICKS(s) ((DWORD)((s) * 25))

typedef struct {
    BOOL live;                         /* state below belongs to this game's bot */
    DWORD rng;
    float x, y, z, rot;                /* this tick */
    float hx[8], hy[8], hrot[8];       /* the last ticks (ring by tick & 7) */
    DWORD same_btn, last_btn;          /* ticks the same buttons went out */
    int tap_wait;
    /* route */
    int path[ROUTE_MAX], npath, ipath, goal_cell;
    BOOL no_path;
    DWORD replan_at;
    NavAvoid avoid[6]; DWORD avoid_until[6];
    /* stuck */
    float sx, sy; DWORD stuck_check, moving, stuck_count, stuck_last;
    DWORD unstick_from, unstick_until; int unstick_side;
    /* goal */
    int target; DWORD target_keep;     /* player hunted */
    int ignore; DWORD ignore_until;    /* a goal given up for now: player 0..5, pickup 100 + generator */
    int wander_cell; DWORD wander_until;
    DWORD seen_ticks, burst_until, rest_until, next_weapon_at;
    char mode;                         /* for the log: h hunt, f fight, p pickup, w wander, u unstick, c car, d dead */
    BOOL dead; DWORD deaths; DWORD nolog_at;           /* for the log */
    float goal_dist, gx, gy;           /* the goal this tick (for the log) */
    int prog_goal; float prog_best; DWORD prog_at;   /* getting closer to the goal? */
} Bot;

static volatile LONG g_on[6];          /* session.c: a bot plays this place */
static volatile DWORD g_out[6];        /* the buttons its next frame carries */
static Bot g_bot[6];
static int g_ok = -1;
static BOOL g_nav_ok;
static const BYTE *g_nav_map;          /* the compressed map the bot map was built from */
static DWORD g_nav_blocks, g_last_tick;
static int g_test = -1;
/* measured: which way a rotation points, which key turns which way, how far per tick */
static int g_hyp_votes[8] = { 3 }, g_hyp;      /* hypothesis h: rot = (h & 4 ? -1 : 1) * atan2(dx, dy) + (h & 3) * 90 degrees */
static int g_left_votes[2] = { 2 }, g_left_inc = 1;
static float g_turn_step = 24;

static BOOL code_is(DWORD at, const char *bytes, int n)
{
    return !IsBadReadPtr((void *)at, n) && !memcmp((void *)at, bytes, n);
}

static BOOL bots_ok(void)
{
    if (g_ok < 0) {
        g_ok = slots_on()
            && code_is(0x4653D6, "\x8B\x86\x08\x00\x04\x00", 6) && code_is(0x4653FA, "\x8B\x8E\x0C\x00\x04\x00", 6)   /* Map::GetBlock */
            && code_is(0x4BAAD2, "\x8B\x0D\x08\x2C\x66\x00", 6);                                                     /* gMap */
        if (!g_ok) gl_log("bots: off (unknown gta2.exe or dynamic player slots off)");
    }
    return g_ok == 1;
}

static BOOL test_on(void)
{
    if (g_test < 0) { char v[4]; g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1'; }
    return g_test == 1;
}

#define blog(...) do { if (test_on() || gl_debug_on()) gl_log(__VA_ARGS__); } while (0)   /* test / debug log only */

/* the host's setting: how many bots fill the empty places (0..5) */
int bots_wanted(void)
{
    if (!bots_ok()) return 0;
    char v[8];
    int n = GetEnvironmentVariableA("GTA2_AIBOTS", v, sizeof v) ? atoi(v) : (int)portreg_get_own("Bots", 0);
    return n < 0 ? 0 : n > 5 ? 5 : n;
}

void bots_ai_set(int idx, BOOL on)
{
    if (idx < 0 || idx >= 6) return;
    InterlockedExchange(&g_on[idx], on != 0);
    if (!on) g_out[idx] = 0;
}

void bots_ai_reset(void)
{
    for (int i = 0; i < 6; i++) { InterlockedExchange(&g_on[i], 0); g_out[i] = 0; }
}

DWORD bots_ai_input(int idx)
{
    return idx >= 0 && idx < 6 && g_on[idx] ? g_out[idx] : 0;
}

/* ---------------------------------------------------------------- the map */

static int water_tile(unsigned tile)
{
    void *style = G_STYLE;
    return style ? ((BYTE (__thiscall *)(void *, DWORD))A_WATER_TILE)(style, tile) != 0 : 0;
}

static void map_check(DWORD tick)
{
    BYTE *map = G_MAP;
    const BYTE *cm = map && !IsBadReadPtr(map, 4) ? *(const BYTE **)map : NULL;
    if (!cm || IsBadReadPtr(cm, 0x40010)) { g_nav_ok = FALSE; return; }
    NavSrc s = { (const uint32_t *)cm, *(const DWORD *)(cm + 0x40000), *(const uint32_t *const *)(cm + 0x40008),
                 *(const DWORD *)(cm + 0x40004), *(const uint8_t *const *)(cm + 0x4000C) };
    if (g_nav_ok && cm == g_nav_map && s.nblocks == g_nav_blocks && tick >= g_last_tick) return;
    g_nav_ok = FALSE;
    if (!s.cols || !s.blocks || s.colwords > 0x400000 || s.nblocks > 0x100000 ||
        IsBadReadPtr(s.cols, s.colwords * 4) || IsBadReadPtr(s.blocks, s.nblocks * 12)) return;
    BOOL water = code_is(A_WATER_TILE, "\x8B\x44\x24\x04\x56\x8B\xD0\x81\xE2\xFF\xFF\x00\x00\x8B\x74\x91", 16)
              && code_is(0x4BAAEF, "\x8B\x0D\x84\x06\x67\x00", 6) && G_STYLE;
    nav_build(&s, water ? water_tile : NULL);
    int cells = 0, open = 0;
    for (int i = 0; i < 65536; i++) if (nav_h[i] != NAV_NONE) { cells++; if (nav_ways[i]) open++; }
    g_nav_map = cm; g_nav_blocks = s.nblocks; g_nav_ok = TRUE;
    gl_log("bots: map read: %d cells to walk on, %d with a way out%s", cells, open, water ? "" : " (water not recognised)");
}

/* ---------------------------------------------------------------- small helpers */

static DWORD rnd(Bot *b) { b->rng = b->rng * 1664525u + 1013904223u; return b->rng >> 8; }

static BYTE *player(BYTE *game, int idx)
{
    if (!game || idx < 0 || idx >= 6 || idx >= game[GAME_NPLAYERS]) return NULL;
    return *(BYTE **)(game + GAME_PLAYERS + 4 * idx);
}

static BYTE *live_ped(BYTE *game, int idx)       /* the ped of a player who is in the game and alive */
{
    BYTE *pl = player(game, idx);
    BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
    if (!ped || pl[PL_WASTED] || *(int *)(ped + PED_STATE) == 9 || *(short *)(ped + PED_HEALTH) <= 0) return NULL;
    return ped;
}

static float blocks(LONG fix) { return (float)fix / 16384.0f; }

static float wrap(float a)                       /* to -720..720 */
{
    while (a > TURN / 2) a -= TURN;
    while (a < -TURN / 2) a += TURN;
    return a;
}

/* the rotation that points along (dx, dy), by the measured convention */
static float rot_for(float dx, float dy)
{
    float a = atan2f(dx, dy) * (TURN / 6.2831853f);
    if (g_hyp & 4) a = -a;
    a += (float)((g_hyp & 3) * (TURN / 4));
    while (a < 0) a += TURN;
    while (a >= TURN) a -= TURN;
    return a;
}

/* learn from what the bot's own buttons did: straight walking shows where a rotation points, turning shows
 * which key turns which way and how fast */
static void calibrate(Bot *b, DWORD tick)
{
    if (b->same_btn < 8) return;
    int now = tick & 7, old = (tick - 4) & 7, prev = (tick - 1) & 7;
    DWORD btn = b->last_btn & (B_FWD | B_BACK | B_LEFT | B_RIGHT);
    if (btn == B_FWD) {
        float dx = b->hx[now] - b->hx[old], dy = b->hy[now] - b->hy[old];
        if (dx * dx + dy * dy < 0.15f * 0.15f || fabsf(wrap(b->hrot[now] - b->hrot[old])) > 2) return;
        int best = 0; float err = 1e9f;
        int keep = g_hyp;
        for (int h = 0; h < 8; h++) {
            g_hyp = h;
            float e = fabsf(wrap(rot_for(dx, dy) - b->rot));
            if (e < err) { err = e; best = h; }
        }
        g_hyp = keep;
        if (err > 60) return;                    /* sliding along something */
        if (g_hyp_votes[best] < 1000) g_hyp_votes[best]++;
        if (best != g_hyp && g_hyp_votes[best] > g_hyp_votes[g_hyp] + 4) {
            g_hyp = best;
            gl_log("bots: measured: rotation = %satan2(dx, dy) + %d degrees for a ped walking along (dx, dy)", best & 4 ? "-" : "", (best & 3) * 90);
        }
    } else if ((btn & (B_LEFT | B_RIGHT)) == B_LEFT || (btn & (B_LEFT | B_RIGHT)) == B_RIGHT) {
        float d = wrap(b->hrot[now] - b->hrot[prev]);
        if (fabsf(d) < 1 || fabsf(d) > 200) return;
        int inc = (d > 0) == ((btn & B_LEFT) != 0);
        if (g_left_votes[!inc] < 1000) g_left_votes[!inc]++;
        int want = g_left_votes[0] >= g_left_votes[1];
        if (want != g_left_inc) { g_left_inc = want; gl_log("bots: measured: Left turns towards %s rotations", want ? "larger" : "smaller"); }
        g_turn_step += (fabsf(d) - g_turn_step) * 0.1f;
        static float logged;
        if (fabsf(g_turn_step - logged) > 6) { logged = g_turn_step; blog("bots: measured: %.1f rotation units per tick of turning", g_turn_step); }
    }
}

/* the turn keys that bring the bot to rotation `want` (within tol): held for a big correction, tapped for a
 * small one (a tap turns one step, then the bot looks again) */
static DWORD steer(Bot *b, float want, float tol, float *err)
{
    float diff = wrap(want - b->rot), a = fabsf(diff), s = g_turn_step;
    *err = a;
    if (tol < 0.55f * s) tol = 0.55f * s;
    if (a <= tol) return 0;
    DWORD key = (diff > 0) == (g_left_inc != 0) ? B_LEFT : B_RIGHT;
    if (a > 3 * s) { b->tap_wait = 2; return key; }
    if (b->tap_wait > 0) { b->tap_wait--; return 0; }
    b->tap_wait = 3;
    return key;
}

static int cell_of(float x, float y)
{
    int cx = (int)x, cy = (int)y;
    return cx < 0 || cy < 0 || cx > 255 || cy > 255 ? -1 : cy * 256 + cx;
}

static BOOL on_map(const Bot *b, int cell)       /* standing on the surface the bot map knows */
{
    return g_nav_ok && cell >= 0 && nav_h[cell] != NAV_NONE && fabsf(b->z - (float)(nav_h[cell] + 1)) < 1.3f;
}

/* ---------------------------------------------------------------- walking */

static void route_clear(Bot *b) { b->npath = b->ipath = 0; b->goal_cell = -1; b->no_path = FALSE; b->replan_at = 0; }

/* buttons to walk to (gx, gy): along the route when the map knows one, else straight at it */
static DWORD walk(Bot *b, int idx, float gx, float gy, DWORD tick)
{
    float tx = gx, ty = gy;
    int mc = cell_of(b->x, b->y), gc = cell_of(gx, gy);
    if (on_map(b, mc) && gc >= 0) {
        if (!nav_ways[mc]) mc = nav_nearest((int)b->x, (int)b->y, 1);
        if (nav_h[gc] == NAV_NONE || !nav_ways[gc]) gc = nav_nearest((int)gx, (int)gy, 3);
        if (mc >= 0 && gc >= 0) {
            BOOL off = b->npath > 0 && b->ipath < b->npath &&
                       abs(b->path[b->ipath] % 256 - mc % 256) + abs(b->path[b->ipath] / 256 - mc / 256) > 2;
            if (tick >= b->replan_at || off || (gc != b->goal_cell && tick + TICKS(1.4) >= b->replan_at)) {
                NavAvoid av[6]; int nav = 0;
                for (int i = 0; i < 6; i++) if (b->avoid_until[i] > tick) av[nav++] = b->avoid[i];
                int n = nav_path(mc, gc, b->path, ROUTE_MAX, av, nav, 40000);
                if (n < 0 && (!b->no_path || gc != b->goal_cell) && tick - b->nolog_at > TICKS(10)) {
                    b->nolog_at = tick;
                    blog("bots: place %d finds no way from %d,%d (level %d) to %d,%d (level %d)", idx, mc % 256, mc / 256, nav_h[mc], gc % 256, gc / 256, nav_h[gc]); }
                b->no_path = n < 0; b->npath = n < 0 ? 0 : n; b->ipath = 0; b->goal_cell = gc;
                b->replan_at = tick + TICKS(2) + (DWORD)idx * 3;
            }
            if (!b->no_path) {
                for (int k = b->ipath; k < b->npath && k < b->ipath + 6; k++)    /* cells already reached */
                    if (b->path[k] == mc) b->ipath = k + 1;
                while (b->ipath < b->npath) {
                    float cx = (float)(b->path[b->ipath] % 256) + 0.5f, cy = (float)(b->path[b->ipath] / 256) + 0.5f;
                    if ((cx - b->x) * (cx - b->x) + (cy - b->y) * (cy - b->y) > 0.35f * 0.35f) break;
                    b->ipath++;
                }
                if (b->ipath < b->npath) {
                    int k = b->ipath + 4 < b->npath ? b->ipath + 4 : b->npath - 1;   /* cut corners where the way is clear */
                    for (; k > b->ipath; k--)
                        if (nav_line_clear(b->x, b->y, (float)(b->path[k] % 256) + 0.5f, (float)(b->path[k] / 256) + 0.5f)) break;
                    tx = (float)(b->path[k] % 256) + 0.5f; ty = (float)(b->path[k] / 256) + 0.5f;
                }
            }
        }
    }
    float err;
    DWORD btn = steer(b, rot_for(tx - b->x, ty - b->y), 40, &err);
    if (err < 200) btn |= B_FWD;
    return btn;
}

/* the step the bot was trying when it got stuck: left out of its routes for a while */
static void avoid_step(Bot *b, DWORD tick)
{
    int mc = cell_of(b->x, b->y);
    if (mc < 0 || b->ipath >= b->npath) return;
    int n = b->path[b->ipath], d = n - mc;
    int way = d == -256 ? 0 : d == 256 ? 1 : d == -1 ? 2 : d == 1 ? 3 : -1;
    if (way < 0) return;
    int slot = 0;
    for (int i = 1; i < 6; i++) if (b->avoid_until[i] < b->avoid_until[slot]) slot = i;
    b->avoid[slot].cell = mc; b->avoid[slot].way = (uint8_t)way; b->avoid_until[slot] = tick + TICKS(20);
}

/* ---------------------------------------------------------------- one bot, one tick */

static BOOL armed(BYTE *ped, int *type)
{
    BYTE *w = *(BYTE **)(ped + PED_WEAPON);
    if (type) *type = w ? *(int *)(w + WPN_TYPE) : -1;
    return w && *(WORD *)(w + WPN_AMMO) > 0;
}

/* the nearest weapon pickup that lies on its spot (script generators), -1 when none within `within` blocks */
static int nearest_pickup(const Bot *b, float within, float *px, float *py, float *pz, DWORD tick)
{
    BYTE *pool = G_GENPOOL;
    if (!pool || IsBadReadPtr(pool, GEN_COUNT + 4)) return -1;
    int count = *(int *)(pool + GEN_COUNT), best = -1;
    float bd = within * within;
    for (int i = 0; i < count && i < 120; i++) {
        BYTE *g = pool + i * GEN_SIZE, *o = *(BYTE **)(g + GEN_OBJ);
        int type = *(int *)(g + GEN_TYPE);
        if (type < 200 || type > 214 || !o || *(int *)(o + OBJ_ID) != *(int *)(g + GEN_ID) || !*(int *)(o + OBJ_MODEL)) continue;
        if (b->ignore == 100 + i && b->ignore_until > tick) continue;
        float x = blocks(*(LONG *)(g + GEN_X)), y = blocks(*(LONG *)(g + GEN_X + 4)), z = blocks(*(LONG *)(g + GEN_X + 8));
        float d = (x - b->x) * (x - b->x) + (y - b->y) * (y - b->y);
        if (fabsf(z - b->z) > 1.5f) d *= 4;                        /* another level: probably a long way round */
        if (d < bd) { bd = d; best = i; *px = x; *py = y; *pz = z; }
    }
    return best;
}

static DWORD think(Bot *b, int idx, BYTE *game, DWORD tick)
{
    BYTE *pl = player(game, idx);
    BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
    if (!ped) { b->mode = '-'; return 0; }
    b->x = blocks(*(LONG *)(ped + PED_POS)); b->y = blocks(*(LONG *)(ped + PED_POS + 4)); b->z = blocks(*(LONG *)(ped + PED_POS + 8));
    BYTE *ch = *(BYTE **)(ped + PED_CHAR), *spr = ch ? *(BYTE **)(ch + CHAR_SPRITE) : NULL;
    if (spr) b->rot = (float)*(short *)spr;
    b->hx[tick & 7] = b->x; b->hy[tick & 7] = b->y; b->hrot[tick & 7] = b->rot;
    if (pl[PL_WASTED] || *(int *)(ped + PED_STATE) == 9 || *(short *)(ped + PED_HEALTH) <= 0) {
        route_clear(b); b->seen_ticks = 0; b->unstick_until = 0; b->stuck_check = 0; b->mode = 'd';
        if (!b->dead) { b->dead = TRUE; b->deaths++; blog("bots: place %d is dead (%lu) at %.1f,%.1f, tick %lu", idx, b->deaths, b->x, b->y, tick); }
        return 0;
    }
    if (b->dead) { b->dead = FALSE; blog("bots: place %d plays again at %.1f,%.1f,%.1f, tick %lu", idx, b->x, b->y, b->z, tick); }
    if (*(BYTE **)(ped + PED_CAR) || !spr) {                        /* in a car: out again (a tap now and then) */
        route_clear(b); b->stuck_check = 0; b->mode = 'c';
        return tick % 20 == 0 ? B_ENTER : 0;
    }
    calibrate(b, tick);

    if (tick < b->unstick_until) {                                 /* back off and turn, then forward with a jump */
        b->mode = 'u';
        DWORD t = tick - b->unstick_from;
        if (t < 10) return B_BACK | (b->unstick_side ? B_LEFT : B_RIGHT);
        return B_FWD | (t >= 10 && (t < 16 || b->stuck_count >= 2) ? B_JUMP : 0);   /* stuck again: jump all the way */
    }

    /* whom to hunt: the nearest living player, with some loyalty to the one it is after */
    int target = -1; float td = 1e9f;
    for (int i = 0; i < 6; i++) {
        BYTE *p = i == idx ? NULL : live_ped(game, i);
        if (!p || (b->ignore == i && b->ignore_until > tick)) continue;
        float dx = blocks(*(LONG *)(p + PED_POS)) - b->x, dy = blocks(*(LONG *)(p + PED_POS + 4)) - b->y;
        float d = sqrtf(dx * dx + dy * dy);
        if (*(WORD *)(p + PED_INVULN)) d += 6;                      /* just respawned: cannot be hurt yet */
        if (i == b->target && b->target_keep > tick) d *= 0.7f;
        if (d < td) { td = d; target = i; }
    }
    if (target != b->target) { b->target = target; b->target_keep = tick + TICKS(6); b->seen_ticks = 0; }

    int wtype;
    BOOL gun = armed(ped, &wtype);
    if (!gun && tick >= b->next_weapon_at) {                        /* another weapon with ammo: switch to it */
        BYTE **w = (BYTE **)(pl + PL_WEAPONS);
        for (int i = 0; i < 15; i++)
            if (w[i] && w[i] != *(BYTE **)(ped + PED_WEAPON) && *(WORD *)(w[i] + WPN_AMMO) > 0) { b->next_weapon_at = tick + 6; return B_NEXT; }
    }

    BYTE *tp = target >= 0 ? live_ped(game, target) : NULL;
    float tx = 0, ty = 0, tz = 0, dist = 1e9f;
    BOOL sees = FALSE;
    if (tp) {
        tx = blocks(*(LONG *)(tp + PED_POS)); ty = blocks(*(LONG *)(tp + PED_POS + 4)); tz = blocks(*(LONG *)(tp + PED_POS + 8));
        dist = sqrtf((tx - b->x) * (tx - b->x) + (ty - b->y) * (ty - b->y));
        int mc = cell_of(b->x, b->y);
        sees = dist < 7 && fabsf(tz - b->z) < 0.7f && (!on_map(b, mc) ? dist < 3 : nav_line_clear(b->x, b->y, tx, ty));
    }
    b->seen_ticks = sees ? b->seen_ticks + 1 : 0;
    b->goal_dist = dist;

    DWORD btn = 0;
    float px, py, pz;
    int pick = !gun || wtype == 0 ? nearest_pickup(b, !gun ? 40 : 8, &px, &py, &pz, tick) : -1;
    int goal_id = -1;
    if (sees && (gun || dist < 2.5f || pick < 0)) {                /* fight */
        b->mode = 'f';
        goal_id = target;
        float aim_tol = atan2f(0.3f, dist) * (TURN / 6.2831853f), err;
        btn = steer(b, rot_for(tx - b->x, ty - b->y), aim_tol, &err);
        if (aim_tol < 0.55f * g_turn_step) aim_tol = 0.55f * g_turn_step;
        if (gun) {
            if (dist > 3.2f && err < 200) btn |= B_FWD;
            else if (dist < 1.3f) btn |= B_BACK;
            if (err <= aim_tol && b->seen_ticks > 8) {
                if (tick >= b->rest_until && tick >= b->burst_until) b->burst_until = tick + 10 + rnd(b) % 16;
                if (tick < b->burst_until) { btn |= B_ATTACK; b->rest_until = b->burst_until + 5 + rnd(b) % 10; }
            }
        } else {
            if (dist > 0.55f && err < 200) btn |= B_FWD;
            if (dist < 0.8f && err < 120 && tick % 8 < 4) btn |= B_ATTACK;   /* punch */
        }
    } else if (pick >= 0) {                                        /* a gun first */
        b->mode = 'p';
        goal_id = 100 + pick;
        btn = walk(b, idx, px, py, tick);
        b->gx = px; b->gy = py;
        if (b->no_path) {                                          /* lies where the map shows no way to */
            b->ignore = goal_id; b->ignore_until = tick + TICKS(20); route_clear(b);
        }
    } else if (tp) {                                               /* go and find it */
        b->mode = 'h';
        goal_id = target;
        btn = walk(b, idx, tx, ty, tick);
        b->gx = tx; b->gy = ty;
    } else {                                                       /* nobody about: wander */
        b->mode = 'w';
        int mc = cell_of(b->x, b->y);
        if (g_nav_ok && (b->wander_cell < 0 || tick >= b->wander_until || b->wander_cell == mc)) {
            b->wander_cell = nav_nearest((int)b->x + (int)(rnd(b) % 41) - 20, (int)b->y + (int)(rnd(b) % 41) - 20, 4);
            b->wander_until = tick + TICKS(15);
        }
        if (b->wander_cell >= 0) btn = walk(b, idx, (float)(b->wander_cell % 256) + 0.5f, (float)(b->wander_cell / 256) + 0.5f, tick);
    }

    /* no closer to a pickup or a player for a long time (it lies on a roof, behind a fence the map does not show,
     * the route goes round in circles): another goal for a while */
    if ((b->mode == 'p' || b->mode == 'h') && goal_id >= 0) {
        float gd = sqrtf((b->gx - b->x) * (b->gx - b->x) + (b->gy - b->y) * (b->gy - b->y));
        if (goal_id != b->prog_goal) { b->prog_goal = goal_id; b->prog_best = gd; b->prog_at = tick; }
        else if (gd < b->prog_best - 1.5f) { b->prog_best = gd; b->prog_at = tick; }
        else if (tick - b->prog_at > TICKS(12)) {
            b->ignore = goal_id; b->ignore_until = tick + TICKS(25); b->prog_goal = -1;
            b->wander_cell = -1; route_clear(b);
            blog("bots: place %d gets no closer to goal %d at %.1f,%.1f (%.1f away), tries another", idx, goal_id, b->gx, b->gy, gd);
        }
    } else b->prog_goal = -1;

    /* stuck: wanted to walk for a second and a half and got nowhere */
    if (btn & B_FWD) b->moving++;
    if (!b->stuck_check) { b->stuck_check = tick + TICKS(1.5); b->sx = b->x; b->sy = b->y; b->moving = 0; }
    else if (tick >= b->stuck_check) {
        float d2 = (b->x - b->sx) * (b->x - b->sx) + (b->y - b->sy) * (b->y - b->sy);
        if (b->moving >= 28 && d2 < 0.6f * 0.6f) {
            if (tick - b->stuck_last > TICKS(12)) b->stuck_count = 0;
            b->stuck_count++; b->stuck_last = tick;
            avoid_step(b, tick);
            b->unstick_from = tick; b->unstick_until = tick + 22; b->unstick_side = rnd(b) & 1;
            b->replan_at = 0;
            if (b->stuck_count >= 4 && goal_id >= 0) {             /* this goal is not to be had from here */
                b->ignore = goal_id; b->ignore_until = tick + TICKS(12); b->stuck_count = 0;
                b->wander_cell = -1; route_clear(b);
                blog("bots: place %d gives up on goal %d for a while (stuck at %.1f,%.1f)", idx, goal_id, b->x, b->y);
            }
        }
        b->stuck_check = 0;
    }
    return btn;
}

/* tick.c, right before every tick: the host decides the buttons of every bot */
static void before_tick(void)
{
    if (g_rb_predicting || !G_NETGAME) return;
    BOOL any = FALSE;
    for (int i = 1; i < 6; i++) if (g_on[i]) any = TRUE; else g_bot[i].live = FALSE;
    if (!any || !ses_is_host()) return;
    BYTE *game = G_GAME, *rng = G_RNG;
    if (!game || IsBadReadPtr(game, 0x40) || !rng || IsBadReadPtr(rng, 4)) return;
    DWORD tick = *(DWORD *)rng;
    map_check(tick);
    if (tick < g_last_tick) for (int i = 0; i < 6; i++) g_bot[i].live = FALSE;   /* a new game */
    g_last_tick = tick;
    for (int i = 1; i < 6; i++) {
        if (!g_on[i]) continue;
        Bot *b = &g_bot[i];
        if (!b->live) {
            memset(b, 0, sizeof *b);
            b->live = TRUE; b->rng = GetTickCount() * 2654435761u + (DWORD)i * 40503u;
            b->target = b->ignore = b->wander_cell = b->goal_cell = b->prog_goal = -1;
            gl_log("bots: a bot plays place %d from tick %lu", i, tick);
        }
        DWORD btn = think(b, i, game, tick) & 0xFFF;
        b->same_btn = btn == b->last_btn ? b->same_btn + 1 : 0;
        b->last_btn = btn;
        g_out[i] = btn;
        if (tick % 250 == (DWORD)i * 7 && (test_on() || gl_debug_on())) {
            BYTE *pl = player(game, i), *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL, *tp = live_ped(game, b->target);
            int wt = -1, ammo = 0;
            if (ped && *(BYTE **)(ped + PED_WEAPON)) { BYTE *w = *(BYTE **)(ped + PED_WEAPON); wt = *(int *)(w + WPN_TYPE); ammo = *(WORD *)(w + WPN_AMMO); }
            gl_log("bots: place %d %c at %.2f,%.2f,%.2f rot %.0f health %d weapon %d ammo %d deaths %lu buttons %03lX target %d (health %d) dist %.1f goal %.1f,%.1f route %d/%d%s stuck %lu turn %.1f",
                   i, b->mode, b->x, b->y, b->z, b->rot, ped ? *(short *)(ped + PED_HEALTH) : -1, wt, ammo, b->deaths, btn, b->target, tp ? *(short *)(tp + PED_HEALTH) : -1, b->goal_dist < 1e8f ? b->goal_dist : -1.0f, b->gx, b->gy, b->ipath, b->npath,
                   b->no_path ? " (none)" : "", b->stuck_count, g_turn_step);
        }
    }
}

void bots_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) { g_ok = 0; return; }
    if (!bots_ok()) return;
    if (!tick_add(before_tick, NULL)) g_ok = 0;
}
