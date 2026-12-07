/* Respawning pickups (gta2.exe 9.6f): a read-only monitor of the game's script generators, to find out why a
 * pickup may not come back.
 *
 * How the game does it (names from the gta2_re decompilation, 10.5 addresses in brackets): a respawning pickup
 * on the map is a script GENERATOR. GeneratorPool (global 0x5EBB30 [0x67E5D0]) holds 120 generators of 0x2C
 * bytes, the count at +0x14A0; GeneratorsService (0x45E2E0 [0x4C1D70]) calls Generator::Service (0x45E240) for a
 * third of them every tick. Generator: +0 object type, +4/+8/+C x, y, z (Fix16, 0x4000 = one block),
 * +10 rotation, +12/+14 min/max delay, +18 u32 cycle (compared with the rng tick counter, *(*0x5E8108)), +1C ammo,
 * +1E u16 spawns left (0xFFFF = forever, 0 = switched off), +21 spawn mode (1 every cycle, 2 one at a time),
 * +24 Object* last spawned, +28 its id. Generator::SpawnObject (0x45E110 [0x4C1B10]) creates the object through
 * ObjectPool::NewPhysicsObjUnlessBlocked (0x485480 -> CreateObject 0x484E00), which fails when the new object's
 * sprite touches any other sprite at the spot, or for definitions of limit kind 2 when ObjectPool +0x10 is at 360.
 * A collected pickup is deallocated (Object::Dealloc 0x483C40: Object +0x18 model 0).
 *
 * Monitor: the call of Generator::Service in GeneratorsService (0x45E321) goes through gen_service, which
 * calls the game's function unchanged and only looks at the generator before and after (lockstep-safe). Logged:
 * the generator list once the level runs, every failed spawn of a generator whose pickup is gone (first one of a
 * row, then every minute) with what stands on the spot, every respawn after a gap, a generator the script
 * switches off or on (or whose number of spawns runs out), and once a minute a summary
 * with ObjectPool +0x10.
 *
 * One-off pickups (OBJ_DATA in the level script, weapons dropped by killed peds) are listed too, and logged when
 * they disappear: the game never makes those again (only a level start or a loaded save places them anew).
 *
 * Test (GTA2_TEST=1, GTA2_TEST_PICKUP=<seconds>; _TYPE=<model>; _WALK=1 player 1 walks onto it and away;
 * _LOOSE=1 the nearest one-off pickup instead of a generator's): at that time the active generator whose pickup lies nearest to
 * player 1 has its pickup taken away the way collecting does (Object::Dealloc); the log shows whether and when
 * the generator spawns it again. */
#include "gta2online.h"
#include <string.h>
#include <stdlib.h>

#define G_GENPOOL       (*(BYTE *volatile *)0x5EBB30)
#define G_RNG           (*(BYTE *volatile *)0x5E8108)
#define G_OBJPOOL       (*(BYTE *volatile *)0x665788)
#define G_CARPOOL       (*(BYTE *volatile *)0x5E4CA0)
#define G_PEDPOOL       (*(BYTE *volatile *)0x5E5BBC)
#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define VA_SERVICE_CALL 0x45E321   /* call Generator::Service in GeneratorsService */
#define VA_SERVICE      0x45E240   /* void __thiscall Generator::Service() */
#define VA_OBJ_DEALLOC  0x483C40   /* void __thiscall Object::Dealloc() */
#define GEN_MAX         120
#define GEN_SIZE        0x2C
#define GEN_COUNT       0x14A0
#define GEN_TYPE        0x00
#define GEN_X           0x04
#define GEN_MINDELAY    0x12
#define GEN_MAXDELAY    0x14
#define GEN_CYCLE       0x18
#define GEN_LEFT        0x1E
#define GEN_MODE        0x21
#define GEN_OBJ         0x24
#define GEN_ID          0x28
#define OBJ_SPRITE      0x04
#define OBJ_ID          0x14
#define OBJ_MODEL       0x18
#define OBJPOOL_LIMITED 0x10
#define POOL_FIRST      0x04
#define CAR_NEXT        0x4C
#define CAR_SPRITE      0x50
#define CAR_KIND        0xA0
#define SPR_X           0x14
#define PED_NEXT        0x160
#define PED_OBJECT      0x168
#define PED_X           0x1AC
#define GAME_PLAYERS    0x04
#define PL_PED          0x2C4
#define BLOCK           0x4000
#define LIST_MAX        1000

