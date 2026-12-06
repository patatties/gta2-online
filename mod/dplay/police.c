/* Police far away (gta2.exe 9.6f): cop cars and roadblocks appear well outside the picture instead of just
 * past its edge.
 *
 * Where police come from (names from the gta2_re decompilation, addresses 9.6f):
 * - Pursuit crews (Police::DispatchNewCrewToPursuit): EmergencyCrew::Service (0x4C5CA0) spawns the cop car or
 *   SWAT van with CarManager::SpawnCarAtRoadDirection (call at 0x4C5D1F). That searches the road network from
 *   the criminal's position for the first junction that is not on anyone's screen (Game::IsPointOnScreen
 *   0x45BC10, the players' game camera rectangles), then walks the road until the spot is off screen: the car
 *   appeared right past the edge of the picture. During that one call IsPointOnScreen answers for a rectangle
 *   COP_ROUTE_MARGIN blocks larger on every side (and smaller margins if nothing is found that far out).
 * - Patrol cop cars and roadblocks: TrafficSpawner::SpawnTrafficCar (0x4B34E0) looks for a road 5 blocks
 *   past the camera rectangle (Fix16 5 at 0x66C360, pushed at four places) and then, with a wanted level,
 *   may make it a cop car (rng 21..29 of 40) or start a roadblock there (Police::TryBeginRoadblock
 *   0x4A9A90, called at 0x4B3A95). Each call now runs twice when there is a wanted level:
 *     far pass, COP_TRAFFIC_OFFSET blocks out: only a cop car or a roadblock may come of it (every other
 *       choice of SelectTrafficCarModel, calls at 0x4B3A78 and 0x4B3B23, says "no car");
 *     near pass, the original 5 blocks: only ordinary traffic (no roadblock, and the police flag 0x5EAD5E
 *       turns the cop choice into a traffic car, as the game does when there are enough cop cars).
 *   Without a wanted level the call is the original one.
 * - Keeping them: Car::ManageDespawning (0x424090) counts a car as unseen when it is more than 5 blocks
 *   (Fix16 at 0x5E4CB8, read at 0x4240F0) outside every camera; a cop crew on patrol gives up after 80 unseen
 *   ticks and a roadblock after 200. For police cars (car kind 6) and roadblock cars (7) the margin is
 *   COP_SEEN_MARGIN, so the farther cars are not given up before they can arrive.
 *
 * - The same road search places ambulances (call at 0x4C5D8B), fire engines (0x450F89) and the cop car a cop on
 *   foot calls for (Ped::CallPoliceCar, 0x43D06A / 0x43D105): they come from EMS_ROUTE_MARGIN / COP_ROUTE_MARGIN
 *   blocks out too, so the player sees them drive in.
 * - Gang members who call their gang car (Ped, calls at 0x43C87D / 0x43CA13) get it from GANG_ROUTE_MARGIN blocks out.
 * - Police aggro range = a 1920x1080 screen at the original zoom, the same for everyone. A cop only goes for a player
 *   when the cop is "in view" of that player's game camera (Camera::IsSpriteInView 0x41F180, calls at 0x437940,
 *   0x43795B, 0x437E22, 0x437E40 in FindBestTargetPed / IsTargetValid). zoom.c widens that test with the view
 *   (network games x2.5 / y1.4), so cops reacted from far outside what a normal screen shows. During these calls the
 *   test uses 16:9 at zoom 1.0 instead (4:3 width x 4/3, the same height). Ped::FindBestTargetPed (0x437BE0) looks
 *   for threats in a square of max_x_check sprite grid cells (3); for police, SWAT, FBI, army, guards and roadblock
 *   cops it is 4/3 larger to cover that width.
 * - Chasing cars that fell more than 5 blocks behind every screen are put back on the road near the target every
 *   100 ticks (Car::SnapCarToGreenArrow 0x4268C0, call at 0x42D4E6, via TrySnapCarToNearestDrivableRoad which uses
 *   IsPointOnScreen): they popped up right past the edge of the picture. That search now uses SNAP_MARGIN blocks
 *   (then half, then 0), so they drive in.
 * - Buses: PublicTransport::BusesService (0x4B0F20) spawned the bus at the first bus stop that is ON screen
 *   (GetBusStopOnScreen 0x4B0CF0, call at 0x4B0F69): the bus appeared next to a stop you were looking at. A stop just
 *   outside the picture (within BUS_RING blocks) is now preferred, the original choice only when there is none.
 * - Army level: every traffic car becomes an APC, tank or jeep (the crew type 6 switch after SelectTrafficCarModel),
 *   right past the edge of the picture. The near (traffic) pass now sees crew type 3, and the far pass makes army
 *   vehicles, COP_TRAFFIC_OFFSET blocks out.
 *
 * Lockstep: everything depends only on game state and the constants here, so every machine does the same.
 * GTA2_POLICEFAR=0 turns it off (tests; every machine of a network test must use the same value). */
