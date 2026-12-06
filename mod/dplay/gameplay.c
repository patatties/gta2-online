/* "2027 gameplay" (gta2.exe 9.6f): GTA2 as you remember it, not as it was. A set of small changes to the
 * simulation, all on or all off, switched in GTA2 Manager (Video tab, "2027 gameplay", setting Gameplay2027).
 *
 * Driving: StabilizeVelocityAtSpeed (0x49EA70) damps a car on the ground every tick in its own frame: sideways
 * speed x 0.90 (Fix16 at 0x66AD94), forward x 0.97 (0x66ABC0; 0x66AE18 with a trailer), spin x 0.88 (0x66AF50).
 * The sideways damping is what makes the cars stop sliding at once ("on rails"); the spin damping kills every
 * slide out of a turn. The pushes of those constants (only the ones for sideways speed and spin in the moving-car
 * branch, at 0x49EAE7 and 0x49EB20) point to our own values instead: sideways x 0.94, spin x 0.91, so a car
 * slides and drifts a little longer and carries its momentum, still settling within about a second.
 * Weapons: the player's fire interval (Weapon +2, ticks) is set by immediates: pistol 20 (0x4CE18D) -> 13,
 * dual pistols 10 (0x4CE3E9) -> 7, shotgun 40 (0x4CDF41) -> 28. The other weapons and every AI interval stay.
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
#define NPUSH (int)(sizeof g_push / sizeof *g_push)
#define NBYTE (int)(sizeof g_byte / sizeof *g_byte)

static int g_ok;                       /* ticks seen (first one logged) */
static BOOL g_setting, g_env_off, g_applied;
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
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    g_applied = on;
    gl_log("gameplay: 2027 gameplay %s%s", on ? "on" : "off", G_NETGAME ? " (network game)" : "");
}

/* Wanted level that fades: GTA2 only lets 1 star go (900 ticks unseen, Police::UpdatePursuitTargets 0x4AA030);
 * from 2 stars on it stays until a respray, a bribe or death. Now, while no police crew chases a player
 * (Police::IsBeingPursued 0x4A9590: crews and an active pursuit), every FADE_TICKS one star goes (the wanted
 * points drop to just below that star's threshold); the last star goes the game's own way. From game state only,
 * players in index order. */
#define G_GAME        (*(BYTE *volatile *)0x5EB4FC)
#define G_POLICE      (*(BYTE *volatile *)0x66B7A0)
#define VA_PURSUED    0x4A9590         /* bool __thiscall Police::IsBeingPursued(Police*, Ped*), ret 4 */
#define GAME_PLAYERS  0x04
#define GAME_NPLAYERS 0x23
#define PL_IN_USE     0x8E
#define PL_PED        0x2C4
#define PED_WANTED    0x20A            /* s16 wanted points */
#define FADE_TICKS    600              /* 20 s at 30 ticks/s (24 s in network games) per star */
typedef BYTE (__thiscall *Pursued_t)(void *, void *);
static const SHORT g_star_at[7] = { 0, 600, 1600, 3000, 5000, 8000, 12000 };
static struct { void *ped; int ticks; } g_fade[6];

static void wanted_fade(void)
{
    BYTE *game = G_GAME, *police = G_POLICE;
    if (!game || !police) return;
    int np = game[GAME_NPLAYERS];
    for (int i = 0; i < np && i < 6; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
        if (ped != g_fade[i].ped) { g_fade[i].ped = ped; g_fade[i].ticks = 0; }
        if (!ped) continue;
        int pts = *(SHORT *)(ped + PED_WANTED), stars = 0;
        while (stars < 6 && pts >= g_star_at[stars + 1]) stars++;
        if (stars < 2 || ((Pursued_t)VA_PURSUED)(police, ped)) { g_fade[i].ticks = 0; continue; }
        if (++g_fade[i].ticks < FADE_TICKS) continue;
        g_fade[i].ticks = 0;
        *(SHORT *)(ped + PED_WANTED) = (SHORT)(g_star_at[stars] - 1);
        gl_log("gameplay: player %d out of sight: wanted level %d -> %d stars", i, stars, stars - 1);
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
    if (on) wanted_fade();
    if (g_test_wanted && g_ok % 150 == 0 && G_GAME && *(BYTE **)(G_GAME + GAME_PLAYERS)) {
        BYTE *ped = *(BYTE **)(*(BYTE **)(G_GAME + GAME_PLAYERS) + PL_PED);
        if (ped) gl_log("gameplay test: tick %d, player 0 wanted points %d", g_ok, *(SHORT *)(ped + PED_WANTED));
    }
}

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
    for (int i = 0; i < NBYTE; i++)
        if (*(BYTE *)g_byte[i].at != g_byte[i].orig) {
            gl_log("gameplay: unknown gta2.exe (byte at %lx), 2027 gameplay off", g_byte[i].at); return;
        }
    g_env_off = GetEnvironmentVariableA("GTA2_GAMEPLAY2027", v, sizeof v) && v[0] == '0';
    g_setting = gameplay_wanted();
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_FADE", v, sizeof v))
        g_test_wanted = atoi(v);
    if (!tick_add(before_tick, NULL)) return;
    gl_log("gameplay: 2027 gameplay %s in single player%s", g_setting ? "on" : "off (original)",
           g_env_off ? "; off everywhere (GTA2_GAMEPLAY2027=0)" : "; always on in network games");
}