typedef void (__fastcall *Service_t)(void *gen, void *edx);
typedef void (__fastcall *Dealloc_t)(void *obj, void *edx);
typedef void (__fastcall *Teleport_t)(void *ped, void *edx, LONG x, LONG y);
#define VA_PED_TELEPORT 0x435C80   /* void __thiscall Ped::TeleportToCoord(Fix16 x, Fix16 y) (test only) */

static struct {
    DWORD fails, spawns, gap_since, last_log;   /* gap_since: rng tick the pickup was first seen gone, 0 = there */
} g_gen[GEN_MAX];
static DWORD g_fails_min, g_spawns_min, g_cap_fails;
static int g_test_at, g_test_gen = -1, g_test_type, g_test_walk, g_test_again;
static BOOL g_tested[GEN_MAX];
static DWORD g_test_since;
static int g_test_loose;
static LONG g_loose_x, g_loose_y;

static DWORD rng_now(void) { BYTE *r = G_RNG; return r ? *(DWORD *)r : 0; }

static BOOL gen_live(BYTE *g)
{
    BYTE *o = *(BYTE **)(g + GEN_OBJ);
    return o && *(int *)(o + OBJ_ID) == *(int *)(g + GEN_ID) && *(int *)(o + OBJ_MODEL);
}

static LONG labs_(LONG v) { return v < 0 ? -v : v; }

/* what stands near a spot, for the log */
static void spot_info(LONG x, LONG y, LONG z, char *out, int size)
{
    BYTE *carpool = G_CARPOOL, *pedpool = G_PEDPOOL;
    int cars = 0, peds = 0, guard = 0, kind = -1;
    for (BYTE *c = carpool ? *(BYTE **)(carpool + POOL_FIRST) : NULL; c && guard < LIST_MAX; c = *(BYTE **)(c + CAR_NEXT), guard++) {
        BYTE *s = *(BYTE **)(c + CAR_SPRITE);
        if (s && labs_(*(LONG *)(s + SPR_X) - x) < 0x6000 && labs_(*(LONG *)(s + SPR_X + 4) - y) < 0x6000 &&
            labs_(*(LONG *)(s + SPR_X + 8) - z) < BLOCK) { cars++; kind = *(int *)(c + CAR_KIND); }
    }
    guard = 0;
    for (BYTE *p = pedpool ? *(BYTE **)(pedpool + POOL_FIRST) : NULL; p && guard < LIST_MAX; p = *(BYTE **)(p + PED_NEXT), guard++)
        if (*(void **)(p + PED_OBJECT) && labs_(*(LONG *)(p + PED_X) - x) < 0x3000 && labs_(*(LONG *)(p + PED_X + 4) - y) < 0x3000 &&
            labs_(*(LONG *)(p + PED_X + 8) - z) < BLOCK) peds++;
    BYTE *objpool = G_OBJPOOL;
    wsprintfA(out, "cars within 1.5 blocks %d (kind %d), peds within 0.75 %d, limited objects %d/360",
              cars, kind, peds, objpool ? *(int *)(objpool + OBJPOOL_LIMITED) : -1);
    (void)size;
}

static void log_gen(const char *what, int i, BYTE *g)
{
    LONG *xyz = (LONG *)(g + GEN_X);
    BYTE *o = *(BYTE **)(g + GEN_OBJ);
    gl_log("pickups: %s generator %d: type %d at %ld.%02ld,%ld.%02ld,%ld mode %d left %u delay %u-%u cycle %lu rng %lu obj %s id %d/%d model %d",
           what, i, *(int *)(g + GEN_TYPE), xyz[0] >> 14, (xyz[0] & 0x3FFF) * 100 >> 14, xyz[1] >> 14, (xyz[1] & 0x3FFF) * 100 >> 14,
           xyz[2] >> 14, g[GEN_MODE], *(WORD *)(g + GEN_LEFT), 4u * *(WORD *)(g + GEN_MINDELAY), 4u * *(WORD *)(g + GEN_MAXDELAY),
           *(DWORD *)(g + GEN_CYCLE), rng_now(), o ? "yes" : "no", o ? *(int *)(o + OBJ_ID) : 0, *(int *)(g + GEN_ID),
           o ? *(int *)(o + OBJ_MODEL) : 0);
}

