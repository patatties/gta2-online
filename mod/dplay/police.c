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
 *   cops, including the walking army guard (occupation 31), it is 4/3 larger to cover that width. Once a player is
 *   wanted the whole (wide) view counts again and the square is 2x: these tests also keep the pursuit's last-seen
 *   position fresh, and with only the 1080p part the chase turned to "searching" whenever the player was at the
 *   side of a wide screen (stars faded, little pressure). Walking army guards (spawned on the pavement outside the
 *   wider view) otherwise never noticed a player standing beyond the original 3-block search; the 4-block fallback
 *   in the game never reached them either, so they walked around without attacking.
 * - Chasing cars that fell more than 5 blocks behind every screen are put back on the road near the target every
 *   100 ticks (Car::SnapCarToGreenArrow 0x4268C0, call at 0x42D4E6, via TrySnapCarToNearestDrivableRoad which uses
 *   IsPointOnScreen): they popped up right past the edge of the picture. That search now uses SNAP_MARGIN blocks
 *   (then half, then MIN_MARGIN), so they drive in.
 * - Never in sight: every "outside the picture" test here (the margins of IsPointOnScreen, the far traffic pass, the
 *   test before a snap at 0x42D4AE) is against each player's LARGEST possible picture (view_rect): in network games
 *   the simulated camera rectangle is fixed (zoom.c) but a player may look at 21:9 zoomed out to 2.0, so it is widened
 *   to that; nothing ever falls back to "just past the edge" (a car not placed now is asked for again later).
 * - 2027 gameplay (gameplay_active(); always on in network games) keeps up the pressure of the original chases
 *   without anything appearing in view:
 *     cut-off: a chasing car that fell behind comes back on a road in front of the player (or a street beside their
 *       route, CUT_SIDE blocks across), just outside the largest picture: k_cut_margin blocks, closer at more stars;
 *       the next snap may come after k_snap_ticks (game: 100; written into the instruction at 0x42D51E);
 *     three police crews at 3 and 4 stars instead of two (UpdatePursuitTargets, immediates at 0x4AA128 / 0x4AA146);
 *     roadblocks only on the side of the screen the player drives towards: on their route.
 *   The player's direction comes from their camera centre over the last 16 ticks (game state, taken before each tick).
 * - Buses: PublicTransport::BusesService (0x4B0F20) spawned the bus at the first bus stop that is ON screen
 *   (GetBusStopOnScreen 0x4B0CF0, call at 0x4B0F69): the bus appeared next to a stop you were looking at. A stop just
 *   outside the picture (within BUS_RING blocks) is now preferred, the original choice only when there is none.
 * - Army level: every traffic car becomes an APC, tank or jeep (the crew type 6 switch after SelectTrafficCarModel),
 *   right past the edge of the picture. The near (traffic) pass now sees crew type 3, and the far pass makes army
 *   vehicles, COP_TRAFFIC_OFFSET blocks out.
 *
 * - Six-star army on foot (0.4.93): walking army guards (occupation 31, Char_Pool SpawnPedestrianAt default
 *   branch) and army crew soldiers (occupation 27) have mThreatSearch = line_of_sight_1 and
 *   mThreatReaction = 1/2. Ped::Threat_Reaction_AI 0x43F340 only refreshes their target through the one global
 *   line-of-sight slot (gLosCheckSlotFree 0x591E8A: one ped per tick, cleared again at 0x43F8AD / 0x43FC1C), and
 *   every tick without it counts as "target unseen" (mTargetUnseenCounter +0x20C incremented at 0x43FBF3). After
 *   15 such ticks it gives up (SetObjective2(no_obj), bAttacking cleared at 0x43FCA4). With the mod's dozens of
 *   line-of-sight peds (walking guards spread over the wide view, crew soldiers) they starve each other, so a
 *   guard attacks for a moment and then drops the player; and they only ever acquire a target when the guard is
 *   in the player's camera view and the player in its 90-degree view cone (IsThreatToSearchingPed 0x437670, mode 5).
 *   While the army is the highest crew type in pursuit (mHighestCrewTypeInPursuit 6), every army soldier on foot
 *   now gets the nearest wanted player as its kill target (the game's own objective kill_char_on_foot_20, set with
 *   the game's Ped::SetObjective2 0x436920) and its unseen counter is kept at 0, so it hunts and attacks
 *   persistently like the original army close to the player. Game state only, the same on every machine.
 * Lockstep: everything depends only on game state and the constants here, so every machine does the same.
 * GTA2_POLICEFAR=0 turns it off (tests; every machine of a network test must use the same value). */
#include "gta2online.h"
#include <string.h>

#define COP_ROUTE_MARGIN   10    /* blocks: pursuit crews spawn at least this far outside the camera rectangle */
#define COP_TRAFFIC_OFFSET 17    /* blocks past the camera rectangle for patrol cop cars and roadblocks (game: 5) */
#define COP_SEEN_MARGIN    24    /* blocks: police / roadblock cars count as seen this far outside (game: 5) */
#define EMS_ROUTE_MARGIN   6     /* blocks: ambulances and fire engines */
#define GANG_ROUTE_MARGIN  6     /* blocks: cars called by gang members */
#define SNAP_MARGIN        8     /* blocks: chasing cars that fell behind are put back this far outside the picture */
#define BUS_RING           10    /* blocks: buses start at a stop at most this far outside the picture */
#define AGGRO_TWO          0x6000   /* IsSpriteInView "zoom * 2" for 16:9 at zoom 1.0: 2 / (4/3) = 1.5 */
#define AGGRO_VERT         9216     /* its height factor: 0.75 * 3/4 = 0.5625 (same height as 4:3) */
#define MIN_MARGIN         2     /* blocks: the least any police / emergency / gang car is placed outside every picture */
#define MAXVIEW_X10        36    /* widest real picture: 21:9 at zoom-out 2.0 = 3.6 x the original 4:3 width (x10) */
#define MAXVIEW_Y10        20    /* and 2.0 x its height */
#define FAR_PAST_VIEW      6     /* blocks: patrol cop cars / roadblocks at least this far past the largest picture */
#define CUT_SIDE           7     /* blocks: 2027 gameplay, cars that fell behind may come back on a street this far beside the route */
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
#define VA_SNAP_SEEN_CALL 0x42D4AE   /* CarAI: call Game::IsSpriteInAnyPlayerBounds (no snap while seen) */
#define VA_IN_ANY_BOUNDS  0x45C420   /* bool __thiscall(Game*, Sprite*, Fix16 margin), ret 8 */
#define VA_SNAP_TIMER_IMM 0x42D522   /* mov word [ecx+34h], 100: the snap timer after a snap (imm16) */
#define VA_CREWS_3_IMM    0x4AA128   /* UpdatePursuitTargets: police crews wanted at 3 stars (mov byte [esi+71h], 2) */
#define VA_CREWS_4_IMM    0x4AA146   /* the same at 4 stars (with one SWAT crew) */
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
#define G_NETGAME         (*(volatile int *)0x673E2C)
#define VA_GAME           0x5EB4FC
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
static DWORD g_crew_fails, g_snap_fails;   /* no road found out of sight */
static WORD *g_snap_imm;                  /* VA_SNAP_TIMER_IMM, made writable */
static BYTE *g_crews_imm[2];               /* VA_CREWS_3_IMM, VA_CREWS_4_IMM, made writable */
static void check_unseen(BYTE *car);
extern LONG g_vr_two, g_vr_vert, g_vr_half;   /* zoom.c: in-view and camera bounds factors */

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

/* ---------------------------------------------------------------- what players can see */

/* the largest picture a player could have from this camera. Network games simulate a fixed rectangle for every
   camera (zoom.c: x2.5 / y1.4 of the original 4:3 view), but a player may look at it on 3440x1440 (21:9) zoomed out
   to 2.0: 3.6 x the original width and 2.0 x its height; the rectangle is widened to that, so nothing placed outside
   it can be in anyone's picture whatever their screen and zoom (and every machine computes the same). Single
   player: the camera bounds already are this screen's view at the current zoom (plus 10 %). */
static void view_rect(BYTE *cam, LONG r[4])
{
    LONG *b = (LONG *)(cam + CAM_LEFT);
    memcpy(r, b, 16);
    if (!G_NETGAME) return;
    LONG cx = b[0] / 2 + b[1] / 2, cy = b[2] / 2 + b[3] / 2;
    LONGLONG hx = ((LONGLONG)b[1] - b[0]) / 2, hy = ((LONGLONG)b[3] - b[2]) / 2;
    LONGLONG half = g_vr_half > 0 ? g_vr_half : 0x2000, vert = g_vr_vert > 0 ? g_vr_vert : 0x3000;
    LONGLONG mx = hx * 0x2000 * MAXVIEW_X10 / (half * 10);
    LONGLONG my = hy * 0x2000 * 0x3000 * MAXVIEW_Y10 / (half * vert * 10);
    if (mx < hx) mx = hx;
    if (my < hy) my = hy;
    r[0] = cx - (LONG)mx; r[1] = cx + (LONG)mx; r[2] = cy - (LONG)my; r[3] = cy + (LONG)my;
}

static BOOL in_view(BYTE *cam, LONG x, LONG y, LONG m)
{
    LONG r[4];
    view_rect(cam, r);
    return x >= r[0] - m && x <= r[1] + m && y >= r[2] - m && y <= r[3] + m;
}

static BYTE *game_ptr(void) { return *(BYTE *volatile *)VA_GAME; }

/* could any player see (x, y), m blocks (Fix16) around their largest picture included */
static BOOL seen_by_any(LONG x, LONG y, LONG m)
{
    BYTE *game = game_ptr();
    if (!game) return TRUE;
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    for (int i = 0; i < n; i++) {
        BYTE *p = pl[i];
        if (!p || !p[PL_IN_USE]) continue;
        if (in_view(p + PL_GAME_CAM, x, y, m)) return TRUE;
        if (p[PL_AUX_ACTIVE] && in_view(p + PL_AUX_CAM, x, y, m)) return TRUE;
    }
    return FALSE;
}

BOOL police_seen_by_any(LONG x, LONG y, LONG m) { return seen_by_any(x, y, m); }

/* each player's camera centre over the last HIST ticks (taken before every tick: game state only): which way they go */
#define HIST 32
#define MAX_PL 8
static LONG g_hist_x[MAX_PL][HIST] RB_STATE, g_hist_y[MAX_PL][HIST] RB_STATE;
static DWORD g_hist_n RB_STATE;

static void cam_centre(BYTE *p, LONG *x, LONG *y)
{
    LONG *b = (LONG *)(p + PL_GAME_CAM + CAM_LEFT);
    *x = b[0] / 2 + b[1] / 2;
    *y = b[2] / 2 + b[3] / 2;
}

static void hist_tick(void)
{
    BYTE *game = game_ptr();
    if (!game) return;
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    DWORD k = g_hist_n % HIST;
    for (int i = 0; i < n && i < MAX_PL; i++) {
        BYTE *p = pl[i];
        if (!p) continue;
        cam_centre(p, &g_hist_x[i][k], &g_hist_y[i][k]);
    }
    g_hist_n++;
}

/* the way player i moved over the last 16 ticks as a direction with its larger component 1.0 (Fix16); FALSE when it
   hardly moves */
static BOOL heading(int i, LONG *ux, LONG *uy)
{
    if (i < 0 || i >= MAX_PL || g_hist_n < 17) return FALSE;
    DWORD now = (g_hist_n - 1) % HIST, then = (g_hist_n - 17) % HIST;
    LONG dx = g_hist_x[i][now] - g_hist_x[i][then], dy = g_hist_y[i][now] - g_hist_y[i][then];
    LONG ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, m = ax > ay ? ax : ay;
    if (m < FIX(1)) return FALSE;   /* under 1 block in 16 ticks: standing or walking */
    *ux = (LONG)((LONGLONG)dx * FIX(1) / m);
    *uy = (LONG)((LONGLONG)dy * FIX(1) / m);
    return TRUE;
}

/* ---------------------------------------------------------------- patrol cop cars and roadblocks */

static int wanted_level(void)
{
    BYTE *pol = G_POLICE;
    return pol ? *(int *)(pol + POL_WANTED) : 0;
}

static BOOL g_rb_side_ok RB_STATE = TRUE;           /* far pass: a roadblock may start on this side */

/* SpawnTrafficCar's side (1 top, 2 bottom, 3 right, 4 left: the arrows it asks for are down, up, left, right) */
static int player_index(BYTE *p)
{
    BYTE *game = game_ptr();
    if (!game || !p) return -1;
    int n = game[GAME_NPLAYERS];
    for (int i = 0; i < n && i < MAX_PL; i++) if (((BYTE **)(game + GAME_PLAYERS))[i] == p) return i;
    return -1;
}

/* 2027 gameplay: a roadblock only on the side the player drives towards, so it lands on their route */
static BOOL roadblock_side_ok(BYTE *spawner, int side)
{
    LONG ux, uy;
    if (!gameplay_active() || !heading(player_index(*(BYTE **)(spawner + 0xC)), &ux, &uy)) return TRUE;
    LONG ax = ux < 0 ? -ux : ux, ay = uy < 0 ? -uy : uy;
    int ahead = ay >= ax ? (uy > 0 ? 2 : 1) : (ux > 0 ? 3 : 4);
    return side == ahead;
}

/* the far pass looks for a road this far past the camera bounds: COP_TRAFFIC_OFFSET, and at least FAR_PAST_VIEW
   past the largest picture of every player */
static LONG far_offset(void)
{
    LONG off = FIX(COP_TRAFFIC_OFFSET);
    BYTE *game = game_ptr();
    if (!game) return off;
    int n = game[GAME_NPLAYERS];
    for (int i = 0; i < n; i++) {
        BYTE *p = ((BYTE **)(game + GAME_PLAYERS))[i];
        if (!p || !p[PL_IN_USE]) continue;
        LONG r[4], *b = (LONG *)(p + PL_GAME_CAM + CAM_LEFT);
        view_rect(p + PL_GAME_CAM, r);
        LONG ex = b[0] - r[0], ey = b[2] - r[2];
        LONG need = (ex > ey ? ex : ey) + FIX(FAR_PAST_VIEW);
        if (need > off) off = need;
    }
    return off;
}

/* far pass: the spot SpawnTrafficCar found (its car rectangle, TrafficSpawner+4) must be out of every player's largest
   picture, also another player's than the one the spawner works for */
static BYTE *g_cur_spawner;
static BOOL far_spot_seen(void)
{
    LONG *rc = g_cur_spawner ? *(LONG **)(g_cur_spawner + 4) : NULL;
    if (!rc) return TRUE;
    return seen_by_any(rc[0] / 2 + rc[1] / 2, rc[2] / 2 + rc[3] / 2, FIX(MIN_MARGIN));
}

/* both calls of SelectTrafficCarModel inside SpawnTrafficCar */
static int __fastcall sel_model_1(void *self, void *edx, void *player, void *zone, LONG density, WORD *category)
{
    if (g_pass == PASS_FAR) {
        /* the game asks for a traffic car here and calls TryBeginRoadblock after it: in the far pass only the
           roadblock may come of it, so ask for that now and give it a car model (the roadblock replaces it) */
        BYTE *pol = G_POLICE;
        if (far_spot_seen()) { *category = 0; return 0; }
        g_rb_started = pol && g_rb_side_ok && ((ThisBool_t)VA_ROADBLOCK)(pol, NULL);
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
    if (g_pass == PASS_FAR) {
        /* the cop car choice (rng): a spot someone could see gets neither a roadblock nor the cop car (the police
           flag sends it to SelectTrafficCarModel, which says "no car" in the far pass) */
        if (far_spot_seen()) { G_SKIP_POLICE = 1; return 0; }
        if (!g_rb_side_ok) return 0;
    }
    return ((ThisBool_t)VA_ROADBLOCK)(police, edx);
}

static BYTE __fastcall spawn_traffic(void *self, void *edx, int side, int arrow, int blocked)
{
    if (g_pass != PASS_NONE || wanted_level() < 1)   /* no police in traffic without a wanted level: the original */
        return g_spawn_orig(self, edx, side, arrow, blocked);

    BYTE *pol = G_POLICE;
    BYTE rb_before = pol ? pol[0x664] : 0;
    BYTE cops_before = pol ? pol[0x658] : 0;
    BYTE skip = G_SKIP_POLICE;
    g_pass = PASS_FAR;
    g_cur_spawner = (BYTE *)self;
    g_rb_started = FALSE;
    g_rb_side_ok = roadblock_side_ok((BYTE *)self, side);
    g_traffic_offset = far_offset();
    BYTE r = g_spawn_orig(self, edx, side, arrow, blocked);
    g_traffic_offset = FIX(5);
    g_rb_started = FALSE;
    G_SKIP_POLICE = skip;
    if (pol && pol[0x658] != cops_before) g_far_cars++;
    if (pol && pol[0x664] && !rb_before) g_far_roadblocks++;
    if (!r) {
        BYTE crew = pol ? pol[POL_CREW_TYPE] : 0;
        g_pass = PASS_NEAR;
        G_SKIP_POLICE = 1;
        if (crew == 6) pol[POL_CREW_TYPE] = 3;   /* army vehicles only in the far pass */
        r = g_spawn_orig(self, edx, side, arrow, blocked);
        if (crew == 6) pol[POL_CREW_TYPE] = crew;
        G_SKIP_POLICE = skip;
    }
    g_pass = PASS_NONE;
    g_cur_spawner = NULL;
    return r;
}

/* ---------------------------------------------------------------- pursuit crews */

/* replaces Game::IsPointOnScreen: the original test, or with g_screen_margin every player's largest picture plus that */
static BYTE __fastcall on_screen(BYTE *game, void *edx, LONG x, LONG y)
{
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    for (int i = 0; i < n; i++) {
        BYTE *p = pl[i];
        if (!p[PL_IN_USE]) continue;
        if (g_screen_margin) {
            if (in_view(p + PL_GAME_CAM, x, y, g_screen_margin)) return 1;
            if (p[PL_AUX_ACTIVE] && in_view(p + PL_AUX_CAM, x, y, g_screen_margin)) return 1;
        } else {
            if (((InView_t)VA_IN_VIEW_BOUNDS)(p + PL_GAME_CAM, NULL, x, y)) return 1;
            if (p[PL_AUX_ACTIVE] && ((InView_t)VA_IN_VIEW_BOUNDS)(p + PL_AUX_CAM, NULL, x, y)) return 1;
        }
    }
    return 0;
}

static void *spawn_far(void *mgr, void *edx, int model, LONG x, LONG y, LONG z, LONG m)
{
    /* never closer than MIN_MARGIN to anyone's largest picture: with no road that far out, no car this time (the
       game asks again later) */
    const LONG margins[] = { m, m / 2, FIX(MIN_MARGIN) };
    void *car = NULL;
    for (int i = 0; i < 3 && !car; i++) {
        g_screen_margin = margins[i];
        car = ((SpawnRoad_t)VA_SPAWN_ROAD_DIR)(mgr, edx, model, x, y, z);
        if (car) { if (i == 0) g_far_crews++; else g_near_crews++; }
    if (car) check_unseen((BYTE *)car); else g_crew_fails++;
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

/* ---------------------------------------------------------------- chasing cars that fell behind */

typedef BYTE (__fastcall *Snap_t)(void *car, void *edx, LONG x, LONG y, LONG z);

/* 2027 gameplay, by wanted level 0..6: blocks past the largest picture where a car that fell behind comes back, and
   the ticks before it may be put back again (game: 100) */
static const BYTE k_cut_margin[7] = { 8, 8, 8, 6, 5, 4, 3 };
static const WORD k_snap_ticks[7] = { 100, 100, 100, 85, 70, 60, 50 };
static DWORD g_cut_seq RB_STATE;                    /* which side first: ahead, ahead-left, ahead-right in turn (game state) */
static DWORD g_in_sight;                  /* test check: cars placed where a player could see them (must stay 0) */

/* test check after a placement: the car must be outside every largest picture */
static void check_unseen(BYTE *car)
{
    BYTE *spr = car ? *(BYTE **)(car + 0x50) : NULL;
    if (spr && seen_by_any(*(LONG *)(spr + 0x14), *(LONG *)(spr + 0x18), 0)) g_in_sight++;
}
static DWORD g_cutoffs;

static int nearest_player(LONG x, LONG y)
{
    BYTE *game = game_ptr();
    if (!game) return -1;
    int n = game[GAME_NPLAYERS], best = -1;
    LONG bd = 0;
    for (int i = 0; i < n && i < MAX_PL; i++) {
        BYTE *p = ((BYTE **)(game + GAME_PLAYERS))[i];
        if (!p || !p[PL_IN_USE]) continue;
        LONG cx, cy;
        cam_centre(p, &cx, &cy);
        LONG dx = cx - x, dy = cy - y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        LONG d = dx > dy ? dx : dy;
        if (best < 0 || d < bd) { best = i; bd = d; }
    }
    return best;
}

/* "insluiten": put the car on a road in front of the player (or on a street beside their route), just outside every
   player's largest picture, facing whatever way that road goes; TRUE when it was placed */
/* puts the car on a road block near the point just outside player i's largest picture (plus margin m) in direction
   (ux, uy) (unit vector, 1 << 14), straight there or a street CUT_SIDE blocks to either side; TRUE when placed.
   The game's own search (TrySnapCarToNearestDrivableRoad) cannot do this from the player: it raises its z by one
   on every block it walks and gives up above z 7, so it walks only a few blocks, never past a wide picture. */
static BOOL place_beyond(void *car, void *edx, int i, LONG ux, LONG uy, LONG z, LONG m)
{
    BYTE *p = ((BYTE **)(game_ptr() + GAME_PLAYERS))[i];
    LONG r[4], cx, cy;
    view_rect(p + PL_GAME_CAM, r);
    cam_centre(p, &cx, &cy);
    LONG ax = ux < 0 ? -ux : ux, ay = uy < 0 ? -uy : uy;
    /* along the main axis of travel to the edge of the picture plus the margin (the other component follows) */
    LONG reach = (ax >= ay ? (r[1] - r[0]) / 2 : (r[3] - r[2]) / 2) + m + FIX(2);
    LONG px = cx + (LONG)((LONGLONG)ux * reach >> 14), py = cy + (LONG)((LONGLONG)uy * reach >> 14);
    LONG wx = -uy, wy = ux;                /* across the route */
    const LONG side[3] = { 0, FIX(CUT_SIDE), -FIX(CUT_SIDE) };
    g_screen_margin = m;
    BYTE ok = 0;
    for (int k = 0; k < 3 && !ok; k++) {
        LONG s = side[(k + g_cut_seq) % 3];
        LONG qx = px + (LONG)((LONGLONG)wx * s >> 14), qy = py + (LONG)((LONGLONG)wy * s >> 14);
        /* the nearest block with a road arrow within 2 blocks (SnapCarToGreenArrow needs the road block itself) */
        for (int d = 0; d <= 2 && !ok; d++)
            for (int oy = -d; oy <= d && !ok; oy++)
                for (int ox = -d; ox <= d && !ok; ox++) {
                    if (ox != -d && ox != d && oy != -d && oy != d) continue;
                    LONG tx = (qx & ~0x3FFF) + FIX(ox) + FIX(1) / 2, ty = (qy & ~0x3FFF) + FIX(oy) + FIX(1) / 2;
                    if (tx < FIX(2) || ty < FIX(2) || tx > FIX(253) || ty > FIX(253)) continue;
                    if (seen_by_any(tx, ty, m)) continue;
                    ok = ((Snap_t)VA_SNAP)(car, edx, tx, ty, z);
                }
    }
    g_screen_margin = 0;
    g_cut_seq++;
    return ok;
}

static BOOL cut_off(void *car, void *edx, LONG x, LONG y, LONG z, int wanted)
{
    int i = nearest_player(x, y);
    LONG ux, uy;
    if (i < 0 || !heading(i, &ux, &uy)) return FALSE;
    BOOL ok = place_beyond(car, edx, i, ux, uy, z, FIX(k_cut_margin[wanted < 0 ? 0 : wanted > 6 ? 6 : wanted]));
    if (ok) g_cutoffs++;
    return ok;
}

/* when the game's own search finds nothing: behind the player (or beside, standing still: the four sides) */
static BOOL put_back(void *car, void *edx, LONG x, LONG y, LONG z)
{
    int i = nearest_player(x, y);
    if (i < 0) return FALSE;
    LONG ux, uy;
    if (heading(i, &ux, &uy)) {
        const LONG d[3][2] = { { -ux, -uy }, { -uy, ux }, { uy, -ux } };
        for (int k = 0; k < 3; k++)
            if (place_beyond(car, edx, i, d[k][0], d[k][1], z, FIX(SNAP_MARGIN) / 2)) return TRUE;
        return FALSE;
    }
    const LONG d[4][2] = { { 0, FIX(1) }, { FIX(1), 0 }, { 0, -FIX(1) }, { -FIX(1), 0 } };
    for (int k = 0; k < 4; k++) {
        int j = (k + (int)g_cut_seq) & 3;
        if (place_beyond(car, edx, i, d[j][0], d[j][1], z, FIX(SNAP_MARGIN) / 2)) return TRUE;
    }
    return FALSE;
}
static DWORD g_put_back;

/* chasing cars that fell behind come back out of sight: with 2027 gameplay in front of the player, sooner and closer
   the higher the wanted level; else (or with no road there) behind, SNAP_MARGIN blocks out as before */
static BYTE __fastcall snap_car(void *car, void *edx, LONG x, LONG y, LONG z)
{
    int wanted = wanted_level();
    BOOL on = gameplay_active();
    BYTE r = on && wanted >= 1 && cut_off(car, edx, x, y, z, wanted);
    const LONG margins[] = { FIX(SNAP_MARGIN), FIX(SNAP_MARGIN) / 2, FIX(MIN_MARGIN) };
    for (int i = 0; i < 3 && !r; i++) {
        g_screen_margin = margins[i];
        r = ((Snap_t)VA_SNAP)(car, edx, x, y, z);
        if (r && i == 0) g_far_snaps++;
    }
    g_screen_margin = 0;
    if (!r && (r = (BYTE)put_back(car, edx, x, y, z))) g_put_back++;
    if (r) check_unseen((BYTE *)car);
    else {
        g_snap_fails++;
        /* the game tries again every tick until it succeeds; wait a second instead */
        BYTE *task = *(BYTE **)((BYTE *)car + 0x60);
        if (task) *(WORD *)(task + 0x34) = 30;
    }
    /* the game sets the next snap timer right after this returns (mov word [task+34h], 100 at 0x42D51E) */
    if (r && g_snap_imm) {
        WORD t = on ? k_snap_ticks[wanted < 0 ? 0 : wanted > 6 ? 6 : wanted] : 100;
        if (*g_snap_imm != t) *g_snap_imm = t;
    }
    return r;
}

/* the test before a snap: a car is only put back when no one can see it (the game: 5 blocks past the camera bounds,
   less than a zoomed-out 21:9 picture shows in a network game) */
static BYTE __fastcall snap_seen(void *game, void *edx, BYTE *sprite, LONG m)
{
    if (((BYTE (__fastcall *)(void *, void *, void *, LONG))VA_IN_ANY_BOUNDS)(game, edx, sprite, m)) return 1;
    return sprite && seen_by_any(*(LONG *)(sprite + 0x14), *(LONG *)(sprite + 0x18), FIX(MIN_MARGIN));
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
        if (seen_by_any(x, y, FIX(MIN_MARGIN))) continue;
        if (seen_by_any(x, y, FIX(BUS_RING))) { g_ring_buses++; return st; }
    }
    return ((void *(__fastcall *)(void *, void *))VA_BUS_STOP)(pt, edx);
}

/* ---------------------------------------------------------------- police aggro range */

/* the four "is the cop in the player's view" tests of the target search (they also refresh the pursuit's
   last-seen position, Police::UpdateLastSeenCoordsForCriminal, without which the pursuit turns to searching and the
   stars fade). A player without stars: a 1920x1080 screen at the original zoom (when cops start to react). A wanted
   player: the whole simulated view (as the game, widened by zoom.c), so a chase is not lost because the player is
   at the side of a wide screen. */
static BYTE *player_of_cam(void *cam)
{
    BYTE *game = game_ptr();
    if (!game) return NULL;
    int n = game[GAME_NPLAYERS];
    for (int i = 0; i < n; i++) {
        BYTE *p = ((BYTE **)(game + GAME_PLAYERS))[i];
        if (p && ((BYTE *)cam == p + PL_GAME_CAM || (BYTE *)cam == p + PL_AUX_CAM)) return p;
    }
    return NULL;
}

static DWORD g_aggro_kept;                 /* sightings kept that the 1080p view would have missed */

static BYTE __fastcall aggro_in_view(void *cam, void *edx, void *sprite, int wide)
{
    typedef BYTE (__fastcall *View_t)(void *, void *, void *, int);
    BYTE *p = player_of_cam(cam), *ped = p ? *(BYTE **)(p + 0x2C4) : NULL;
    BOOL wanted = ped && *(short *)(ped + 0x20A) >= 600;
    LONG two = g_vr_two, vert = g_vr_vert;
    if (zoom_dummy_limit_patched()) { g_vr_two = AGGRO_TWO; g_vr_vert = AGGRO_VERT; }
    BYTE r = ((View_t)VA_IN_VIEW)(cam, edx, sprite, wide);
    g_vr_two = two; g_vr_vert = vert;
    if (!r && wanted && zoom_dummy_limit_patched()) {
        r = ((View_t)VA_IN_VIEW)(cam, edx, sprite, wide);
        if (r) g_aggro_kept++;
    }
    return r;
}

/* police, SWAT, FBI, army, guards and roadblock cops search a square of sprite grid cells for threats (3 in the
   game, sized for 4:3): 4/3 of it covers the 16:9 aggro view */
static void *__fastcall find_target(BYTE *ped, void *edx, int max_x_check)
{
    int occ = *(int *)(ped + 0x240);
    if ((occ >= 24 && occ <= 27) || occ == 29 || occ == 30 || occ == 31 || occ == 37)
        max_x_check = wanted_level() >= 1 ? max_x_check * 2 : (max_x_check * 4 + 2) / 3;   /* in a chase: as far as the wide view */
    return g_find_orig(ped, edx, max_x_check);
}

/* ---------------------------------------------------------------- six-star army on foot */

#define PED_ATTACKER      0x144
#define PED_INTERNAL_TGT  0x14C
#define PED_NEXT          0x160
#define PED_GAMEOBJ       0x168
#define PED_CAR           0x16C
#define PED_CAM           0x1AC
#define PED_UNSEEN        0x20C
#define PED_WANTED        0x20A
#define PED_FLAGS         0x21C   /* mBf21C: bit 0 active, bit 2 bPanicking */
#define PED_OCC           0x240
#define PED_INTERNAL_OBJ  0x25C
#define PED_STATE1        0x278   /* 8 immobilized, 9 dead */
#define PL_PED            0x2C4
#define VA_SET_OBJ2       0x436920   /* void Ped::SetObjective2(int objective, s16 timer), thiscall */
#define OBJ_KILL_CHAR     0x14       /* kill_char_on_foot_20 */
#define ARMY_OCC_CREW     27
#define ARMY_OCC_WALKING  31

/* all army soldiers on foot go for the wanted player while the army is the highest crew type in pursuit */
static void army_hunt(void)
{
    BYTE *pol = G_POLICE;
    if (!pol || pol[POL_CREW_TYPE] != 6) return;
    BYTE *game = game_ptr();
    if (!game) return;
    int n = game[GAME_NPLAYERS];
    BYTE **pl = (BYTE **)(game + GAME_PLAYERS);
    BYTE *tgt[MAX_PL];
    int nt = 0;
    for (int i = 0; i < n && i < MAX_PL; i++) {
        BYTE *p = pl[i];
        if (!p || !p[PL_IN_USE]) continue;
        BYTE *pd = *(BYTE **)(p + PL_PED);
        if (!pd || !(*(DWORD *)(pd + PED_FLAGS) & 1) || !*(BYTE **)(pd + PED_GAMEOBJ)) continue;
        int st = *(int *)(pd + PED_STATE1);
        if (st == 8 || st == 9) continue;
        if (*(short *)(pd + PED_WANTED) <= 0) continue;
        tgt[nt++] = pd;
    }
    if (!nt) return;
    BYTE *pp = *(BYTE **)0x5E5BBC, *ped = pp ? *(BYTE **)(pp + 4) : NULL;
    for (int k = 0; ped && k < 1000; k++, ped = *(BYTE **)(ped + PED_NEXT)) {
        int occ = *(int *)(ped + PED_OCC);
        if (occ != ARMY_OCC_CREW && occ != ARMY_OCC_WALKING) continue;
        DWORD fl = *(DWORD *)(ped + PED_FLAGS);
        if (!(fl & 1) || !*(BYTE **)(ped + PED_GAMEOBJ) || *(BYTE **)(ped + PED_CAR)) continue;
        int st = *(int *)(ped + PED_STATE1);
        if (st == 8 || st == 9) continue;
        /* nearest wanted player, first in player order on a tie (game state only) */
        LONG px = *(LONG *)(ped + PED_CAM), py = *(LONG *)(ped + PED_CAM + 4);
        BYTE *t = NULL;
        LONG bd = 0;
        for (int i = 0; i < nt; i++) {
            LONG dx = *(LONG *)(tgt[i] + PED_CAM) - px, dy = *(LONG *)(tgt[i] + PED_CAM + 4) - py;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            LONG d = dx > dy ? dx : dy;
            if (!t || d < bd) { t = tgt[i]; bd = d; }
        }
        if (*(int *)(ped + PED_INTERNAL_OBJ) != OBJ_KILL_CHAR || *(BYTE **)(ped + PED_INTERNAL_TGT) != t) {
            ((void (__fastcall *)(void *, void *, int, int))VA_SET_OBJ2)(ped, NULL, OBJ_KILL_CHAR, 9999);
            *(BYTE **)(ped + PED_INTERNAL_TGT) = t;
        }
        *(DWORD *)(ped + PED_FLAGS) |= 4;       /* bPanicking */
        *(WORD *)(ped + PED_UNSEEN) = 0;        /* the shared line-of-sight slot must not make it give up */
    }
}

/* ---------------------------------------------------------------- keeping them */

static void __fastcall despawn_mgr(BYTE *car, void *edx)
{
    int kind = *(int *)(car + CAR_KIND);
    g_seen_margin = (kind == 6 || kind == 7) ? FIX(COP_SEEN_MARGIN) : g_k_seen;
    g_despawn_orig(car, edx);
}

/* test mode only (GTA2_TEST=1, GTA2_TEST_WANTED=<points>, 600 = 1 star .. 12000 = 6): player 1 keeps at least
   these wanted points, to see the police arrive in a background test. GTA2_TEST_WANTED_AT=<tick>: only from
   that game tick on (first play without a wanted level, then the chase starts: the streets are already full of
   pedestrians, as when the wanted level rises in play). GTA2_TEST_WANTED2=<tick> (network games):
   player 2 is held wanted too, and player 1 is let go at that tick (points 0 once): his pursuit (the first) ends
   while player 2's goes on (police wanted level must stay up: the several-wanted-players fix) */
static int g_test_wanted, g_test_wanted2;
static int g_test_wanted_at;           /* GTA2_TEST_WANTED_AT=<tick>: hold the wanted points only from this tick on */
static int g_test_min_hp = 1000, g_test_last_hp, g_test_deaths;   /* test report: lowest health / deaths since the last line (log only) */
static int g_net_stars = 4;             /* online star cap (NETCOPS_MAX_STARS); test mode only: GTA2_TEST_NETSTARS=<1..6> */

static void police_tick(void)
{
    hist_tick();
    army_hunt();
    if (g_crews_imm[0]) {               /* 2027 gameplay: three police crews at 3 and 4 stars (game: two) */
        BYTE want = gameplay_active() ? 3 : 2;
        for (int i = 0; i < 2; i++) if (*g_crews_imm[i] != want) *g_crews_imm[i] = want;
    }
    if (g_test_wanted) {
        BYTE *game = *(BYTE **)0x5EB4FC, *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        static DWORD t RB_STATE;        /* rollback state: the same ticks on every machine */
        ++t;
        if (!g_test_wanted_at || t >= (DWORD)g_test_wanted_at) {   /* GTA2_TEST_WANTED_AT: the chase starts later */
        BOOL let_go = g_test_wanted2 && t >= (DWORD)g_test_wanted2;
        if (g_test_wanted2 && t == (DWORD)g_test_wanted2 && ped) *(short *)(ped + 0x20A) = 0;
        if (ped && !let_go && *(short *)(ped + 0x20A) < g_test_wanted) *(short *)(ped + 0x20A) = (short)g_test_wanted;
        BYTE *pl2 = g_test_wanted2 && game && game[GAME_NPLAYERS] > 1 ? *(BYTE **)(game + GAME_PLAYERS + 4) : NULL;
        BYTE *ped2 = pl2 ? *(BYTE **)(pl2 + 0x2C4) : NULL;
        if (ped2 && *(short *)(ped2 + 0x20A) < g_test_wanted) *(short *)(ped2 + 0x20A) = (short)g_test_wanted;
        if (G_POLICE && G_POLICE[0x660] < g_net_stars) G_POLICE[0x660] = (BYTE)g_net_stars;   /* network games: the game allows 1 star, cops on 4 (Police+0x660) */
        for (int i = 0; G_POLICE && i < 2; i++) {   /* as Ped::AddWanted does (0x435402): never above the cap */
            BYTE *pd = i ? ped2 : ped;
            BYTE cap = G_POLICE[0x660];
            if (pd && ((BYTE (__fastcall *)(void *, void *))0x434C00)(pd, NULL) > cap)
                ((void (__fastcall *)(void *, void *, int))0x434CD0)(pd, NULL, cap);
        }
        if (ped) {                      /* test report: lowest health and deaths between the 30 s lines */
            int hp = *(short *)(ped + 0x216);
            if (hp >= 0 && hp < g_test_min_hp) g_test_min_hp = hp;
            if (g_test_last_hp >= 0 && g_test_last_hp <= 30 && hp >= 80) g_test_deaths++;   /* health back up: respawned */
            g_test_last_hp = hp;
        }
        if (G_POLICE && t % 50 == 1) {   /* Police::RegisterCriminal (0x4A9D60): a pursuit for these points */
            if (ped && !let_go) ((void (__fastcall *)(void *, void *, void *))0x4A9D60)(G_POLICE, NULL, ped);
            if (ped2) ((void (__fastcall *)(void *, void *, void *))0x4A9D60)(G_POLICE, NULL, ped2);
        }
        }
    }
    static DWORD n, logged_far, logged_rb, logged_crew;
    static BOOL checked;
    if (!checked) {                      /* the game's constants are set by now */
        checked = TRUE;
        g_k_seen = *(LONG *)VA_K_SEEN;
        LONG five = *(LONG *)VA_K_FIVE;
        gl_log("police: game constants: traffic offset %.2f, seen margin %.2f", five / 16384.0, g_k_seen / 16384.0);
    }
    if (g_test_wanted && n % 900 == 450) {
        BYTE *game = game_ptr(), *pl = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL;
        BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
        gl_log("police: test: player 1 ped %p, wanted points %d, police wanted level %d, max stars %d, police skipped %d", ped, ped ? *(short *)(ped + 0x20A) : -1, wanted_level(), G_POLICE ? G_POLICE[0x660] : -1, G_SKIP_POLICE);
        {   /* pedestrians in the pool and the walking army guards among them (wanted level test) */
            BYTE *pp = *(BYTE **)0x5E5BBC, *p = pp ? *(BYTE **)(pp + 4) : NULL;
            int peds = 0, army = 0;
            for (int k = 0; p && k < 1000; k++, p = *(BYTE **)(p + 0x160)) {
                peds++;
                if (*(int *)(p + 0x240) == 31) army++;
            }
            gl_log("police: test: peds %d, walking army guards %d, dummy count %d of %d", peds, army, *(BYTE *)0x5E5BEA,
                   zoom_dummy_limit(wanted_level()));
        }
        {   /* army soldiers on foot (occupation 31 walking guards, 27 crew soldiers): attacking the player? (wanted level test) */
            BYTE *pp = *(BYTE **)0x5E5BBC, *p = pp ? *(BYTE **)(pp + 4) : NULL;
            int peds = 0, crew = 0, crew_foot = 0, target_player = 0, tg_guard = 0, tg_crew = 0, panicking = 0, attacking = 0, at_guard = 0, at_crew = 0;
            for (int k = 0; p && k < 1000; k++, p = *(BYTE **)(p + 0x160)) {
                int occ = *(int *)(p + 0x240);
                if (occ != 31 && occ != 27) continue;
                int is_walk = occ == 31;
                if (is_walk) peds++;
                else { crew++; if (!*(BYTE **)(p + 0x16C)) crew_foot++; }
                DWORD fl = *(DWORD *)(p + 0x21C);
                if (*(BYTE **)(p + 0x14C) == ped) { target_player++; if (is_walk) tg_guard++; else tg_crew++; }
                if (fl & 4) panicking++;
                if (fl & 0x800) { attacking++; if (is_walk) at_guard++; else at_crew++; }
            }
            int hp = ped ? *(short *)(ped + 0x216) : -1;
            gl_log("police: test: army guards %d, crew soldiers %d (%d on foot), targeting player %d (guards %d, crew %d), panicking %d, attacking %d (guards %d, crew %d); player health %d, lowest %d, deaths %d",
                   peds, crew, crew_foot, target_player, tg_guard, tg_crew, panicking, attacking, at_guard, at_crew, hp, g_test_min_hp, g_test_deaths);
            g_test_min_hp = 1000;
        }
        if (g_test_wanted2 && G_POLICE) {
            BYTE *t = G_POLICE + 0x464;
            gl_log("police: test: pursuits (criminal, wanted level, state): %p %d %d | %p %d %d | %p %d %d", *(void **)t, *(int *)(t + 4), *(int *)(t + 8),
                   *(void **)(t + 0x7C), *(int *)(t + 0x7C + 4), *(int *)(t + 0x7C + 8), *(void **)(t + 2 * 0x7C), *(int *)(t + 2 * 0x7C + 4), *(int *)(t + 2 * 0x7C + 8));
        }
    }
    if (n == 300) {                      /* the cameras are in place by now */
        BYTE *game = game_ptr(), *p = game ? *(BYTE **)(game + GAME_PLAYERS) : NULL;
        if (p) {
            LONG r[4], *b = (LONG *)(p + PL_GAME_CAM + CAM_LEFT);
            view_rect(p + PL_GAME_CAM, r);
            gl_log("police: player 1 camera bounds %.1f x %.1f blocks, largest picture %.1f x %.1f (network %d)",
                   (b[1] - b[0]) / 16384.0, (b[3] - b[2]) / 16384.0, (r[1] - r[0]) / 16384.0, (r[3] - r[2]) / 16384.0, G_NETGAME != 0);
        }
    }
    if (++n % 900 == 0 && (g_far_cars != logged_far || g_far_roadblocks != logged_rb || g_far_crews + g_near_crews + g_far_snaps + g_ring_buses + g_cutoffs + g_put_back + g_in_sight + g_crew_fails + g_snap_fails != logged_crew)) {
        logged_far = g_far_cars; logged_rb = g_far_roadblocks; logged_crew = g_far_crews + g_near_crews + g_far_snaps + g_ring_buses + g_cutoffs + g_put_back + g_in_sight + g_crew_fails + g_snap_fails;
        gl_log("police: far patrol cars %lu, far roadblocks %lu, pursuit crews far %lu / nearer %lu, far chase snaps %lu, cut-offs ahead %lu, put back behind %lu, buses off screen %lu, placed in sight %lu, no spot out of sight: crews %lu, snaps %lu, sightings kept %lu",
               g_far_cars, g_far_roadblocks, g_far_crews, g_near_crews, g_far_snaps, g_cutoffs, g_put_back, g_ring_buses, g_in_sight, g_crew_fails, g_snap_fails, g_aggro_kept);
    }
}

/* ---------------------------------------------------------------- police in network games
 *
 * GTA2's host lobby has a "Cops" check box (network setting "police", off by default; it travels to every
 * machine in the session's group data, and the game sets bSkip_police 0x5EAD5E from it at the start). With it
 * on, the original game allows one star and its Police object follows several wanted players badly (gta2.exe
 * 9.6f, Police at 0x66B7A0, four pursuit targets of 0x7C bytes at +0x464):
 *   - Police::UpdatePursuitTargets (0x4AA030) stops at the first empty target: once the first wanted player's
 *     pursuit ended, the others were no longer updated (no new crews, no escalation, no end);
 *   - the pursuit timer (0x4A9E80, called at 0x4AEFC0) only counts down the first target: another player's
 *     pursuit never went to "searching", so his stars never timed out;
 *   - the "have criminals" flag (0x66B7A4) is set to 1 when a pursuit starts and decremented when one ends: with
 *     two pursuits the end of one stopped all police work until the next crime.
 * Network games with cops on get the three fixed, and up to four stars (police and SWAT, no FBI or army; Peter:
 * no six stars online) instead of one (Police+0x660, the
 * constructor sets 1 in network games). Everything is decided from game state in Police::Service itself, so
 * every machine does the same; with cops off (or in single player) the original code runs unchanged. */
#define VA_POL_SERVICE    0x4AEF70   /* void Police::Service(), thiscall: starts with mov al,[0x66B7A4] */
#define VA_TARGETS_ENTRY  0x4AA04E   /* UpdatePursuitTargets: je 0x4AA6B7 (first target empty: return) */
#define VA_TARGETS_TAIL   0x4AA68E   /* cmp dword [esi],0; jne 0x4AA056 (next target, the loop's end) */
#define VA_TIMER_CALL     0x4AEFC0   /* Police::Service: call the first target's timer */
#define VA_TIMER          0x4A9E80
#define VA_PED_ACTIVE     0x433B40   /* bool __thiscall Ped::IsActive */
#define VA_PED_DEAD       0x403B60   /* bool __thiscall Ped::IsDead */
#define G_HAVE_CRIMINALS  (*(volatile BYTE *)0x66B7A4)
#define POL_TARGETS       0x464
#define TGT_SIZE          0x7C
#define N_TARGETS         4
#define POL_MAX_STARS     0x660
#define NETCOPS_MAX_STARS 4         /* Peter (2026-12-11): no six stars online; 4 = police and SWAT, no FBI or army */

static ThisVoid_t g_service_orig;
BYTE g_netcops;                            /* this Police::Service call: network game with cops on (game state) */
DWORD g_va_targets_top = 0x4AA056, g_va_targets_exit = 0x4AA697, g_va_targets_ret = 0x4AA6B7;

/* at VA_TARGETS_TAIL (jmp here): with cops in a network game, skip empty targets instead of stopping there.
   idx byte at [esp+18h], esi = the target. */
__attribute__((naked)) void netcops_targets_tail(void)
{
    __asm__ volatile(
        "cmpb $0, _g_netcops\n\t"
        "je 2f\n"
        "1:\n\t"
        "cmpl $0, (%esi)\n\t"
        "jne 3f\n"
        "4:\n\t"
        "movb 0x18(%esp), %al\n\t"
        "incb %al\n\t"
        "cmpb $4, %al\n\t"
        "jae 5f\n\t"
        "movb %al, 0x18(%esp)\n\t"
        "addl $0x7C, %esi\n\t"
        "jmp 1b\n"
        "2:\n\t"
        "cmpl $0, (%esi)\n\t"
        "jne 3f\n"
        "5:\n\t"
        "jmp *_g_va_targets_exit\n"
        "3:\n\t"
        "jmp *_g_va_targets_top\n\t"
        /* at VA_TARGETS_ENTRY (je here): the first target is empty. Original: return; cops: look at the next ones
           (the loop body expects ebp and edi pushed). */
        ".globl _netcops_targets_entry\n"
        "_netcops_targets_entry:\n\t"
        "cmpb $0, _g_netcops\n\t"
        "jne 6f\n\t"
        "jmp *_g_va_targets_ret\n"
        "6:\n\t"
        "pushl %ebp\n\t"
        "pushl %edi\n\t"
        "jmp 4b\n\t");
}
void netcops_targets_entry(void);

typedef BYTE (__fastcall *PedBool_t)(void *ped, void *edx);

/* every target's timer, as the game does for the first one */
static void __fastcall pursuit_timers(BYTE *police, void *edx)
{
    if (!g_netcops) { ((ThisVoid_t)VA_TIMER)(police, edx); return; }
    for (int i = 0; i < N_TARGETS; i++) {
        BYTE *t = police + POL_TARGETS + i * TGT_SIZE, *ped = *(BYTE **)t;
        if (!ped) continue;
        if (!((PedBool_t)VA_PED_ACTIVE)(ped, NULL) || ((PedBool_t)VA_PED_DEAD)(ped, NULL)) { *(int *)(t + 8) = 4; continue; }
        WORD *timer = (WORD *)(t + 0xC);
        if (*timer) (*timer)--;
        if (*(int *)(t + 8) == 3 && !*timer) *(int *)(t + 8) = 5;
    }
}

static DWORD g_netcops_ticks;              /* log only */
static BOOL g_netcops_old;                 /* test mode only, GTA2_TEST_NETCOPS_OLD=1: the game's own pursuit code (A/B) */
static void __fastcall police_service(BYTE *police, void *edx)
{
    BOOL on = G_NETGAME && !G_SKIP_POLICE;
    g_netcops = on && !g_netcops_old;
    if (on && police[POL_MAX_STARS] == 1) police[POL_MAX_STARS] = (BYTE)g_net_stars;
    if (on) {
        if (g_netcops) {
            BYTE any = 0;
            for (int i = 0; i < N_TARGETS; i++) if (*(void **)(police + POL_TARGETS + i * TGT_SIZE)) any = 1;
            G_HAVE_CRIMINALS = any;
        }
        if (g_netcops_ticks++ == 0) gl_log("police: network game with cops: up to 4 stars (police and SWAT, no FBI or army), every wanted player followed");
    }
    g_service_orig(police, edx);
}

static void netcops_init(void)
{
    char v[8];
    g_netcops_old = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' &&
                    GetEnvironmentVariableA("GTA2_TEST_NETCOPS_OLD", v, sizeof v) && v[0] == '1';
    static const BYTE service_start[] = { 0xA0, 0xA4, 0xB7, 0x66, 0x00 };         /* mov al,[66B7A4h] */
    static const BYTE entry_je[] = { 0x0F, 0x84, 0x63, 0x06, 0x00, 0x00 };          /* je 0x4AA6B7 */
    static const BYTE tail[] = { 0x83, 0x3E, 0x00, 0x0F, 0x85, 0xBF, 0xF9, 0xFF, 0xFF };   /* cmp [esi],0; jne 0x4AA056 */
    BYTE *c = (BYTE *)VA_TIMER_CALL;
    if (memcmp((void *)VA_TARGETS_ENTRY, entry_je, sizeof entry_je) || memcmp((void *)VA_TARGETS_TAIL, tail, sizeof tail) ||
        c[0] != 0xE8 || VA_TIMER_CALL + 5 + *(LONG *)(c + 1) != VA_TIMER) { gl_log("police: network cops fixes not installed (bytes differ)"); return; }
    g_service_orig = (ThisVoid_t)hook_entry(VA_POL_SERVICE, service_start, sizeof service_start, (void *)police_service, "police service");
    if (!g_service_orig) return;
    BYTE je[6] = { 0x0F, 0x84 }, jmp[9] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90 };
    DWORD rel = (DWORD)(ULONG_PTR)netcops_targets_entry - (VA_TARGETS_ENTRY + 6);
    memcpy(je + 2, &rel, 4);
    write_code(VA_TARGETS_ENTRY, entry_je, je, 6, "pursuit targets entry");
    rel = (DWORD)(ULONG_PTR)netcops_targets_tail - (VA_TARGETS_TAIL + 5);
    memcpy(jmp + 1, &rel, 4);
    write_code(VA_TARGETS_TAIL, tail, jmp, 9, "pursuit targets loop");
    patch_call(VA_TIMER_CALL, VA_TIMER, (void *)pursuit_timers, "pursuit timers");
}

/* ---------------------------------------------------------------- setup */

void police_init(void)
{
    char exe[MAX_PATH], v[16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    netcops_init();                     /* network games with cops (independent of the far spawns) */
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
        { VA_SNAP_CALL, VA_SNAP }, { VA_BUS_STOP_CALL, VA_BUS_STOP }, { VA_SNAP_SEEN_CALL, VA_IN_ANY_BOUNDS },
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
    if (g_test_wanted && GetEnvironmentVariableA("GTA2_TEST_NETSTARS", v, sizeof v) && atoi(v) >= 1 && atoi(v) <= 6) g_net_stars = atoi(v);
    if (g_test_wanted) g_test_last_hp = -1;
    if (g_test_wanted && GetEnvironmentVariableA("GTA2_TEST_WANTED2", v, sizeof v)) g_test_wanted2 = atoi(v);
    if (g_test_wanted && GetEnvironmentVariableA("GTA2_TEST_WANTED_AT", v, sizeof v)) g_test_wanted_at = atoi(v);
    DWORD skip = 0;                     /* test mode only, GTA2_TEST_POLSKIP=<bits>: leave parts out (desync hunting) */
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_POLSKIP", v, sizeof v)) skip = (DWORD)atoi(v);
    if (!ok || !tick_add(police_tick, NULL)) { gl_log("police: not installed (unknown gta2.exe)"); return; }

    if (!(skip & 1)) {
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
    }

    BYTE jmp[5] = { 0xE9 };
    DWORD rel = (DWORD)(ULONG_PTR)on_screen - (VA_ON_SCREEN + 5);
    memcpy(jmp + 1, &rel, 4);
    if (!(skip & 2))     write_code(VA_ON_SCREEN, on_screen_start, jmp, 5, "on screen test");
    if (!(skip & 4)) {
    patch_call(VA_CREW_SPAWN, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "pursuit crew spawn");
    patch_call(VA_CREW_SPAWN_EMS, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "ambulance spawn");
    patch_call(VA_FIRE_SPAWN, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "fire engine spawn");
    patch_call(VA_CALL_COPCAR_1, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "cop car called by a cop");
    patch_call(VA_CALL_COPCAR_2, VA_SPAWN_ROAD_DIR, (void *)crew_spawn, "cop car called by a cop");
    patch_call(VA_GANG_CAR_1, VA_SPAWN_ROAD_DIR, (void *)gang_spawn, "gang car");
    patch_call(VA_GANG_CAR_2, VA_SPAWN_ROAD_DIR, (void *)gang_spawn, "gang car");
    }
    if (!(skip & 8)) {
    patch_call(VA_SNAP_CALL, VA_SNAP, (void *)snap_car, "chase snap");
    patch_call(VA_SNAP_SEEN_CALL, VA_IN_ANY_BOUNDS, (void *)snap_seen, "chase snap only unseen");
    }
    static const BYTE timer_mov[] = { 0x66, 0xC7, 0x41, 0x34, 0x64, 0x00 }, crews_mov[] = { 0xC6, 0x46, 0x71, 0x02 };
    DWORD old;
    if (!(skip & 8) && !memcmp((void *)(VA_SNAP_TIMER_IMM - 4), timer_mov, sizeof timer_mov) &&
        VirtualProtect((void *)VA_SNAP_TIMER_IMM, 2, PAGE_EXECUTE_READWRITE, &old))
        g_snap_imm = (WORD *)VA_SNAP_TIMER_IMM;
    if (!(skip & 16) && !memcmp((void *)(VA_CREWS_3_IMM - 3), crews_mov, sizeof crews_mov) && !memcmp((void *)(VA_CREWS_4_IMM - 3), crews_mov, sizeof crews_mov) &&
        VirtualProtect((void *)VA_CREWS_3_IMM, VA_CREWS_4_IMM - VA_CREWS_3_IMM + 1, PAGE_EXECUTE_READWRITE, &old)) {
        g_crews_imm[0] = (BYTE *)VA_CREWS_3_IMM;
        g_crews_imm[1] = (BYTE *)VA_CREWS_4_IMM;
    }
    if (!(skip & 32))     patch_call(VA_BUS_STOP_CALL, VA_BUS_STOP, (void *)bus_stop, "bus stop");
    static const DWORD aggro[] = VA_AGGRO_CALLS;
    if (!(skip & 64))     for (int i = 0; i < 4; i++) patch_call(aggro[i], VA_IN_VIEW, (void *)aggro_in_view, "police aggro view");
    if (!(skip & 128))     g_find_orig = (FindTarget_t)hook_entry(VA_FIND_TARGET, find_start, sizeof find_start, (void *)find_target, "police search range");

    if (!(skip & 256))     g_despawn_orig = (ThisVoid_t)hook_entry(VA_DESPAWN_MGR, despawn_start, sizeof despawn_start, (void *)despawn_mgr, "despawn margin");
    if (g_despawn_orig) {
        BYTE repl[5] = { 0xA1 };
        LONG *p = &g_seen_margin;
        memcpy(repl + 1, &p, 4);
        write_code(VA_SEEN_MARGIN, seen_load, repl, 5, "seen margin");
    }
    gl_log("police: far spawns on (pursuit crews %d+ blocks out, patrol cars / roadblocks %d, kept within %d)",
           COP_ROUTE_MARGIN, COP_TRAFFIC_OFFSET, COP_SEEN_MARGIN);
}
