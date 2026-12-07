/* "2027 gameplay" (gta2.exe 9.6f): GTA2 as you remember it, not as it was. A set of small changes to the
 * simulation, all on or all off, switched in GTA2 Manager (Video tab, "2027 gameplay", setting Gameplay2027).
 *
 * Driving: StabilizeVelocityAtSpeed (0x49EA70) damps a car on the ground every tick in its own frame: sideways
 * speed x 0.90 (Fix16 at 0x66AD94), forward x 0.97 (0x66ABC0; 0x66AE18 with a trailer), spin x 0.88 (0x66AF50).
 * The sideways damping is what makes the cars stop sliding at once ("on rails"); the spin damping kills every
 * slide out of a turn. The pushes of those constants (only the ones for sideways speed and spin in the moving-car
 * branch, at 0x49EAE7 and 0x49EB20) point to our own values instead: sideways x 0.94, spin x 0.91, so a car
 * slides and drifts a little longer and carries its momentum, still settling within about a second.
 * Crowds: the ped limits (zoom.c's simulation range: peds per screen and dummy peds) x 1.35, busier streets.
 * Weapons: the player's fire interval (Weapon +2, ticks) is set by immediates: pistol 20 (0x4CE18D) -> 13,
 * dual pistols 10 (0x4CE3E9) -> 7, shotgun 40 (0x4CDF41) -> 28. The other weapons and every AI interval stay.
 * Aim: only the SMG asks Ped::ComputeAimAngle (0x43E3A0: the closest threat or ped in a cone in front of the
 * player); pistol (call at 0x4CE0F5), dual pistols (0x4CE2E3) and shotgun (0x4CDDF2) shoot straight along
 * Ped::GetRotation (0x4361B0). Those calls go to aim_angle: a player on foot gets the SMG's aim, but only when it
 * is within AIM_MAX of where he faces (a gentle pull, never a snap to someone behind him); everyone else, and a
 * player in a car, keeps GetRotation. Single player only: network games keep the original aim (as the user wants:
 * no stronger aim assist online; G_NETGAME is the same on every machine, so lockstep stays exact).
 * Kept bribe: Ped::HandlePickupCollision (0x43E550) calls Player::CollectPowerUp (0x4A5780) with model - 228;
 * its cop bribe case (index 5, 0x4A5820) refuses the pickup when the ped's wanted points (Ped +0x20A) are 0, so
 * a bribe from the crusher belt rode past a player without stars and was lost. That call (0x43E60D) goes to
 * collect_powerup: a bribe at 0 wanted points is collected anyway and kept in the player's own power-up slot for
 * it (Player +0x6F4 u16 timers[17], index 5 = +0x6FE; set to 1). Nothing in the game counts that slot down
 * (Player power-up tick 0x4A59A0 only touches 6..11); the HUD (DrawPlayerStats 0x4C9C20 -> 0x4C9B40) draws the
 * bribe icon (sprite 141 + 5) for it, without a number. A second bribe while one is kept is refused (as the
 * original refuses a full slot). With a wanted level the bribe works as always. wanted_fade pays a kept bribe as
 * soon as that player has a star (600 points): wanted points 0 (Ped::ClearWantedPoints 0x420B80 does just that),
 * slot back to 0, the "cop bribe" pickup text for the local player. Death and busted clear the slots (the game's
 * own ClearPowerUps). All state is in the game's Player, so lockstep and rollback stay exact.
 *
 * When it is on, right before every game tick (tick.c), from game state only:
 * - single player: the setting, but never during demo / replay playback (input recorder 0x5ECAC8 +0x38: 1 playback, 3 attract demo):
 *   recorded games replay with the original rules;
 * - network games (lockstep): always on, on every machine (they all run the same mod version, which the join
 *   checks), so the simulation stays identical. GTA2_GAMEPLAY2027=0 turns it off everywhere (tests; every
 *   machine of a network test must use the same value). */
#include "gta2online.h"
#include <string.h>

#define G_NETGAME   (*(volatile int *)0x673E2C)
#define REC_REPLAY  (*(volatile int *)(0x5ECAC8 + 0x38))
#define FIX(f)      ((LONG)((f) * 16384.0 + 0.5))