/* replaces `call Generator::Service` at 0x45E321 (ecx = generator): the game's function, unchanged */
static void __fastcall gen_service(BYTE *g, void *edx)
{
    BYTE *pool = G_GENPOOL;
    int i = pool ? (int)(g - pool) / GEN_SIZE : -1;
    if (i < 0 || i >= GEN_MAX) { ((Service_t)VA_SERVICE)(g, NULL); return; }
    DWORD now = rng_now();
    BOOL due = now >= *(DWORD *)(g + GEN_CYCLE) && *(WORD *)(g + GEN_LEFT) > 0;
    BOOL tries = due && !(g[GEN_MODE] == 2 && *(void **)(g + GEN_OBJ));   /* mode 2 with an object only checks it */
    int id_before = *(int *)(g + GEN_ID);
    BYTE *objpool = G_OBJPOOL;
    int limited = objpool ? *(int *)(objpool + OBJPOOL_LIMITED) : -1;
    ((Service_t)VA_SERVICE)(g, NULL);
    if (!tries) return;
    BOOL made = *(int *)(g + GEN_ID) != id_before && gen_live(g);
    if (made) {
        g_gen[i].spawns++;
        g_spawns_min++;
        if (g_gen[i].gap_since || i == g_test_gen) {
            gl_log("pickups: generator %d spawned its pickup again, %lu ticks after it was gone (%lu failed tries)",
                   i, g_gen[i].gap_since ? now - g_gen[i].gap_since : 0, g_gen[i].fails);
            if (i == g_test_gen) { log_gen("test, now", i, g); g_test_gen = -1; g_test_again = 1; }
        }
        g_gen[i].gap_since = 0;
        g_gen[i].fails = 0;
        return;
    }
    g_fails_min++;
    if (limited == 360) g_cap_fails++;
    /* a failure while its own pickup still lies there is normal (mode 1 tries every cycle) */
    if (gen_live(g)) return;
    if (!g_gen[i].gap_since) g_gen[i].gap_since = now ? now : 1;
    g_gen[i].fails++;
    if (g_gen[i].fails == 1 || now - g_gen[i].last_log >= 1800 || i == g_test_gen) {
        g_gen[i].last_log = now;
        char info[160];
        LONG *xyz = (LONG *)(g + GEN_X);
        spot_info(xyz[0], xyz[1], xyz[2], info, sizeof info);
        gl_log("pickups: generator %d failed to spawn (try %lu, gone for %lu ticks): %s%s", i, g_gen[i].fails,
               now - g_gen[i].gap_since, info, limited == 360 ? " (object cap)" : "");
        if (g_gen[i].fails == 1 || i == g_test_gen) log_gen("failed", i, g);
    }
}

/* Pickups that no generator made (put down once by the level script or a mission, dropped by a killed ped):
   the object pool (global 0x665784: +0 free list, +4 active list, +8 3825 objects of 0x2C) is scanned once a
   second; one of these that disappears is logged, so a log tells a one-off pickup from a generator's. */
#define G_OBJECTS       (*(BYTE *volatile *)0x665784)
#define OBJECTS_MAX     3825
#define LOOSE_MAX       128
static struct { BYTE *obj; int id, model; LONG x, y, z; } g_loose[LOOSE_MAX];
static int g_nloose;

static BOOL is_pickup_model(int m) { return m >= 200 && m <= 266; }

static BOOL gen_owns(BYTE *pool, int count, BYTE *o)
{
    for (int i = 0; i < count; i++) {
        BYTE *g = pool + i * GEN_SIZE;
        if (*(BYTE **)(g + GEN_OBJ) == o && *(int *)(o + OBJ_ID) == *(int *)(g + GEN_ID)) return TRUE;
    }
    return FALSE;
}

