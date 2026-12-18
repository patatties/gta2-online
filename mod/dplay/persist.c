/* The city stays (gta2.exe 9.6f): cars, wrecks, pedestrians and bodies outside every player's view are kept
 * instead of removed, until the game needs the room.
 *
 * How the game removes things (names from the gta2_re decompilation, addresses 9.6f):
 * - Cars: Car::ManageDespawning (0x424090) counts the ticks a car spends outside every player's camera
 *   rectangle plus 5 blocks (Car +0x76, s16). From 130 ticks on a car for which Car::CanDespawn (0x424030)
 *   says yes (traffic, empty cars, wrecks of parked cars; not trains, mission cars, cars a player used) is
 *   marked and disappears once nobody sees it. Traffic is limited to 16 cars of kind "recycled" (Car +0xA0
 *   kind 1/2, counted in CarManager +0x28/+0x40); kinds are counted by CarManager::DecrementAllocatedCarType
 *   (0x420B90) and Car::IncrementCarStats (0x424630).
 * - Pedestrians: Ped::StateMachineTick (0x43ECC0) counts the ticks a ped is off screen (Ped +0x20E, u16).
 *   A dummy ped on foot (Ped +0x238 type 3, Ped +0x168 game object) goes at 40 ticks (s16 at 0x5E5D80;
 *   200 when fleeing), a ped with an occupation on foot (types 4 and 6) at 100, bodies included.
 *   PedManager::Dummies (0x4415E0) only spawns new pedestrians while the dummy count is below its limit
 *   (PedManager +0, made larger by zoom.c's patch at 0x4415F4).
 *
 * What changes, right before every game tick (tick.c), from game state only:
 * - Cars: a car the game would give up (CanDespawn, unseen for KEEP_CAR_TICKS) becomes kind KIND_KEPT, which
 *   nothing counts, so traffic around the players goes on as before; its unseen counter is held below 130.
 *   At most KEEP_CARS_MAX kept cars: above that the one farthest from every player gets kind KIND_EVICT and
 *   the game removes it its own way (it never despawns while someone sees it).
 * - Traffic, empty cars and wrecks are not kept for long: once they are GONE_MARGIN blocks outside every player's largest picture
 *   (police.c: the widest screen at the furthest zoom in a network game) they get KIND_EVICT and the game removes
 *   them, as the original did at 5 blocks past its smaller camera bounds; nothing disappears in anyone's picture.
 * - Pedestrians and bodies on foot that would be removed have their off-screen counter held at KEEP_PED_TICKS.
 *   They no longer count against the pedestrian limit (g_persist_kept_walking, added by zoom.c), so the
 *   streets around the players fill as before. When the ped pool (200) has fewer than POOL_SPARE free
 *   places, the farthest kept ped goes (its counter is set just below the game's limit), or, with none left,
 *   the farthest kept car with people in it.
 * Lockstep: the same on every machine (game state and the constants here; the pools are walked in their own
 * order and ties go to the first). GTA2_PERSIST=0 turns it off (tests; every machine of a network test must use
 * the same value). */
#include "gta2online.h"
#include <string.h>

#define KEEP_CAR_TICKS  100     /* unseen ticks after which a car the game would remove is kept (game: 130) */
#define KEEP_CARS_MAX   80      /* kept cars (car pool: 306) */
#define GONE_MARGIN     5       /* blocks: traffic, empty cars and wrecks go once this far outside every largest picture (game: 5 past the bounds) */
#define KEEP_PED_TICKS  35      /* off-screen counter of a kept ped (game: 40, 100, 200) */
#define PED_POOL        200
#define POOL_SPARE      40      /* free ped places kept for spawns, police, drivers */
#define KIND_KEPT       3       /* car kinds nothing in the game uses or counts */
#define KIND_EVICT      11

/* gta2.exe 9.6f */
#define G_CARMGR        (*(BYTE *volatile *)0x5E4CA4)
#define G_CARPOOL       (*(BYTE *volatile *)0x5E4CA0)
#define G_PEDPOOL       (*(BYTE *volatile *)0x5E5BBC)
#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define G_PED_DESPAWN   (*(volatile short *)0x5E5D80)
#define VA_CAN_DESPAWN  0x424030   /* bool __thiscall Car::CanDespawn() */
#define VA_DEC_KIND     0x420B90   /* void __thiscall CarManager::DecrementAllocatedCarType(int kind) */
#define VA_INC_KIND     0x424630   /* void __thiscall Car::IncrementCarStats(int kind) (cab and trailer) */
#define POOL_FIRST      0x04
#define CAR_NEXT        0x4C
#define CAR_SPRITE      0x50
#define CAR_DRIVER      0x54
#define CAR_TRAILER     0x64
#define CAR_UNSEEN      0x76
#define CAR_DESPAWN     0x88       /* 1 = active */
#define CAR_KIND        0xA0
#define SPR_X           0x14
#define PED_NEXT        0x160
#define PED_OBJECT      0x168
#define PED_CAR         0x16C
#define PED_X           0x1AC
#define PED_OFFSCREEN   0x20E
#define PED_TYPE        0x238
#define PED_OCCUPATION  0x240
#define PED_STATE       0x278
#define GAME_PLAYERS    0x04
#define GAME_NPLAYERS   0x23
#define PL_IN_USE       0x8E
#define PL_CAM_BOUNDS   0x108      /* game camera (+0x90) view bounds (+0x78): left, right, top, bottom */
#define LIST_MAX        1000