/* push imm32 operand patches: original address -> our constant */
typedef struct { DWORD at; DWORD orig; LONG *mine; } PushPatch;
static LONG g_side = FIX(0.94), g_spin = FIX(0.91);
static PushPatch g_push[] = {
    { 0x49EAE8, 0x66AD94, &g_side },   /* sideways speed, car on the ground and moving */
    { 0x49EB21, 0x66AF50, &g_spin },   /* spin */
};
/* one-byte immediates */
typedef struct { DWORD at; BYTE orig, mine; } BytePatch;
static const BytePatch g_byte[] = {
    { 0x4CE18D, 20, 13 },              /* pistol fire interval */
    { 0x4CE3E9, 10, 7 },               /* dual pistols */
    { 0x4CDF41, 40, 28 },              /* shotgun */
};
/* rel32 operands of calls: original target -> ours */
typedef struct { DWORD at; DWORD orig; void *mine; } CallPatch;
typedef SHORT *(__thiscall *AngFn_t)(void *ped, SHORT *out);
static int g_test_aim;                 /* test mode: GTA2_TEST_AIM=<weapon kind + 1> given to player 0 at tick 150 */
#define VA_GETROTATION 0x4361B0
#define VA_AIMANGLE    0x43E3A0
#define PED_TYPE       0x238           /* 2 = player */
#define PED_CHAR       0x168           /* on foot */
#define AIM_MAX        80              /* 20 degrees */
static SHORT *__thiscall aim_angle(void *ped, SHORT *out)
{
    SHORT rot = *((AngFn_t)VA_GETROTATION)(ped, out);
    if (!G_NETGAME && *(int *)((BYTE *)ped + PED_TYPE) == 2 && *(void **)((BYTE *)ped + PED_CHAR)) {   /* single player only */
        SHORT a, aim = *((AngFn_t)VA_AIMANGLE)(ped, &a);
        int d = ((aim - rot) % 1440 + 1440 + 720) % 1440 - 720;
        if (g_test_aim) gl_log("gameplay test: aim: cone %d, facing %d, target %d, shot %d", *(SHORT *)0x5E5F18, rot, aim, d >= -AIM_MAX && d <= AIM_MAX ? aim : rot);
        if (d >= -AIM_MAX && d <= AIM_MAX) rot = aim;
    }
    *out = rot;
    return out;
}
#define VA_COLLECT     0x4A5780        /* bool __thiscall Player::CollectPowerUp(int power_up_idx) */
#define PL_ISUSER      0x00            /* Player +0: this is the local player */
#define PL_BRIBE_SLOT  (0x6F4 + 2 * 5) /* u16 power-up timer of the cop bribe */
#define PU_COP_BRIBE   5
#define PED_WANTED_PTS 0x20A
static int g_test_bribe = -1;          /* test mode: GTA2_TEST_BRIBE=<wanted points> (see bribe_test) */
typedef BYTE (__thiscall *Collect_t)(void *player, int idx);
static BYTE __thiscall collect_powerup(void *player, int idx)
{
    BYTE *pl = player, *ped = *(BYTE **)(pl + 0x2C4);
    BYTE got;
    if (idx == PU_COP_BRIBE && ped && *(SHORT *)(ped + PED_WANTED_PTS) == 0) {
        WORD *slot = (WORD *)(pl + PL_BRIBE_SLOT);
        got = *slot == 0;
        if (got) *slot = 1;
        if (got && !g_rb_predicting) gl_log("gameplay: cop bribe kept for later (no wanted level)");
    } else got = ((Collect_t)VA_COLLECT)(player, idx);
    return got;
}
static CallPatch g_call[] = {
    { 0x43E60E, VA_COLLECT, (void *)collect_powerup },  /* pickup collision -> Player::CollectPowerUp */
    { 0x4CE0F6, VA_GETROTATION, (void *)aim_angle },   /* pistol */
    { 0x4CE2E4, VA_GETROTATION, (void *)aim_angle },   /* dual pistols */
    { 0x4CDDF3, VA_GETROTATION, (void *)aim_angle },   /* shotgun */
};
#define NCALL (int)(sizeof g_call / sizeof *g_call)
#define NPUSH (int)(sizeof g_push / sizeof *g_push)
#define NBYTE (int)(sizeof g_byte / sizeof *g_byte)