#include "gta2online.h"
#include <string.h>

#define COP_ROUTE_MARGIN   12    /* blocks: pursuit crews spawn at least this far outside the camera rectangle */
#define COP_TRAFFIC_OFFSET 17    /* blocks past the camera rectangle for patrol cop cars and roadblocks (game: 5) */
#define COP_SEEN_MARGIN    24    /* blocks: police / roadblock cars count as seen this far outside (game: 5) */
#define EMS_ROUTE_MARGIN   8     /* blocks: ambulances and fire engines */
#define GANG_ROUTE_MARGIN  8     /* blocks: cars called by gang members */
#define SNAP_MARGIN        8     /* blocks: chasing cars that fell behind are put back this far outside the picture */
#define BUS_RING           10    /* blocks: buses start at a stop at most this far outside the picture */
#define AGGRO_TWO          0x6000   /* IsSpriteInView "zoom * 2" for 16:9 at zoom 1.0: 2 / (4/3) = 1.5 */
#define AGGRO_VERT         9216     /* its height factor: 0.75 * 3/4 = 0.5625 (same height as 4:3) */
#define FIX(n) ((LONG)(n) << 14)

/* gta2.exe 9.6f */
#define VA_SPAWN_TRAFFIC  0x4B34E0   /* bool TrafficSpawner::SpawnTrafficCar(int side, int arrow, int blocked), thiscall, ret 0Ch */
#define VA_SEL_MODEL_1    0x4B3A78   /* call CarManager::SelectTrafficCarModel (normal choice) */
#define VA_SEL_MODEL_2    0x4B3B23   /* call CarManager::SelectTrafficCarModel (cop wanted but not possible) */
#define VA_SEL_MODEL      0x424980   /* int __thiscall(CarManager*, Player*, Zone*, Fix16 density, u16 *category), ret 10h */
#define VA_ROADBLOCK_CALL 0x4B3A95   /* call Police::TryBeginRoadblock */
#define VA_ROADBLOCK      0x4A9A90   /* bool __thiscall(Police*) */
#define VA_OFFSET_PUSHES  { 0x4B35E6, 0x4B364C, 0x4B36AF, 0x4B36F8 }   /* push offset Fix16 5 (0x66C360) */
#define VA_K_FIVE         0x66C360
#define VA_CREW_SPAWN     0x4C5D1F   /* EmergencyCrew::Service: call CarManager::SpawnCarAtRoadDirection (cop car / SWAT van) */
#define VA_CREW_SPAWN_EMS 0x4C5D8B   /* the same, ambulance (model 0x22) */
#define VA_FIRE_SPAWN     0x450F89   /* Firefighters: the same, fire engine (model 0x11) */
#define VA_CALL_COPCAR_1  0x43D06A   /* Ped::CallPoliceCar: the same, a cop car for cops on foot */
#define VA_CALL_COPCAR_2  0x43D105
#define VA_GANG_CAR_1     0x43C87D   /* Ped: a gang member calls the gang car (SpawnCarAtRoadDirection) */
#define VA_GANG_CAR_2     0x43CA13   /* the same, the second caller */
#define VA_FIND_TARGET    0x437BE0   /* Ped *Ped::FindBestTargetPed(int max_x_check), thiscall, ret 4 */
#define VA_SPAWN_ROAD_DIR 0x42A120   /* Car *__thiscall(CarManager*, int model, Fix16 x, Fix16 y, Fix16 z), ret 10h */
#define VA_ON_SCREEN      0x45BC10   /* bool Game::IsPointOnScreen(Fix16 x, Fix16 y), thiscall, ret 8 */
#define VA_IN_VIEW_BOUNDS 0x40CF60   /* bool Camera::IsPointInViewBounds(Fix16 x, Fix16 y), thiscall, ret 8 */
#define VA_DESPAWN_MGR    0x424090   /* void Car::ManageDespawning(), thiscall */
#define VA_IN_VIEW        0x41F180   /* bool Camera::IsSpriteInView(Sprite *, int wide), thiscall, ret 8 */
#define VA_AGGRO_CALLS    { 0x437940, 0x43795B, 0x437E22, 0x437E40 }
#define VA_SNAP_CALL      0x42D4E6   /* CarAI: call Car::SnapCarToGreenArrow */
#define VA_SNAP           0x4268C0   /* bool __thiscall(Car*, Fix16 x, Fix16 y, Fix16 z), ret 0Ch */
#define VA_BUS_STOP_CALL  0x4B0F69   /* BusesService: call PublicTransport::GetBusStopOnScreen */
#define VA_BUS_STOP       0x4B0CF0   /* TrainStation *__thiscall(PublicTransport*) */
#define G_SKIP_BUSES      (*(volatile BYTE *)0x5EAD54)
#define G_STATION_COUNT   (*(volatile BYTE *)0x66BB49)
#define POL_CREW_TYPE     0x65C      /* highest crew type in pursuit (3 police, 4 FBI, 6 army) */
#define VA_SEEN_MARGIN    0x4240F0   /* mov eax,[0x5E4CB8] (Fix16 5) */
#define VA_K_SEEN         0x5E4CB8
#define G_POLICE          (*(BYTE *volatile *)0x66B7A0)
#define POL_WANTED        0x654      /* int: highest wanted level of any pursuit (cop_level_enum) */
#define G_SKIP_POLICE     (*(volatile BYTE *)0x5EAD5E)
#define GAME_PLAYERS      0x04
#define GAME_NPLAYERS     0x23
#define PL_IN_USE         0x8E
#define PL_GAME_CAM       0x90
#define PL_AUX_CAM        0x208
#define PL_AUX_ACTIVE     0x2D0
#define CAM_LEFT          0x78       /* view bounds: left, right, top, bottom (Fix16) */
#define CAR_KIND          0xA0