static void loose_scan(BYTE *pool, int count, BOOL first)
{
    BYTE *objects = G_OBJECTS;
    if (!objects) return;
    /* the ones seen last time and gone now */
    for (int k = 0; k < g_nloose; k++) {
        BYTE *o = g_loose[k].obj;
        if (*(int *)(o + OBJ_ID) == g_loose[k].id && *(int *)(o + OBJ_MODEL) == g_loose[k].model) continue;
        gl_log("pickups: one-off pickup (no generator) type %d at %ld.%02ld,%ld.%02ld,%ld gone: it never comes back",
               g_loose[k].model, g_loose[k].x >> 14, (g_loose[k].x & 0x3FFF) * 100 >> 14, g_loose[k].y >> 14,
               (g_loose[k].y & 0x3FFF) * 100 >> 14, g_loose[k].z >> 14);
    }
    g_nloose = 0;
    int listed = 0;
    for (int i = 0; i < OBJECTS_MAX && g_nloose < LOOSE_MAX; i++) {
        BYTE *o = objects + 8 + i * 0x2C, *s = *(BYTE **)(o + OBJ_SPRITE);
        int m = *(int *)(o + OBJ_MODEL);
        if (!s || !is_pickup_model(m) || gen_owns(pool, count, o)) continue;
        g_loose[g_nloose].obj = o;
        g_loose[g_nloose].id = *(int *)(o + OBJ_ID);
        g_loose[g_nloose].model = m;
        g_loose[g_nloose].x = *(LONG *)(s + SPR_X);
        g_loose[g_nloose].y = *(LONG *)(s + SPR_X + 4);
        g_loose[g_nloose].z = *(LONG *)(s + SPR_X + 8);
        if (first && listed++ < 64)
            gl_log("pickups: one-off pickup (no generator) type %d at %ld.%02ld,%ld.%02ld,%ld", m,
                   g_loose[g_nloose].x >> 14, (g_loose[g_nloose].x & 0x3FFF) * 100 >> 14, g_loose[g_nloose].y >> 14,
                   (g_loose[g_nloose].y & 0x3FFF) * 100 >> 14, g_loose[g_nloose].z >> 14);
        g_nloose++;
    }
}