static int g_ok RB_STATE;              /* ticks seen (first one logged); rollback state: test events at fixed ticks */
static BOOL g_setting, g_env_off, g_applied;
static int g_test_car_ang = 720;
static int g_test_car;               /* test mode: GTA2_TEST_CAR=<car model + 1> spawned next to player 0 at tick 200 */
static int g_test_car_all;           /* GTA2_TEST_CAR_ALL=1: next to every player */
static int g_test_wanted;               /* test mode: GTA2_TEST_FADE=<points> for player 0 at tick 150 */

static void write_mem(DWORD at, const void *src, size_t n)
{
    DWORD old;
    VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, src, n);
    VirtualProtect((void *)at, n, old, &old);
}

static void apply(BOOL on)
{
    if (on == g_applied) return;
    for (int i = 0; i < NPUSH; i++) {
        DWORD v = on ? (DWORD)g_push[i].mine : g_push[i].orig;
        write_mem(g_push[i].at, &v, 4);
    }
    for (int i = 0; i < NBYTE; i++) write_mem(g_byte[i].at, on ? &g_byte[i].mine : &g_byte[i].orig, 1);
    for (int i = 0; i < NCALL; i++) {
        DWORD v = (on ? (DWORD)g_call[i].mine : g_call[i].orig) - (g_call[i].at + 4);
        write_mem(g_call[i].at, &v, 4);
    }
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    g_applied = on;
    gl_log("gameplay: 2027 gameplay %s%s", on ? "on" : "off", G_NETGAME ? " (network game)" : "");
}

/* Wanted level that fades: GTA2 only lets 1 star go (900 ticks unseen, Police::UpdatePursuitTargets 0x4AA030);
 * from 2 stars on it stays until a respray, a bribe or death. Now one star goes after a calm spell that grows with
 * the level: 30 s per star (1 star 30 s, 2 stars 60 s, ... 5 stars 150 s, 6 stars 180 s). Calm means no police crew
 * chases the player (Police::IsBeingPursued 0x4A9590: crews and an active pursuit) and his wanted points did not
 * rise (a new crime restarts the count). Then the wanted points drop to just below that star's threshold (to 0 for
 * the last star) and the next, shorter count starts. Seconds are game ticks: 30 per second in single player, 25 in
 * network games (40 ms frames; G_NETGAME is the same on every machine, so lockstep stays exact). From game state
 * only, players in index order. The game's own 900-tick rule for the last star still runs as well. */
#define G_GAME        (*(BYTE *volatile *)0x5EB4FC)
#define G_POLICE      (*(BYTE *volatile *)0x66B7A0)
#define VA_PURSUED    0x4A9590         /* bool __thiscall Police::IsBeingPursued(Police*, Ped*), ret 4 */
#define GAME_PLAYERS  0x04
#define GAME_NPLAYERS 0x23
#define PL_IN_USE     0x8E
#define PL_PED        0x2C4
#define PED_WANTED    0x20A            /* s16 wanted points */
#define FADE_SECONDS  30               /* per star of the current level */
typedef BYTE (__thiscall *Pursued_t)(void *, void *);
static const SHORT g_star_at[7] = { 0, 600, 1600, 3000, 5000, 8000, 12000 };
static struct { void *ped; int ticks, pts; } g_fade[6] RB_STATE;

static void wanted_fade(void)
{
    BYTE *game = G_GAME, *police = G_POLICE;
    if (!game || !police) return;
    int np = game[GAME_NPLAYERS], per_s = G_NETGAME ? 25 : 30;
    for (int i = 0; i < np && i < 6; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
        if (ped != g_fade[i].ped) { g_fade[i].ped = ped; g_fade[i].ticks = 0; g_fade[i].pts = 0; }
        if (!ped) continue;
        if (*(WORD *)(pl + PL_BRIBE_SLOT) && *(SHORT *)(ped + PED_WANTED) >= g_star_at[1]) {   /* kept bribe pays */
            *(WORD *)(pl + PL_BRIBE_SLOT) = 0;
            *(SHORT *)(ped + PED_WANTED) = 0;
            g_fade[i].pts = 0;
            g_fade[i].ticks = 0;
            if (!g_rb_predicting) {
                gl_log("gameplay: player %d kept bribe paid", i);
                if (pl[PL_ISUSER] && *(BYTE **)0x672F40)      /* the pickup text, as HandlePickupCollision shows it */
                    ((void (__thiscall *)(void *, int))0x4C69F0)(*(BYTE **)0x672F40 + 0x27B8, (BYTE)(228 + PU_COP_BRIBE + 0x38));
            }
            continue;
        }
        int pts = *(SHORT *)(ped + PED_WANTED), stars = 0, rose = pts > g_fade[i].pts;
        g_fade[i].pts = pts;
        while (stars < 6 && pts >= g_star_at[stars + 1]) stars++;
        if (stars < 1 || rose || ((Pursued_t)VA_PURSUED)(police, ped)) { g_fade[i].ticks = 0; continue; }
        if (++g_fade[i].ticks < stars * FADE_SECONDS * per_s) continue;
        g_fade[i].ticks = 0;
        g_fade[i].pts = stars > 1 ? g_star_at[stars] - 1 : 0;
        *(SHORT *)(ped + PED_WANTED) = (SHORT)g_fade[i].pts;
        gl_log("gameplay: player %d calm for %d s: wanted level %d -> %d stars", i, stars * FADE_SECONDS, stars, stars - 1);
    }
}