typedef BYTE (__fastcall *Spawn_t)(void *self, void *edx, int side, int arrow, int blocked);
typedef int (__fastcall *SelModel_t)(void *self, void *edx, void *player, void *zone, LONG density, WORD *category);
typedef BYTE (__fastcall *ThisBool_t)(void *self, void *edx);
typedef void *(__fastcall *SpawnRoad_t)(void *self, void *edx, int model, LONG x, LONG y, LONG z);
typedef BYTE (__fastcall *InView_t)(void *cam, void *edx, LONG x, LONG y);
typedef void (__fastcall *ThisVoid_t)(void *self, void *edx);

static Spawn_t g_spawn_orig;               /* trampolines: the overwritten first bytes, then a jump back */
static ThisVoid_t g_despawn_orig;
typedef void *(__fastcall *FindTarget_t)(void *ped, void *edx, int max_x_check);
static FindTarget_t g_find_orig;
static LONG g_traffic_offset = FIX(5);     /* read by the patched pushes */
static LONG g_seen_margin = FIX(5);        /* read by the patched margin load */
static LONG g_k_seen = FIX(5);             /* the game's own margin (checked at first use) */
static LONG g_screen_margin;               /* Fix16; while nonzero IsPointOnScreen looks at a larger rectangle */
static enum { PASS_NONE, PASS_FAR, PASS_NEAR } g_pass;
static BOOL g_rb_started;                  /* far pass: the roadblock was begun by the model hook */
static DWORD g_far_cars, g_far_roadblocks, g_far_crews, g_near_crews, g_far_snaps, g_ring_buses;
extern LONG g_vr_two, g_vr_vert;          /* zoom.c: IsSpriteInView width / height factors */