typedef BYTE (__fastcall *CanDespawn_t)(void *car, void *edx);
typedef void (__fastcall *KindFn_t)(void *self, void *edx, int kind);

LONG g_persist_kept_walking;       /* kept peds on foot (type 3): read by zoom.c's dummy limit patch. Type 4 and 6
                                      peds (taxi customers, gang members, cops, passengers) are counted by the game
                                      in its dummy count too, but zoom.c gives each of them a place of its own. */
static short g_ped_limit = 40;     /* the game's own dummy off-screen time (read at the first tick) */
static DWORD g_evicted_cars, g_evicted_peds, g_gone_cars, g_gone_seen;

/* distance in whole blocks (Chebyshev) from (x, y) to the nearest player's camera rectangle; 0 inside */
static LONG far_from_players(LONG x, LONG y)
{
    BYTE *game = G_GAME;
    LONG best = 0x7FFFFFFF;
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    for (int i = 0; i < n; i++) {
        BYTE *p = pl[i];
        if (!p || !p[PL_IN_USE]) continue;
        LONG *b = (LONG *)(p + PL_CAM_BOUNDS);
        LONG dx = x < b[0] ? b[0] - x : x > b[1] ? x - b[1] : 0;
        LONG dy = y < b[2] ? b[2] - y : y > b[3] ? y - b[3] : 0;
        LONG d = (dx > dy ? dx : dy) >> 14;
        if (d < best) best = d;
    }
    return best;
}

/* a ped on foot the game would remove when off screen long enough (bodies too) */
static BOOL ped_keepable(BYTE *ped)
{
    if (!*(void **)(ped + PED_OBJECT)) return FALSE;
    int type = *(int *)(ped + PED_TYPE), occ = *(int *)(ped + PED_OCCUPATION);
    if (type == 3) return TRUE;
    if (type != 4 && type != 6) return FALSE;
    if (occ == 35 || occ == 44) return FALSE;                    /* special group member, Elvis leader: own rules */
    if (occ >= 23 && (occ <= 27 || occ == 37)) return FALSE;     /* emergency services */
    return TRUE;
}

static BOOL car_has_people(BYTE *car)
{
    return *(void **)(car + CAR_DRIVER) != NULL;
}