/* Test (GTA2_TEST=1, GTA2_TEST_BRIBE=<wanted points>): for every player, at tick 200 and again at 320 the wanted
 * points are set to that value and a cop bribe (model 233) is put 2 blocks east of him (ObjectPool::NewPhysicsObj
 * 0x4852E0), the next tick he is teleported onto it; 90 ticks later the log tells whether it was collected, his
 * wanted points and his kept bribe. At tick 900 every player gets 700 wanted points (1 star), at 930 the log
 * tells whether a kept bribe paid. Same ticks on every machine of a network game. */
static void *g_test_obj[6] RB_STATE;
static void bribe_test(void)
{
    static const int at[2] = { 200, 320 };
    BYTE *game = G_GAME;
    if (!game) return;
    for (int i = 0; i < game[GAME_NPLAYERS] && i < 6; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
        if (!ped) continue;
        LONG *xyz = (LONG *)(ped + 0x1AC);
        for (int k = 0; k < 2; k++) {
            if (g_ok == at[k]) {
                *(SHORT *)(ped + PED_WANTED_PTS) = (SHORT)g_test_bribe;
                g_test_obj[i] = ((void *(__thiscall *)(void *, int, LONG, LONG, LONG, int))0x4852E0)(
                    *(void **)0x665788, 228 + PU_COP_BRIBE, xyz[0] + 0x8000, xyz[1], xyz[2], 0);
                if (!g_rb_predicting) gl_log("gameplay test: bribe %d for player %d at %ld,%ld: object %p, wanted points %d",
                                             k + 1, i, (xyz[0] + 0x8000) >> 14, xyz[1] >> 14, g_test_obj[i], g_test_bribe);
            } else if (g_ok == at[k] + 1 && g_test_obj[i]) {
                ((void (__fastcall *)(void *, void *, LONG, LONG))0x435C80)(ped, NULL, xyz[0] + 0x8000, xyz[1]);
            } else if (g_ok == at[k] + 90 && !g_rb_predicting) {
                BYTE *obj = g_test_obj[i];
                gl_log("gameplay test: bribe %d, player %d: %s; wanted points %d, kept bribe %d", k + 1, i,
                       !obj ? "not placed" : *(int *)(obj + 0x18) == 228 + PU_COP_BRIBE ? "NOT collected (still there)" : "collected",
                       *(SHORT *)(ped + PED_WANTED_PTS), *(WORD *)(pl + PL_BRIBE_SLOT));
            }
        }
        if (g_ok == 900) *(SHORT *)(ped + PED_WANTED_PTS) = 700;
        if (g_ok == 930 && !g_rb_predicting)
            gl_log("gameplay test: after a star at tick 900, player %d: wanted points %d, kept bribe %d", i,
                   *(SHORT *)(ped + PED_WANTED_PTS), *(WORD *)(pl + PL_BRIBE_SLOT));
    }
}