/* ---------------------------------------------------------------- patching */

static BOOL write_code(DWORD va, const BYTE *orig, const BYTE *repl, int n, const char *why)
{
    BYTE *at = (BYTE *)(ULONG_PTR)va;
    if (orig && memcmp(at, orig, n)) { gl_log("police: patch skipped (bytes differ): %s", why); return FALSE; }
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, repl, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return TRUE;
}

static BOOL patch_call(DWORD va, DWORD expect_target, void *hook, const char *why)
{
    BYTE orig[5] = { 0xE8 }, repl[5] = { 0xE8 };
    DWORD rel = expect_target - (va + 5);
    memcpy(orig + 1, &rel, 4);
    rel = (DWORD)(ULONG_PTR)hook - (va + 5);
    memcpy(repl + 1, &rel, 4);
    return write_code(va, orig, repl, 5, why);
}

/* the first n bytes of a function (checked, position independent) copied to new code that jumps back after them;
   the function's start then jumps to hook. Returns the copy (call it as the original) or NULL. */
static void *hook_entry(DWORD va, const BYTE *orig, int n, void *hook, const char *why)
{
    if (n < 5 || memcmp((void *)(ULONG_PTR)va, orig, n)) { gl_log("police: hook skipped (bytes differ): %s", why); return NULL; }
    BYTE *tr = VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return NULL;
    memcpy(tr, orig, n);
    tr[n] = 0xE9;
    DWORD rel = (va + n) - (DWORD)(ULONG_PTR)(tr + n + 5);
    memcpy(tr + n + 1, &rel, 4);
    BYTE jmp[16];
    memset(jmp, 0x90, sizeof jmp);
    jmp[0] = 0xE9;
    rel = (DWORD)(ULONG_PTR)hook - (va + 5);
    memcpy(jmp + 1, &rel, 4);
    FlushInstructionCache(GetCurrentProcess(), tr, 32);
    return write_code(va, orig, jmp, n, why) ? tr : NULL;
}

/* ---------------------------------------------------------------- patrol cop cars and roadblocks */

static int wanted_level(void)
{
    BYTE *pol = G_POLICE;
    return pol ? *(int *)(pol + POL_WANTED) : 0;
}

/* both calls of SelectTrafficCarModel inside SpawnTrafficCar */
static int __fastcall sel_model_1(void *self, void *edx, void *player, void *zone, LONG density, WORD *category)
{
    if (g_pass == PASS_FAR) {
        /* the game asks for a traffic car here and calls TryBeginRoadblock after it: in the far pass only the
           roadblock may come of it, so ask for that now and give it a car model (the roadblock replaces it) */
        BYTE *pol = G_POLICE;
        g_rb_started = pol && ((ThisBool_t)VA_ROADBLOCK)(pol, NULL);
        if (g_rb_started) { *category = 1; return 0; }
        if (pol && pol[POL_CREW_TYPE] == 6) {   /* army: an ordinary traffic choice becomes an APC / tank / jeep */
            int m = ((SelModel_t)VA_SEL_MODEL)(self, edx, player, zone, density, category);
            if (*category == 1) return m;
        }
        *category = 0;
        return 0;
    }
    return ((SelModel_t)VA_SEL_MODEL)(self, edx, player, zone, density, category);
}

static int __fastcall sel_model_2(void *self, void *edx, void *player, void *zone, LONG density, WORD *category)
{
    if (g_pass == PASS_FAR) { *category = 0; return 0; }   /* no cop car possible: nothing in the far pass */
    return ((SelModel_t)VA_SEL_MODEL)(self, edx, player, zone, density, category);
}

static BYTE __fastcall roadblock_hook(void *police, void *edx)
{
    if (g_pass == PASS_NEAR) return 0;
    if (g_pass == PASS_FAR && g_rb_started) { g_rb_started = FALSE; return 1; }
    return ((ThisBool_t)VA_ROADBLOCK)(police, edx);
}