static void persist_tick(void)
{
    BYTE *game = G_GAME, *carmgr = G_CARMGR, *carpool = G_CARPOOL, *pedpool = G_PEDPOOL;
    if (!game || !carmgr || !carpool || !pedpool) { g_persist_kept_walking = 0; return; }
    static BOOL first = TRUE;
    if (first) {
        first = FALSE;
        if (G_PED_DESPAWN > 0 && G_PED_DESPAWN < 1000) g_ped_limit = G_PED_DESPAWN;
        gl_log("persist: game ped off-screen limit %d ticks", g_ped_limit);
    }

    /* cars */
    int kept_cars = 0;
    BYTE *far_car = NULL, *far_car_people = NULL;
    LONG far_d = -1, far_d_people = -1;
    int guard = 0;
    for (BYTE *c = *(BYTE **)(carpool + POOL_FIRST); c && guard < LIST_MAX; c = *(BYTE **)(c + CAR_NEXT), guard++) {
        if (*(int *)(c + CAR_DESPAWN) == 5 && *(int *)(c + CAR_KIND) == KIND_EVICT && *(BYTE **)(c + CAR_SPRITE)) {
            BYTE *s = *(BYTE **)(c + CAR_SPRITE);   /* test check: removed this tick, must be out of every picture */
            if (police_seen_by_any(*(LONG *)(s + SPR_X), *(LONG *)(s + SPR_X + 4), 0)) g_gone_seen++;
        }
        if (*(int *)(c + CAR_DESPAWN) != 1) continue;
        int kind = *(int *)(c + CAR_KIND);
        if (kind == KIND_EVICT) continue;
        short *unseen = (short *)(c + CAR_UNSEEN);
        if (kind != KIND_KEPT) {
            if (*unseen < KEEP_CAR_TICKS || *(void **)(c + CAR_TRAILER)) continue;   /* trailers keep the game's rules */
            if (!((CanDespawn_t)VA_CAN_DESPAWN)(c, NULL)) continue;
            ((KindFn_t)VA_DEC_KIND)(carmgr, NULL, kind);
            ((KindFn_t)VA_INC_KIND)(c, NULL, KIND_KEPT);
        }
        BYTE *spr = *(BYTE **)(c + CAR_SPRITE);
        /* traffic, empty cars and wrecks go as in the original game, but only out of everyone's render range
           (kept they piled up into traffic jams around a waiting player, as nothing counts them) */
        if (spr && !police_seen_by_any(*(LONG *)(spr + SPR_X), *(LONG *)(spr + SPR_X + 4), GONE_MARGIN << 14)) {
            *(int *)(c + CAR_KIND) = KIND_EVICT;
            *unseen = 129;                  /* the game marks it next tick and removes it unseen */
            g_gone_cars++;
            continue;
        }
        if (*unseen > KEEP_CAR_TICKS) *unseen = KEEP_CAR_TICKS;
        kept_cars++;
        if (!spr) continue;
        LONG d = far_from_players(*(LONG *)(spr + SPR_X), *(LONG *)(spr + SPR_X + 4));
        if (d > far_d) { far_d = d; far_car = c; }
        if (car_has_people(c) && d > far_d_people) { far_d_people = d; far_car_people = c; }
    }
    if (kept_cars > KEEP_CARS_MAX && far_car) {
        *(int *)(far_car + CAR_KIND) = KIND_EVICT;
        g_evicted_cars++;
        if (far_car == far_car_people) far_car_people = NULL;
    }

    /* peds (only while zoom.c adds them to the pedestrian limit, else they would empty the streets) */
    BOOL keep_peds = zoom_dummy_limit_patched();
    int peds = 0, kept = 0, walking = 0;
    BYTE *far_ped = NULL;
    far_d = -1;
    guard = 0;
    for (BYTE *p = *(BYTE **)(pedpool + POOL_FIRST); p && guard < LIST_MAX; p = *(BYTE **)(p + PED_NEXT), guard++) {
        peds++;
        WORD *off = (WORD *)(p + PED_OFFSCREEN);
        int type = *(int *)(p + PED_TYPE);
        BYTE *in_car = *(BYTE **)(p + PED_CAR);
        if (!*(void **)(p + PED_OBJECT)) {   /* in a kept car: not in the way of new pedestrians either */
            if (type == 3 && in_car && *(int *)(in_car + CAR_KIND) == KIND_KEPT && *(short *)(in_car + CAR_UNSEEN) >= KEEP_CAR_TICKS) {
                kept++;
                walking++;                   /* counted as a dummy on foot by the game */
            }
            continue;
        }
        if (!keep_peds || *off < KEEP_PED_TICKS || !ped_keepable(p)) continue;
        *off = KEEP_PED_TICKS;
        kept++;                              /* counted in the game's dummy count */
        if (type == 3) walking++;            /* a pedestrian on foot: takes a place in the dummy limit */
        LONG d = far_from_players(*(LONG *)(p + PED_X), *(LONG *)(p + PED_X + 4));
        if (d > far_d) { far_d = d; far_ped = p; }
    }
    if (peds > PED_POOL - POOL_SPARE) {
        if (far_ped) {
            int type = *(int *)(far_ped + PED_TYPE);
            WORD limit = type == 3 ? (*(int *)(far_ped + PED_STATE) == 1 ? 200 : (WORD)g_ped_limit) : 101;
            *(WORD *)(far_ped + PED_OFFSCREEN) = limit - 1;   /* the game removes it in this tick */
            if (type == 3) walking--;
            g_evicted_peds++;
        } else if (far_car_people) {
            *(int *)(far_car_people + CAR_KIND) = KIND_EVICT;
            g_evicted_cars++;
        }
    }
    g_persist_kept_walking = walking > 0 ? walking : 0;

    static DWORD n;
    if (++n % 1800 == 0)
        gl_log("persist: kept cars %d, kept peds %d (%d on foot), peds %d/%d, removed for room: cars %lu, peds %lu, cars gone out of sight %lu (in sight %lu)",
               kept_cars, kept, walking, peds, PED_POOL, g_evicted_cars, g_evicted_peds, g_gone_cars, g_gone_seen);
}

void persist_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_PERSIST", v, sizeof v) && v[0] == '0') { gl_log("persist: off (GTA2_PERSIST=0)"); return; }

    static const BYTE can_despawn[] = { 0x56, 0x8B, 0xF1, 0x83, 0xBE, 0xA0, 0x00, 0x00, 0x00, 0x09 };
    static const BYTE dec_kind[] = { 0x8B, 0x44, 0x24, 0x04, 0x48, 0x83, 0xF8, 0x09 };
    static const BYTE inc_kind[] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x8B, 0xF1, 0x57, 0xE8 };
    static const BYTE ped_limit[] = { 0x0F, 0xBF, 0x0D, 0x80, 0x5D, 0x5E, 0x00 };   /* movsx ecx,word [5E5D80h] at 0x43F0EB */
    if (memcmp((void *)VA_CAN_DESPAWN, can_despawn, sizeof can_despawn) || memcmp((void *)VA_DEC_KIND, dec_kind, sizeof dec_kind) ||
        memcmp((void *)VA_INC_KIND, inc_kind, sizeof inc_kind) || memcmp((void *)0x43F0EB, ped_limit, sizeof ped_limit) ||
        !tick_add(persist_tick, NULL)) {
        gl_log("persist: not installed (unknown gta2.exe)");
        return;
    }
    gl_log("persist: on (cars kept up to %d, peds while %d of %d pool places are free)", KEEP_CARS_MAX, POOL_SPARE, PED_POOL);
}