static void before_tick(void)
{
    int rec = REC_REPLAY;              /* 0 live, 1 playback, 2 not recording, 3 attract demo */
    BOOL on = !g_env_off && (G_NETGAME ? TRUE : (g_setting && rec != 1 && rec != 3));
    if (!g_ok++) gl_log("gameplay: first tick: network %d, recorder state %d", G_NETGAME, rec);
    apply(on);
    if (on && g_test_wanted && g_ok == 150 && G_GAME && *(BYTE **)(G_GAME + GAME_PLAYERS)) {   /* test: give player 0 stars */
        BYTE *ped = *(BYTE **)(*(BYTE **)(G_GAME + GAME_PLAYERS) + PL_PED);
        if (ped) *(SHORT *)(ped + PED_WANTED) = (SHORT)g_test_wanted;
    }
    if (g_test_aim && g_ok == 150 && G_GAME && *(BYTE **)(G_GAME + GAME_PLAYERS)) {
        BYTE *ped = *(BYTE **)(*(BYTE **)(G_GAME + GAME_PLAYERS) + PL_PED);
        typedef BYTE (__thiscall *Give_t)(void *, int, int);
        if (ped) gl_log("gameplay test: weapon %d given: %d", g_test_aim - 1, ((Give_t)0x43E4B0)(ped, g_test_aim - 1, 99));
    }
    for (int i = 0; g_test_car && g_ok == 200 && G_GAME && i < (g_test_car_all ? G_GAME[GAME_NPLAYERS] : 1) && i < 6; i++) {   /* test: a car next to player 0 (or all) */
        BYTE *pl = *(BYTE **)(G_GAME + GAME_PLAYERS + 4 * i);
        BYTE *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
        typedef void *(__thiscall *Spawn_t)(void *, int, int, int, int, int);
        if (ped) {
            void *car = ((Spawn_t)0x426E10)(*(void **)0x5E4CA4, *(int *)(ped + 0x1AC) + 0x6000, *(int *)(ped + 0x1B0),
                                            *(int *)(ped + 0x1B4), g_test_car_ang, g_test_car - 1);
            gl_log("gameplay test: car %d spawned next to player %d: %p", g_test_car - 1, i, car);
        }
    }
    if (g_test_bribe >= 0) bribe_test();
    if (on) wanted_fade();
    if (g_test_wanted && g_ok % 150 == 0 && G_GAME && *(BYTE **)(G_GAME + GAME_PLAYERS)) {
        BYTE *ped = *(BYTE **)(*(BYTE **)(G_GAME + GAME_PLAYERS) + PL_PED);
        if (ped) gl_log("gameplay test: tick %d, player 0 wanted points %d", g_ok, *(SHORT *)(ped + PED_WANTED));
    }
}

BOOL gameplay_active(void) { return g_applied; }

BOOL gameplay_wanted(void) { return portreg_get_own("Gameplay2027", 1) != 0; }

void gameplay_init(void)
{
    char exe[MAX_PATH], v[8];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    for (int i = 0; i < NPUSH; i++)
        if (*(DWORD *)g_push[i].at != g_push[i].orig || *(BYTE *)(g_push[i].at - 1) != 0x68) {
            gl_log("gameplay: unknown gta2.exe (push at %lx), 2027 gameplay off", g_push[i].at); return;
        }
    for (int i = 0; i < NCALL; i++)
        if (*(BYTE *)(g_call[i].at - 1) != 0xE8 || *(DWORD *)g_call[i].at + g_call[i].at + 4 != g_call[i].orig) {
            gl_log("gameplay: unknown gta2.exe (call at %lx), 2027 gameplay off", g_call[i].at); return;
        }
    for (int i = 0; i < NBYTE; i++)
        if (*(BYTE *)g_byte[i].at != g_byte[i].orig) {
            gl_log("gameplay: unknown gta2.exe (byte at %lx), 2027 gameplay off", g_byte[i].at); return;
        }
    g_env_off = GetEnvironmentVariableA("GTA2_GAMEPLAY2027", v, sizeof v) && v[0] == '0';
    g_setting = gameplay_wanted();
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_FADE", v, sizeof v))
        g_test_wanted = atoi(v);
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_BRIBE", v, sizeof v))
        g_test_bribe = atoi(v);
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_AIM", v, sizeof v))
        g_test_aim = atoi(v);
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_CAR", v, sizeof v))
        g_test_car = atoi(v);
    g_test_car_all = g_test_car && GetEnvironmentVariableA("GTA2_TEST_CAR_ALL", v, sizeof v) && v[0] == '1';
    if (g_test_car && GetEnvironmentVariableA("GTA2_TEST_CAR_ANG", v, sizeof v))   /* heading, 0..1439 (default 720) */
        g_test_car_ang = atoi(v);
    if (!tick_add(before_tick, NULL)) return;
    gl_log("gameplay: 2027 gameplay %s in single player%s", g_setting ? "on" : "off (original)",
           g_env_off ? "; off everywhere (GTA2_GAMEPLAY2027=0)" : "; always on in network games");
}