static BYTE __fastcall spawn_traffic(void *self, void *edx, int side, int arrow, int blocked)
{
    if (g_pass != PASS_NONE || wanted_level() < 1)   /* no police in traffic without a wanted level: the original */
        return g_spawn_orig(self, edx, side, arrow, blocked);

    BYTE *pol = G_POLICE;
    BYTE rb_before = pol ? pol[0x664] : 0;
    BYTE cops_before = pol ? pol[0x658] : 0;
    g_pass = PASS_FAR;
    g_rb_started = FALSE;
    g_traffic_offset = FIX(COP_TRAFFIC_OFFSET);
    BYTE r = g_spawn_orig(self, edx, side, arrow, blocked);
    g_traffic_offset = FIX(5);
    g_rb_started = FALSE;
    if (pol && pol[0x658] != cops_before) g_far_cars++;
    if (pol && pol[0x664] && !rb_before) g_far_roadblocks++;
    if (!r) {
        BYTE skip = G_SKIP_POLICE;
        BYTE crew = pol ? pol[POL_CREW_TYPE] : 0;
        g_pass = PASS_NEAR;
        G_SKIP_POLICE = 1;
        if (crew == 6) pol[POL_CREW_TYPE] = 3;   /* army vehicles only in the far pass */
        r = g_spawn_orig(self, edx, side, arrow, blocked);
        if (crew == 6) pol[POL_CREW_TYPE] = crew;
        G_SKIP_POLICE = skip;
    }
    g_pass = PASS_NONE;
    return r;
}

/* ---------------------------------------------------------------- pursuit crews */

static BOOL in_bounds(BYTE *cam, LONG x, LONG y, LONG m)
{
    LONG *b = (LONG *)(cam + CAM_LEFT);
    return x >= b[0] - m && x <= b[1] + m && y >= b[2] - m && y <= b[3] + m;
}

/* replaces Game::IsPointOnScreen: the original test, or with g_screen_margin a larger rectangle */
static BYTE __fastcall on_screen(BYTE *game, void *edx, LONG x, LONG y)
{
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    for (int i = 0; i < n; i++) {
        BYTE *p = pl[i];
        if (!p[PL_IN_USE]) continue;
        if (g_screen_margin) {
            if (in_bounds(p + PL_GAME_CAM, x, y, g_screen_margin)) return 1;
            if (p[PL_AUX_ACTIVE] && in_bounds(p + PL_AUX_CAM, x, y, g_screen_margin)) return 1;
        } else {
            if (((InView_t)VA_IN_VIEW_BOUNDS)(p + PL_GAME_CAM, NULL, x, y)) return 1;
            if (p[PL_AUX_ACTIVE] && ((InView_t)VA_IN_VIEW_BOUNDS)(p + PL_AUX_CAM, NULL, x, y)) return 1;
        }
    }
    return 0;
}

static void *spawn_far(void *mgr, void *edx, int model, LONG x, LONG y, LONG z, LONG m)
{
    const LONG margins[] = { m, m / 2, 0 };
    void *car = NULL;
    for (int i = 0; i < 3 && !car; i++) {
        g_screen_margin = margins[i];
        car = ((SpawnRoad_t)VA_SPAWN_ROAD_DIR)(mgr, edx, model, x, y, z);
        if (car) { if (i == 0) g_far_crews++; else g_near_crews++; }
    }
    g_screen_margin = 0;
    return car;
}

static void *__fastcall crew_spawn(void *mgr, void *edx, int model, LONG x, LONG y, LONG z)
{
    /* police and SWAT far out; ambulances and fire engines (they come for something near a player) less far */
    return spawn_far(mgr, edx, model, x, y, z, (model == 0x22 || model == 0x11) ? FIX(EMS_ROUTE_MARGIN) : FIX(COP_ROUTE_MARGIN));
}

/* the car a gang member calls for: from out of sight, not just past the edge of the picture */
static void *__fastcall gang_spawn(void *mgr, void *edx, int model, LONG x, LONG y, LONG z)
{
    return spawn_far(mgr, edx, model, x, y, z, FIX(GANG_ROUTE_MARGIN));
}