static void pickups_tick(void)
{
    if (g_rb_predicting) return;                 /* monitor of real ticks only */
    BYTE *pool = G_GENPOOL;
    static DWORD ticks;
    static BOOL listed;
    if (!pool) return;
    int count = *(int *)(pool + GEN_COUNT);
    if (count < 0 || count > GEN_MAX) return;
    ticks++;
    if (!listed && ticks >= 150 && count > 0) {
        listed = TRUE;
        gl_log("pickups: %d generators", count);
        for (int i = 0; i < count; i++) log_gen("", i, pool + i * GEN_SIZE);
        BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL, *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        if (ped) gl_log("pickups: player 1 at %ld.%02ld,%ld.%02ld", *(LONG *)(ped + PED_X) >> 14, (*(LONG *)(ped + PED_X) & 0x3FFF) * 100 >> 14,
                        *(LONG *)(ped + PED_X + 4) >> 14, (*(LONG *)(ped + PED_X + 4) & 0x3FFF) * 100 >> 14);
        loose_scan(pool, count, TRUE);
    } else if (listed && ticks % 30 == 0)
        loose_scan(pool, count, FALSE);
    /* a pickup taken away without a spawn try yet: remember when; a generator the script switches off or on */
    static WORD left_before[GEN_MAX];
    for (int i = 0; i < count; i++) {
        BYTE *g = pool + i * GEN_SIZE;
        WORD left = *(WORD *)(g + GEN_LEFT);
        if (listed && (left == 0) != (left_before[i] == 0)) log_gen(left ? "switched on" : "switched off", i, g);
        left_before[i] = left;
        if (*(WORD *)(g + GEN_LEFT) && !gen_live(g) && !g_gen[i].gap_since && g_gen[i].spawns) g_gen[i].gap_since = rng_now() ? rng_now() : 1;
    }
    if (g_test_again) {                  /* the next one of the type, 20 s later */
        g_test_again = 0;
        g_test_at = (int)ticks + 600;
        if (g_test_walk) g_test_walk = 1;
    }
    if (g_test_loose && g_test_at && (int)ticks >= g_test_at) {
        /* test: player 1 walks onto the nearest one-off pickup (of the type), takes it, goes 3 blocks away; a
           minute later the log says whether anything lies on the spot again */
        g_test_at = 0;
        BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL, *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        LONG px = ped ? *(LONG *)(ped + PED_X) : 0, py = ped ? *(LONG *)(ped + PED_X + 4) : 0, best_d = 0x7FFFFFFF;
        int best = -1;
        for (int k = 0; k < g_nloose; k++) {
            if (g_test_type && g_loose[k].model != g_test_type) continue;
            LONG d = labs_(g_loose[k].x - px) + labs_(g_loose[k].y - py);
            if (d < best_d) { best_d = d; best = k; }
        }
        if (best < 0 || !ped) gl_log("pickups test: no one-off pickup found");
        else {
            g_loose_x = g_loose[best].x; g_loose_y = g_loose[best].y;
            gl_log("pickups test: player 1 (at %ld,%ld) put on the one-off pickup type %d at %ld,%ld", px >> 14, py >> 14,
                   g_loose[best].model, g_loose_x >> 14, g_loose_y >> 14);
            ((Teleport_t)VA_PED_TELEPORT)(ped, NULL, g_loose_x, g_loose_y);
            g_test_loose = 2;
            g_test_since = ticks;
        }
    }
    if (g_test_loose >= 2) {
        BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL, *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        BYTE *objects = G_OBJECTS;
        int there = 0;
        for (int i = 0; objects && i < OBJECTS_MAX; i++) {
            BYTE *o = objects + 8 + i * 0x2C, *s = *(BYTE **)(o + OBJ_SPRITE);
            if (s && is_pickup_model(*(int *)(o + OBJ_MODEL)) && labs_(*(LONG *)(s + SPR_X) - g_loose_x) < 0x2000 &&
                labs_(*(LONG *)(s + SPR_X + 4) - g_loose_y) < 0x2000) there = *(int *)(o + OBJ_MODEL);
        }
        if (g_test_loose == 2 && !there) {
            gl_log("pickups test: player 1 took the one-off pickup, goes 3 blocks away");
            if (ped) ((Teleport_t)VA_PED_TELEPORT)(ped, NULL, g_loose_x + 3 * BLOCK, g_loose_y);
            g_test_loose = 3;
            g_test_since = ticks;
        } else if (g_test_loose == 2 && ticks - g_test_since > 300) {
            gl_log("pickups test: player 1 did not take the one-off pickup in 10 s");
            g_test_loose = 0;
        } else if (g_test_loose == 3 && (there || ticks - g_test_since >= 2700)) {
            gl_log("pickups test: %lu ticks after it was taken, on the spot of the one-off pickup: %s (type %d)",
                   ticks - g_test_since, there ? "a pickup again" : "nothing", there);
            g_test_loose = 0;
        }
    }
    if (g_test_at && (int)ticks >= g_test_at) {
        g_test_at = 0;
        BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL, *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        LONG px = ped ? *(LONG *)(ped + PED_X) : 0, py = ped ? *(LONG *)(ped + PED_X + 4) : 0, best_d = 0x7FFFFFFF;
        int best = -1;
        for (int i = 0; i < count; i++) {
            BYTE *g = pool + i * GEN_SIZE;
            LONG *xyz = (LONG *)(g + GEN_X);
            if (!*(WORD *)(g + GEN_LEFT) || !gen_live(g) || g_tested[i] || (g_test_type && *(int *)(g + GEN_TYPE) != g_test_type)) continue;
            LONG d = labs_(xyz[0] - px) + labs_(xyz[1] - py);
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best < 0) gl_log("pickups test: no active generator with a pickup lying there");
        else if (g_test_walk && ped) {   /* the real way: player 1 walks onto it, then goes 3 blocks away */
            BYTE *g = pool + best * GEN_SIZE;
            LONG *xyz = (LONG *)(g + GEN_X);
            log_gen("test, before", best, g);
            ((Teleport_t)VA_PED_TELEPORT)(ped, NULL, xyz[0], xyz[1]);
            g_test_gen = best;
            g_tested[best] = TRUE;
            g_test_walk = 2;
            g_test_since = ticks;
            gl_log("pickups test: player 1 put on the pickup of generator %d", best);
        } else {
            BYTE *g = pool + best * GEN_SIZE;
            log_gen("test, before", best, g);
            ((Dealloc_t)VA_OBJ_DEALLOC)(*(BYTE **)(g + GEN_OBJ), NULL);
            g_test_gen = best;
            g_tested[best] = TRUE;
            g_gen[best].gap_since = rng_now();
            gl_log("pickups test: pickup of generator %d taken away (player 1 at %ld,%ld)", best, px >> 14, py >> 14);
            log_gen("test, after", best, g);
        }
    }
    if (g_test_walk == 2 && g_test_gen >= 0 && gen_live(pool + g_test_gen * GEN_SIZE) && ticks - g_test_since > 300) {
        gl_log("pickups test: player 1 did not collect the pickup of generator %d in 10 s (weapon full?)", g_test_gen);
        g_test_gen = -1;
        g_test_again = 1;
    }
    if (g_test_walk == 2 && g_test_gen >= 0 && !gen_live(pool + g_test_gen * GEN_SIZE)) {
        BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL, *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        LONG *xyz = (LONG *)(pool + g_test_gen * GEN_SIZE + GEN_X);
        g_test_walk = 3;
        if (!g_gen[g_test_gen].gap_since) g_gen[g_test_gen].gap_since = rng_now();
        gl_log("pickups test: player 1 collected the pickup of generator %d, goes 3 blocks away", g_test_gen);
        if (ped) ((Teleport_t)VA_PED_TELEPORT)(ped, NULL, xyz[0] + 3 * BLOCK, xyz[1]);
    }
    if (ticks % 1800 == 0) {
        int active = 0, live = 0, gone = 0;
        for (int i = 0; i < count; i++) {
            BYTE *g = pool + i * GEN_SIZE;
            if (!*(WORD *)(g + GEN_LEFT)) continue;
            active++;
            if (gen_live(g)) live++; else if (g_gen[i].gap_since) gone++;
        }
        BYTE *objpool = G_OBJPOOL;
        gl_log("pickups: generators %d, active %d, pickup there %d, gone %d; last minute: spawns %lu, failed tries %lu; "
               "failed at the object cap %lu; limited objects %d/360, rng %lu",
               count, active, live, gone, g_spawns_min, g_fails_min, g_cap_fails,
               objpool ? *(int *)(objpool + OBJPOOL_LIMITED) : -1, rng_now());
        g_spawns_min = g_fails_min = 0;
    }
}