/* chasing cars that fell behind come back from SNAP_MARGIN blocks out */
static BYTE __fastcall snap_car(void *car, void *edx, LONG x, LONG y, LONG z)
{
    const LONG margins[] = { FIX(SNAP_MARGIN), FIX(SNAP_MARGIN) / 2, 0 };
    BYTE r = 0;
    for (int i = 0; i < 3 && !r; i++) {
        g_screen_margin = margins[i];
        r = ((BYTE (__fastcall *)(void *, void *, LONG, LONG, LONG))VA_SNAP)(car, edx, x, y, z);
        if (r && i == 0) g_far_snaps++;
    }
    g_screen_margin = 0;
    return r;
}

/* ---------------------------------------------------------------- buses */

/* replaces the call of GetBusStopOnScreen: a bus stop just outside the picture, else the original choice */
static void *__fastcall bus_stop(BYTE *pt, void *edx)
{
    if (G_SKIP_BUSES) return NULL;
    int n = G_STATION_COUNT;
    BYTE *game = *(BYTE **)0x5EB4FC;
    for (int i = 0; i < n && game; i++) {
        BYTE *st = pt + i * 52;
        BYTE *zone = *(BYTE **)(st + 0x10);
        if (*(int *)st != 1 || !zone) continue;
        LONG x = FIX(zone[1]), y = FIX(zone[2]);
        if (on_screen(game, NULL, x, y)) continue;
        g_screen_margin = FIX(BUS_RING);
        BYTE close = on_screen(game, NULL, x, y);
        g_screen_margin = 0;
        if (close) { g_ring_buses++; return st; }
    }
    return ((void *(__fastcall *)(void *, void *))VA_BUS_STOP)(pt, edx);
}

/* ---------------------------------------------------------------- police aggro range */

/* the four "is the cop in the player's view" tests of the target search: a 1920x1080 screen at the original zoom */
static BYTE __fastcall aggro_in_view(void *cam, void *edx, void *sprite, int wide)
{
    LONG two = g_vr_two, vert = g_vr_vert;
    if (zoom_dummy_limit_patched()) { g_vr_two = AGGRO_TWO; g_vr_vert = AGGRO_VERT; }
    BYTE r = ((BYTE (__fastcall *)(void *, void *, void *, int))VA_IN_VIEW)(cam, edx, sprite, wide);
    g_vr_two = two; g_vr_vert = vert;
    return r;
}

/* police, SWAT, FBI, army, guards and roadblock cops search a square of sprite grid cells for threats (3 in the
   game, sized for 4:3): 4/3 of it covers the 16:9 aggro view */
static void *__fastcall find_target(BYTE *ped, void *edx, int max_x_check)
{
    int occ = *(int *)(ped + 0x240);
    if ((occ >= 24 && occ <= 27) || occ == 29 || occ == 30 || occ == 37) max_x_check = (max_x_check * 4 + 2) / 3;
    return g_find_orig(ped, edx, max_x_check);
}

/* ---------------------------------------------------------------- keeping them */

static void __fastcall despawn_mgr(BYTE *car, void *edx)
{
    int kind = *(int *)(car + CAR_KIND);
    g_seen_margin = (kind == 6 || kind == 7) ? FIX(COP_SEEN_MARGIN) : g_k_seen;
    g_despawn_orig(car, edx);
}

/* test mode only (GTA2_TEST=1, GTA2_TEST_WANTED=<points>, 600 = 1 star .. 12000 = 6): player 1 keeps at least
   these wanted points, to see the police arrive in a background test */
static int g_test_wanted;

static void police_tick(void)
{
    if (g_test_wanted) {
        BYTE *game = *(BYTE **)0x5EB4FC, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        if (ped && *(short *)(ped + 0x20A) < g_test_wanted) *(short *)(ped + 0x20A) = (short)g_test_wanted;
        static DWORD t;
        if (ped && G_POLICE && ++t % 50 == 1)   /* Police::RegisterCriminal (0x4A9D60): a pursuit for these points */
            ((void (__fastcall *)(void *, void *, void *))0x4A9D60)(G_POLICE, NULL, ped);
    }
    static DWORD n, logged_far, logged_rb, logged_crew;
    static BOOL checked;
    if (!checked) {                      /* the game's constants are set by now */
        checked = TRUE;
        g_k_seen = *(LONG *)VA_K_SEEN;
        LONG five = *(LONG *)VA_K_FIVE;
        gl_log("police: game constants: traffic offset %.2f, seen margin %.2f", five / 16384.0, g_k_seen / 16384.0);
    }
    if (++n % 900 == 0 && (g_far_cars != logged_far || g_far_roadblocks != logged_rb || g_far_crews + g_near_crews + g_far_snaps + g_ring_buses != logged_crew)) {
        logged_far = g_far_cars; logged_rb = g_far_roadblocks; logged_crew = g_far_crews + g_near_crews + g_far_snaps + g_ring_buses;
        gl_log("police: far patrol cars %lu, far roadblocks %lu, pursuit crews far %lu / nearer %lu, far chase snaps %lu, buses off screen %lu",
               g_far_cars, g_far_roadblocks, g_far_crews, g_near_crews, g_far_snaps, g_ring_buses);
    }
}

/* ---------------------------------------------------------------- setup */