void pickups_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    static const BYTE kill_dec[] = { 0xA1, 0x30, 0xBB, 0x5E, 0x00 };                          /* mov eax,[5EBB30h] at 0x45E22C */
    static const BYTE service[] = { 0x56, 0x8B, 0xF1, 0x8B, 0x0D, 0x08, 0x81, 0x5E, 0x00 };   /* Generator::Service */
    static const BYTE dealloc[] = { 0x56, 0x8B, 0xF1, 0xE8 };
    BYTE *at = (BYTE *)VA_SERVICE_CALL;
    if (memcmp((void *)0x45E22C, kill_dec, sizeof kill_dec) || memcmp((void *)VA_SERVICE, service, sizeof service) ||
        memcmp((void *)VA_OBJ_DEALLOC, dealloc, sizeof dealloc) || at[0] != 0xE8 ||
        VA_SERVICE_CALL + 5 + *(LONG *)(at + 1) != VA_SERVICE) {
        gl_log("pickups: unknown gta2.exe, no generator monitor");
        return;
    }
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_PICKUP", v, sizeof v))
        g_test_at = atoi(v) * 30;
    if (g_test_at && GetEnvironmentVariableA("GTA2_TEST_PICKUP_TYPE", v, sizeof v)) g_test_type = atoi(v);
    if (g_test_at && GetEnvironmentVariableA("GTA2_TEST_PICKUP_LOOSE", v, sizeof v) && v[0] == '1') g_test_loose = 1;
    if (g_test_at && GetEnvironmentVariableA("GTA2_TEST_PICKUP_WALK", v, sizeof v) && v[0] == '1') g_test_walk = 1;
    if (!tick_add(pickups_tick, NULL)) { gl_log("pickups: no tick hook, no generator monitor"); return; }
    LONG rel = (LONG)((DWORD)(ULONG_PTR)gen_service - (VA_SERVICE_CALL + 5));
    DWORD old;
    VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    gl_log("pickups: generator monitor on");
}