void police_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_POLICEFAR", v, sizeof v) && v[0] == '0') { gl_log("police: far spawns off (GTA2_POLICEFAR=0)"); return; }

    /* every patched place must hold what is expected, else nothing is patched */
    static const DWORD pushes[] = VA_OFFSET_PUSHES;
    static const BYTE push_five[5] = { 0x68, 0x60, 0xC3, 0x66, 0x00 };
    static const BYTE spawn_start[] = { 0x81, 0xEC, 0x2C, 0x02, 0x00, 0x00 };             /* sub esp,22Ch */
    static const BYTE despawn_start[] = { 0x83, 0xEC, 0x08, 0xA0, 0x5B, 0xAD, 0x5E, 0x00 }; /* sub esp,8; mov al,[5EAD5Bh] */
    static const BYTE seen_load[] = { 0xA1, 0xB8, 0x4C, 0x5E, 0x00 };
    static const BYTE on_screen_start[] = { 0x33, 0xC0, 0x53, 0x8A, 0x41, 0x23 };
    struct { DWORD va, target; } calls[] = {
        { VA_SEL_MODEL_1, VA_SEL_MODEL }, { VA_SEL_MODEL_2, VA_SEL_MODEL }, { VA_ROADBLOCK_CALL, VA_ROADBLOCK },
        { VA_CREW_SPAWN, VA_SPAWN_ROAD_DIR }, { VA_CREW_SPAWN_EMS, VA_SPAWN_ROAD_DIR }, { VA_FIRE_SPAWN, VA_SPAWN_ROAD_DIR },
        { VA_CALL_COPCAR_1, VA_SPAWN_ROAD_DIR }, { VA_CALL_COPCAR_2, VA_SPAWN_ROAD_DIR },
        { VA_GANG_CAR_1, VA_SPAWN_ROAD_DIR }, { VA_GANG_CAR_2, VA_SPAWN_ROAD_DIR },
        { VA_SNAP_CALL, VA_SNAP }, { VA_BUS_STOP_CALL, VA_BUS_STOP },
        { 0x437940, VA_IN_VIEW }, { 0x43795B, VA_IN_VIEW }, { 0x437E22, VA_IN_VIEW }, { 0x437E40, VA_IN_VIEW } };
    static const BYTE find_start[] = { 0x83, 0xEC, 0x1C, 0x55, 0x56, 0x57, 0x8B, 0xF9 };   /* sub esp,1Ch; push ebp,esi,edi; mov edi,ecx */
    BOOL ok = !memcmp((void *)VA_SPAWN_TRAFFIC, spawn_start, sizeof spawn_start) &&
              !memcmp((void *)VA_DESPAWN_MGR, despawn_start, sizeof despawn_start) &&
              !memcmp((void *)VA_SEEN_MARGIN, seen_load, sizeof seen_load) &&
              !memcmp((void *)VA_ON_SCREEN, on_screen_start, sizeof on_screen_start);
    for (int i = 0; ok && i < 4; i++) ok = !memcmp((void *)pushes[i], push_five, 5);
    for (int i = 0; ok && i < (int)(sizeof calls / sizeof calls[0]); i++) {
        BYTE *at = (BYTE *)calls[i].va;
        ok = at[0] == 0xE8 && calls[i].va + 5 + *(LONG *)(at + 1) == calls[i].target;
    }
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_WANTED", v, sizeof v))
        g_test_wanted = atoi(v);
    if (!ok || !tick_add(police_tick, NULL)) { gl_log("police: not installed (unknown gta2.exe)"); return; }

    g_spawn_orig = (Spawn_t)hook_entry(VA_SPAWN_TRAFFIC, spawn_start, sizeof spawn_start, (void *)spawn_traffic, "traffic spawner");
    if (!g_spawn_orig) return;
    for (int i = 0; i < 4; i++) {
        BYTE repl[5] = { 0x68 };
        LONG *p = &g_traffic_offset;
        memcpy(repl + 1, &p, 4);
        write_code(pushes[i], push_five, repl, 5, "traffic spawn offset");
    }
    patch_call(VA_SEL_MODEL_1, VA_SEL_MODEL, (void *)sel_model_1, "traffic model (far pass)");
    patch_call(VA_SEL_MODEL_2, VA_SEL_MODEL, (void *)sel_model_2, "traffic model when no cop car (far pass)");
    patch_call(VA_ROADBLOCK_CALL, VA_ROADBLOCK, (void *)roadblock_hook, "roadblock start");

    BYTE jmp[5] = { 0xE9 };
    DWORD rel = (DWORD)(ULONG_PTR)on_screen - (VA_ON_SCREEN + 5);
    memcpy(jmp + 1, &rel, 4);
    write_code(VA_ON_SCREEN, on_screen_start, jmp, 5, "on screen test");
    patch_call(VA_CREW_SPAWN, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "pursuit crew spawn");
    patch_call(VA_CREW_SPAWN_EMS, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "ambulance spawn");
    patch_call(VA_FIRE_SPAWN, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "fire engine spawn");
    patch_call(VA_CALL_COPCAR_1, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "cop car called by a cop");
    patch_call(VA_CALL_COPCAR_2, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "cop car called by a cop");
    patch_call(VA_GANG_CAR_1, VA_SPAWN_ROAD_DIR, (void *)gang_spawn, "gang car");
    patch_call(VA_GANG_CAR_2, VA_SPAWN_ROAD_DIR, (void *)gang_spawn, "gang car");
    patch_call(VA_SNAP_CALL, VA_SNAP, (void *)snap_car, "chase snap");
    patch_call(VA_BUS_STOP_CALL, VA_BUS_STOP, (void *)bus_stop, "bus stop");
    static const DWORD aggro[] = VA_AGGRO_CALLS;
    for (int i = 0; i < 4; i++) patch_call(aggro[i], VA_IN_VIEW, (void *)aggro_in_view, "police aggro view");
    g_find_orig = (FindTarget_t)hook_entry(VA_FIND_TARGET, find_start, sizeof find_start, (void *)find_target, "police search range");

    g_despawn_orig = (ThisVoid_t)hook_entry(VA_DESPAWN_MGR, despawn_start, sizeof despawn_start, (void *)despawn_mgr, "despawn margin");
    if (g_despawn_orig) {
        BYTE repl[5] = { 0xA1 };
        LONG *p = &g_seen_margin;
        memcpy(repl + 1, &p, 4);
        write_code(VA_SEEN_MARGIN, seen_load, repl, 5, "seen margin");
    }
    gl_log("police: far spawns on (pursuit crews %d+ blocks out, patrol cars / roadblocks %d, kept within %d)",
           COP_ROUTE_MARGIN, COP_TRAFFIC_OFFSET, COP_SEEN_MARGIN);
}
