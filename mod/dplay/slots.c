/* Dynamic player slots in network games (gta2.exe 9.6f): a player's ped and place come and go during the game.
 *
 * Every network game runs with 6 players (the map's 6-player variant, open slots fill the places nobody plays,
 * see session.c "open slots" and lobbyui.c). A place without a human has NO ped: it is "empty". The host decides
 * when a place becomes empty (at the start for every open slot, when a player leaves) or occupied again (when a
 * player joins the running game, session.c "drop-in") and announces it in-band as a slot event (tick, place,
 * occupied): put into the host's message stream before its own input for its current tick T and set for tick
 * T+2, so every machine has it before it can run that tick (lockstep: nobody passes tick T+1 without the host's
 * input for T). The drop-in recording carries the events at the same position, so a joiner catching up replays
 * them at the same ticks. Every machine applies them here, in the shared per-tick hook (tick.c) right before the
 * tick whose counter matches, in the order the host sent them: only game state, no timers, no local state, so
 * lockstep determinism holds (proven with the desync detector, syncprobe.c).
 *
 * GTA2 already has a stable "empty player": Player +0x8E in_use = 0 and +0x2C4 ped = NULL. Every per-tick player
 * loop and every Game player/camera iterator skips players not in use (Game::Update, controls, cameras, HUD score
 * list, arrows, SetInputs 0x4624E0, TagGame iteration). An in-use player must always have a ped.
 *
 * Empty place k at tick F (pl = Game->players[k]):
 *   TagGame fugitive pl -> NULL (the game mode tick picks a new one); weapons like Wasted 0x4A7AF5 does
 *   (ClearKFWeapon 0x4A5300, UnloadCarWeapons 0x4A5640, RemovePlayerWeapons 0x4A5690, ClearPowerUpsExceptJailCard
 *   0x4A5710); the player's own weapon objects (+0x718, 15, allocated unlinked by InitPlayerPed 0x4A5B40) back to
 *   the pool (WeaponManager [0x673948] deallocate 0x4D06E0), except the ones the ped's Deallocate frees itself
 *   (ped +0x170 / +0x174); Player::Disconnect 0x4A61C0 (ped and corpse become dummies, a driven car gets dummy
 *   control, in_use = 0); Ped::Deallocate 0x43E650 on ped and corpse (removed from the world after 2 ped ticks);
 *   ped, corpse, death and input fields cleared; TagGame "has quit" flag set (end screen: shown as quit).
 * Occupy place k at tick F:
 *   in_use = 1 (0x4A5170) with no ped, then SCRCMD_PLAYER_PED 0x477140 with the place's own PLAYER_PED command of
 *   the map script (captured while the script loads, see below): GetFirstPlayerWithoutPed 0x45BAB0 returns pl, a
 *   new ped at the place's start position, InitPlayerPed 0x4A5B40 (new weapons, camera mode 0, ped->player).
 *   Then what InitializePlayerState 0x4A81E0 does for a player besides lives and the sound object: state fields,
 *   score and frag values 0 (not the reset 0x4B7D50: it registers HUD digit textures again), both game cameras (+0x90, +0x208: 0x41F410(ped), 0x475B60, 0x41E410,
 *   0x41E010; cameras decide which cars and peds live, so this runs on every machine), HUD colour 0x4A66F0.
 *   The place's own frags (GameSession 0x5EC070 +0x448 row k, +0x490[k]), its TagGame time and quit flag reset.
 * A machine whose own player has no ped (a drop-in joiner while it catches up) shows another player: Game +0x38
 * (local player) and +0x1C (drawn player) point at an in-use player until its own place is occupied (display
 * only; IsUser is Player +0 and does not change).
 *
 * PLAYER_PED commands: the script interpreter calls 0x477140 at 0x481456 (push cmd; mov ecx, esi; call), once per
 * PLAYER_PED in index order while the map loads; the call is patched to remember each command for the player it
 * spawns. SCR_PLAYER_PED: +0x8 ped, +0xC/+0x10/+0x14 x, y, z (Fix16), +0x18 rotation, +0x1A remap.
 *
 * Joiner input replay: the call at 0x462778 (read local input 0x45FD10, the result goes to the own entry of the
 * input buffer and out as this machine's input) asks session.c for the place's recorded input while catching up,
 * so a place someone else played before is recomputed with that player's inputs.
 *
 * HUD arrows to the other players: GTA2 gives every other player an arrow once, when the HUD is set up at the
 * start of a network game (Hud::Init 0x4CAC30 -> CreatePlayerArrows 0x4CAAD0, not in tag games: ReleaseAllArrows
 * 0x4C8620, then per in-use non-user player AllocArrow 0x4CA8E0, SetTargetPlayer 0x4820A0 on the primary trace
 * (arrow +0x30: player +0x3C, target type 6 at +0x40) and the colour from the ped's remap 0x4C83D0). The arrow
 * targets the PLAYER, so it follows its ped across respawns. Its trace update (UpdateAimCoordinates) turns the
 * target to "nothing" for good once the player is not in use, and the arrow stays allocated (+0x2E). So a place
 * emptied after the start (open slots, a leaver) kept a dead arrow, and a place occupied later never got one:
 * the user saw no arrow to players who dropped in. The arrows are this machine's HUD only (every machine already
 * skips its own player there; nothing of the simulation reads them), so sync_player_arrows below sets them after
 * every slot event and every tick: an arrow for every other in-use player with a ped (a dead one is re-armed),
 * none for a place without a player (released as ReleaseAllArrows does, so leaves and rejoins never fill the
 * pool of 17: AllocArrow has no check for a full pool). The players are read from Game->players directly, not
 * through GTA2's iterator (it keeps its position in the Game object). */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

#define G_NETGAME     (*(volatile int *)0x673E2C)
#define G_GAME        (*(BYTE *volatile *)0x5EB4FC)
#define G_RNG         (*(BYTE *volatile *)0x5E8108)
#define G_WEAPONS     (*(void *volatile *)0x673948)
#define TAGGAME       ((BYTE *)0x665704)
#define SESSION       ((BYTE *)0x5EC070)
#define NETPLAY       ((BYTE *)0x674268)
#define NP_OWN_IDX    0x5D0
#define NP_FRAME      0x75C            /* + idx: next frame number byte of that player */
#define NP_COUNT      0x758
#define NP_PLAYERS    0x764
#define NPL_SIZE      0x2C
#define NPL_ID        0x10

#define GAME_PLAYERS  0x04
#define GAME_DRAW_PL  0x1C
#define GAME_NPLAYERS 0x23
#define GAME_LOCAL_PL 0x38
#define PL_INPUT      0x04
#define PL_WASTED     0x28
#define PL_AUX_DYING  0x29
#define PL_DEATH_CNT  0x2C             /* u16 */
#define PL_INDEX      0x2E
#define PL_IN_USE     0x8E
#define PL_CAM        0x90
#define PL_AUX_CAM    0x208
#define PL_PED        0x2C4
#define PL_AUX_PED    0x2C8
#define PL_AUX_CAM_ON 0x2D0
#define PL_SCORES     0x2D4
#define PL_WEAPONS    0x718
#define N_PED_WEAPONS 15
#define PED_WEAPON    0x170
#define PED_WEAPON2   0x174
#define CMD_PED       0x08

#define A_CALL_PLAYER_PED 0x481456
#define A_PLAYER_PED      0x477140
#define A_CALL_READ_INPUT 0x462778
#define A_READ_INPUT      0x45FD10
#define A_FIRST_NO_PED    0x45BAB0
#define A_SET_IN_USE      0x4A5170
#define A_CLEAR_KF        0x4A5300
#define A_UNLOAD_CAR_W    0x4A5640
#define A_REMOVE_W        0x4A5690
#define A_CLEAR_POWERUPS  0x4A5710
#define A_DISCONNECT      0x4A61C0
#define A_PED_DEALLOC     0x43E650
#define A_WEAPON_FREE     0x4D06E0
#define A_CAM_FOLLOW      0x41F410
#define A_CAM_SMOOTH      0x475B60
#define A_CAM_COMMIT      0x41E410
#define A_CAM_RESET       0x41E010
#define A_HUD_COLOUR      0x4A66F0
#define A_RESPAWN         0x4A6050       /* Player::RespawnPlayer: network game: next restart zone, round robin */
#define PED_POS           0x1AC          /* Fix16 x, y, z */
#define A_RESPAWN_PED     0x43E140       /* Ped::RespawnPed(zone) */
#define A_MAX_PLAYERS     0x45E730
#define A_CALL_MAX_ROWS   0x458B9E
#define A_CALL_MAX_DRAW   0x455CAE

typedef void (__thiscall *Fn0)(void *);
typedef void (__thiscall *Fn1)(void *, void *);
typedef void (__thiscall *FnB)(void *, int);
typedef void *(__thiscall *FnP)(void *);
typedef DWORD (__thiscall *FnD)(void *);

static int g_ok = -1;                  /* -1 not checked, 0 unknown exe or off, 1 on */
static CRITICAL_SECTION g_lock;

typedef struct { DWORD tick; BYTE idx, occupied; } SlotEv;
#define MAX_EV 256
static SlotEv g_ev[MAX_EV];
static int g_head, g_tail;             /* ring: g_head == g_tail empty */
static BYTE g_cmd[6][0x20];             /* copy of the PLAYER_PED command of each place, this game */
static BYTE g_have_cmd[6];
static BOOL g_redirect;                /* local view shows another player */
static DWORD g_in_last = 0xFFFFFFFF;   /* last frame whose input was read (joiner replay) */
static BYTE g_played[6];               /* place had a player (ped) at some tick of this game: end screen rows */
static DWORD g_played_tick;
static DWORD g_noticed[6];             /* tick + 1 of the last join/leave line shown per place (a tick run again shows none) */
static WCHAR g_who[6][16];              /* the name a place had while it was played: the "left" line names who left (a joiner's name
                                         * can come in before the place of the bot it replaces empties) */

static BOOL code_is(DWORD at, const char *bytes, int n)
{
    return !IsBadReadPtr((void *)at, n) && !memcmp((void *)at, bytes, n);
}

static BOOL call_to(DWORD at, DWORD target)
{
    return !IsBadReadPtr((void *)at, 5) && *(BYTE *)at == 0xE8 && at + 5 + *(LONG *)(at + 1) == target;
}

static void patch_call(DWORD at, void *fn)
{
    LONG rel = (LONG)((DWORD)(ULONG_PTR)fn - (at + 5));
    DWORD old;
    VirtualProtect((void *)at, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy((BYTE *)at + 1, &rel, 4);
    VirtualProtect((void *)at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, 5);
}

BOOL slots_on(void)
{
    if (g_ok < 0) {
        char v[4];
        BOOL off = GetEnvironmentVariableA("GTA2_DYNSLOTS", v, sizeof v) && v[0] == '0';
        g_ok = !off
            && call_to(A_CALL_PLAYER_PED, A_PLAYER_PED) && call_to(A_CALL_READ_INPUT, A_READ_INPUT)
            && code_is(A_PLAYER_PED, "\x8B\x0D\xFC\xB4\x5E\x00\x83\xEC\x10\x53\xE8", 11)         /* GetFirstPlayerWithoutPed */
            && code_is(0x477261, "\x57\x8B\xCB\xE8", 4)                                          /* InitPlayerPed(ped) */
            && code_is(A_DISCONNECT, "\x56\x8B\xF1\x8B\x8E\xC4\x02\x00\x00", 9)
            && code_is(A_SET_IN_USE, "\x8A\x44\x24\x04\x88\x81\x8E\x00\x00\x00", 10)
            && code_is(0x4A7AF3, "\x8B\xCD\xE8", 3) && call_to(0x4A7AF5, A_CLEAR_KF)             /* Wasted's weapon calls */
            && call_to(0x4A7B04, A_UNLOAD_CAR_W) && call_to(0x4A7B0B, A_REMOVE_W) && call_to(0x4A7B12, A_CLEAR_POWERUPS)
            && call_to(0x4A7B38, A_PED_DEALLOC) && call_to(0x43684F, A_WEAPON_FREE)
            && call_to(0x4A82AD, A_CAM_FOLLOW) && call_to(0x4A82B4, A_CAM_SMOOTH) && call_to(0x4A82BB, A_CAM_COMMIT)
            && call_to(0x4A82C2, A_CAM_RESET)
            && code_is(0x4A8339, "\xE9", 1) && 0x4A8339 + 5 + *(LONG *)0x4A833A == A_HUD_COLOUR
            && code_is(0x4626E2, "\xB9\x04\x57\x66\x00", 5);                                   /* TagGame 0x665704 */
        if (!g_ok) gl_log("slots: %s", off ? "off (GTA2_DYNSLOTS=0)" : "unknown gta2.exe, dynamic player slots off");
    }
    return g_ok == 1;
}

/* ---------------------------------------------------------------- game state helpers */

static BYTE *player(BYTE *game, int idx)
{
    if (!game || idx < 0 || idx >= 6 || idx >= game[GAME_NPLAYERS]) return NULL;
    return *(BYTE **)(game + GAME_PLAYERS + 4 * idx);
}

DWORD slots_now(void)
{
    BYTE *rng = G_RNG;
    return rng && !IsBadReadPtr(rng, 4) ? *(DWORD *)rng : 0;
}

/* host: GTA2's number (0..5) of a player id in the running network game, -1 if none */
int slots_index_of(DWORD id)
{
    DWORD n = *(DWORD *)(NETPLAY + NP_COUNT);
    if (n > 6) n = 6;
    for (DWORD i = 0; i < n; i++) {
        BYTE *p = NETPLAY + NP_PLAYERS + i * NPL_SIZE;
        if (*(DWORD *)p && *(DWORD *)(p + NPL_ID) == id) return (int)i;
    }
    return -1;
}

static void free_ped_weapons(BYTE *pl, BYTE *ped)
{
    void **w = (void **)(pl + PL_WEAPONS);
    void *keep1 = ped ? *(void **)(ped + PED_WEAPON) : NULL, *keep2 = ped ? *(void **)(ped + PED_WEAPON2) : NULL;
    for (int i = 0; i < N_PED_WEAPONS; i++) {
        if (w[i] && w[i] != keep1 && w[i] != keep2) ((Fn1)A_WEAPON_FREE)(G_WEAPONS, w[i]);
        w[i] = NULL;
    }
}

static void make_empty(BYTE *game, BYTE *pl, int idx)
{
    TAGGAME[0x20 + idx] = 1;                              /* end screen: shown as quit, not in the winner list */
    if (!pl[PL_IN_USE]) return;
    BYTE *ped = *(BYTE **)(pl + PL_PED), *aux = *(BYTE **)(pl + PL_AUX_PED);
    if (*(BYTE **)TAGGAME == pl) *(BYTE **)TAGGAME = NULL;   /* the game mode tick picks a new fugitive */
    if (ped) {
        ((Fn0)A_CLEAR_KF)(pl);
        ((Fn0)A_UNLOAD_CAR_W)(pl);
        ((Fn0)A_REMOVE_W)(pl);
        ((Fn0)A_CLEAR_POWERUPS)(pl);
        free_ped_weapons(pl, ped);
    }
    ((Fn0)A_DISCONNECT)(pl);                              /* ped/corpse dummies, in_use = 0 */
    /* both cameras stop following the ped (Camera +0x34 ped, +0x38: what 0x41F410(cam, NULL) clears): the sound
     * listener 0x417030 (sound engine 0x5D85A0, every ExecuteGame) reads the local player's camera's ped and its
     * sprite (+0x16C, then +0x50). After the ped is deallocated that sprite is gone: a drop-in joiner whose own
     * place was played and left before (it replays that leave while catching up) crashed at 0x416B83, 2026-12-06.
     * With no ped the listener uses the camera's own position, as for a place that never had a ped. Every machine
     * does this at the same tick, so lockstep is kept. */
    ((Fn1)A_CAM_FOLLOW)(pl + PL_CAM, NULL);
    ((Fn1)A_CAM_FOLLOW)(pl + PL_AUX_CAM, NULL);
    if (ped) ((Fn0)A_PED_DEALLOC)(ped);
    if (aux) ((Fn0)A_PED_DEALLOC)(aux);
    *(BYTE **)(pl + PL_PED) = NULL; *(BYTE **)(pl + PL_AUX_PED) = NULL;
    pl[PL_AUX_CAM_ON] = 0; pl[PL_WASTED] = 0; pl[PL_AUX_DYING] = 0; *(WORD *)(pl + PL_DEATH_CNT) = 0;
    *(DWORD *)(pl + PL_INPUT) = 0;
}

static BOOL test_join_near(void)
{
    static int on = -1;
    if (on < 0) {
        char v[4];
        on = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_JOINNEAR", v, sizeof v) && v[0] == '1';
        if (on) gl_log("slots: test: joiners spawn next to player 0");
    }
    return on == 1;
}

static BOOL respawn_ok(void)
{
    static int ok = -1;
    if (ok < 0) {
        char v[4];
        BOOL off = GetEnvironmentVariableA("GTA2_JOINSPAWN", v, sizeof v) && v[0] == '0';
        ok = !off && code_is(A_RESPAWN, "\x83\xEC\x08\x57\x8B\xF9\xB9\x04\x57\x66\x00", 11)
            && code_is(0x4A609A, "\x6A\x10\xE8", 3) && call_to(0x4A609C, 0x464DA0) && call_to(0x4A60A8, 0x43E140);
        gl_log("slots: joiners spawn %s", ok ? "at the next restart zone, like a respawn" : off ? "at their start point (GTA2_JOINSPAWN=0)" : "at their start point (unknown respawn code)");
    }
    return ok == 1;
}
static BOOL make_occupied(BYTE *game, BYTE *pl, int idx)
{
    if (pl[PL_IN_USE] && *(BYTE **)(pl + PL_PED)) return TRUE;   /* already has a ped */
    void *cmd = g_have_cmd[idx] ? g_cmd[idx] : NULL;
    if (!cmd) { gl_log("slots: no PLAYER_PED command for player %d, place stays empty", idx); return FALSE; }
    ((FnB)A_SET_IN_USE)(pl, 1);
    *(BYTE **)(pl + PL_PED) = NULL;
    if (((FnP)A_FIRST_NO_PED)(game) != pl) {                    /* every other in-use player has a ped */
        gl_log("slots: player %d is not the first player without a ped, place stays empty", idx);
        ((FnB)A_SET_IN_USE)(pl, 0);
        return FALSE;
    }
    const BYTE *c = cmd;
    gl_log("slots: player %d spawns at %ld,%ld,%ld rot %u remap %u", idx, *(const LONG *)(c + 0xC), *(const LONG *)(c + 0x10),
           *(const LONG *)(c + 0x14), *(const WORD *)(c + 0x18), c[0x1A]);
    ((Fn1)A_PLAYER_PED)(NULL, cmd);
    BYTE *ped = *(BYTE **)(pl + PL_PED);
    if (!ped) { gl_log("slots: no ped for player %d", idx); ((FnB)A_SET_IN_USE)(pl, 0); return FALSE; }
    /* Spawn like a respawn: the place's own start point is where the map puts that player at the START, often
     * a spot others have long left or are fighting at. Player::RespawnPlayer 0x4A6050 in a network game takes
     * the map's next restart zone (GetNextZoneOfTypeRoundRobin 0x464DA0, type 16: the round robin counter is
     * map state) and respawns the ped there with 50 ticks of invulnerability (Ped::RespawnPed 0x43E140), as a
     * player who died. Pure game state, at the same tick on every machine (and a joiner catching up), so lockstep
     * holds; it needs the lives counter above 0 (network games: as at the start), else the start point stays.
     * GTA2_JOINSPAWN=0: the start point, as before. */
    if (respawn_ok()) {
        BYTE *p0 = player(game, 0), *ped0 = p0 && p0 != pl && p0[PL_IN_USE] ? *(BYTE **)(p0 + PL_PED) : NULL;
        if (test_join_near() && ped0) {
            /* test only (GTA2_TEST=1, GTA2_TEST_JOINNEAR=1, the same on every machine): a one-block zone (type,
             * x, y, w, h) a few blocks east of player 0, so the players see each other (name labels on shots) */
            static BYTE zone[8];
            zone[0] = 16; zone[1] = (BYTE)((*(LONG *)(ped0 + PED_POS) >> 14) + 2 * idx); zone[2] = (BYTE)(*(LONG *)(ped0 + PED_POS + 4) >> 14);
            zone[3] = 1; zone[4] = 1;
            ((Fn1)A_RESPAWN_PED)(ped, zone);
        } else ((Fn0)A_RESPAWN)(pl);
        ped = *(BYTE **)(pl + PL_PED);
        if (!ped) { gl_log("slots: no ped for player %d after the respawn", idx); ((FnB)A_SET_IN_USE)(pl, 0); return FALSE; }
        gl_log("slots: player %d moved to a restart zone: %ld,%ld,%ld", idx, *(LONG *)(ped + PED_POS), *(LONG *)(ped + PED_POS + 4),
               *(LONG *)(ped + PED_POS + 8));
    }
    /* InitializePlayerState 0x4A81E0 without lives, multipliers and the sound object */
    *(DWORD *)(pl + 0x60) = 0; pl[PL_AUX_DYING] = 0; pl[PL_WASTED] = 0; pl[0x640] = 0;
    *(WORD *)(pl + 0x680) = 0; *(WORD *)(pl + 0x682) = 1000;
    /* score and frag counter values to 0 (PlayerScoreTracker +0 money, +0x38 frags, RollingDigitCounter +0 value);
     * not the reset 0x4B7D50: it registers the HUD digit textures again, which breaks GTA2's texture cache in a
     * running game (crash in the next draw) */
    *(LONG *)(pl + PL_SCORES) = 0; *(LONG *)(pl + PL_SCORES + 0x38) = 0;
    pl[0x64] = 0; *(WORD *)(pl + 0x18) = 0xFFFE;
    for (int c = 0; c < 2; c++) {
        BYTE *cam = pl + (c ? PL_AUX_CAM : PL_CAM);
        ((Fn1)A_CAM_FOLLOW)(cam, ped);
        ((Fn0)A_CAM_SMOOTH)(cam);
        ((Fn0)A_CAM_COMMIT)(cam);
        ((Fn0)A_CAM_RESET)(cam);
    }
    pl[PL_AUX_CAM_ON] = 0;
    *(DWORD *)(pl + PL_INPUT) = 0;
    ((Fn0)A_HUD_COLOUR)(pl);
    /* the place starts its own score afresh: its frags, tag time and quit flag */
    for (int v = 0; v < 6; v++) *(WORD *)(SESSION + 0x448 + idx * 12 + v * 2) = 0;
    *(WORD *)(SESSION + 0x490 + idx * 2) = 0;
    *(DWORD *)(TAGGAME + 4 + idx * 4) = 0;
    TAGGAME[0x20 + idx] = 0;
    netnames_refresh(idx);                                     /* its label: the joiner's name, not "Open slot" */
    return TRUE;
}

/* the local view follows an in-use player while this machine's own player has no ped (display only) */
static void local_view(BYTE *game)
{
    int own = (int)*(DWORD *)(NETPLAY + NP_OWN_IDX);
    BYTE *me = player(game, own);
    if (!me) return;
    BOOL mine_ok = me[PL_IN_USE] && *(BYTE **)(me + PL_PED);
    if (mine_ok) {
        if (g_redirect) {
            *(BYTE **)(game + GAME_LOCAL_PL) = me; *(BYTE **)(game + GAME_DRAW_PL) = me;
            g_redirect = FALSE;
            gl_log("slots: own player %d has a ped, view back on it", own);
        }
        return;
    }
    BYTE *cur = *(BYTE **)(game + GAME_LOCAL_PL);
    if (cur && cur != me && cur[PL_IN_USE] && *(BYTE **)(cur + PL_PED)) return;
    for (int i = 0; i < game[GAME_NPLAYERS] && i < 6; i++) {
        BYTE *p = player(game, i);
        if (p && p[PL_IN_USE] && *(BYTE **)(p + PL_PED)) {
            *(BYTE **)(game + GAME_LOCAL_PL) = p; *(BYTE **)(game + GAME_DRAW_PL) = p;
            if (!g_redirect) gl_log("slots: own player %d has no ped (yet), view on player %d", own, i);
            g_redirect = TRUE;
            return;
        }
    }
}

/* ---------------------------------------------------------------- HUD arrows to the other players (local) */

#define G_HUD           (*(BYTE *volatile *)0x672F40)
#define HUD_ARROWS      0x1F18
#define N_ARROWS        17
#define ARROW_SIZE      0x7C
#define ARROW_IN_USE    0x2E
#define ARROW_PRIMARY   0x30
#define ARROW_PLAYER    0x3C           /* primary trace + 0xC */
#define ARROW_TYPE      0x40           /* primary trace + 0x10 */
#define ARROW_TYPE2     0x64           /* secondary trace + 0x10 */
#define TARGET_PLAYER   6
#define SES_GAMEMODE    0x43B          /* GameSession byte, 3 = tag game */
#define A_ARROW_ALLOC   0x4CA8E0
#define A_ARROW_PLAYER  0x4820A0
#define A_ARROW_COLOUR  0x4C83D0
#define A_ARROW_CLEAR   0x476880

static int g_arrows_ok = -1;

static BOOL arrows_ok(void)
{
    if (g_arrows_ok < 0) {
        g_arrows_ok = code_is(0x4CAB14, "\x8B\xCB\xE8", 3) && call_to(0x4CAB16, A_ARROW_ALLOC)
            && code_is(0x4CAB1D, "\x56\x8D\x4F\x30\xE8", 5) && call_to(0x4CAB21, A_ARROW_PLAYER)
            && code_is(0x4CAB26, "\x8B\xB6\xC4\x02\x00\x00", 6) && call_to(0x4CAB33, A_ARROW_COLOUR)
            && code_is(0x4CAC52, "\x8D\x8E\x18\x1F\x00\x00", 6) && code_is(0x45B6A0, "\x8B\x0D\x40\x2F\x67\x00", 6)
            && code_is(0x4C862F, "\x8D\x4E\xD2\xE8", 4) && call_to(0x4C8632, A_ARROW_CLEAR)
            && code_is(0x4C5E74, "\x8A\x48\x2E", 3)                                   /* FindFreeArrow: +0x2E */
            && code_is(0x4820A4, "\xC7\x41\x10\x06\x00\x00\x00\x89\x41\x0C", 10)
            && code_is(0x45E700, "\x8A\x81\x3B\x04\x00\x00", 6);
        if (!g_arrows_ok) gl_log("slots: unknown HUD arrow code, arrows for players who drop in off");
    }
    return g_arrows_ok == 1;
}

/* this machine's HUD: an arrow for every other in-use player with a ped, none for an empty place */
static void sync_player_arrows(BYTE *game)
{
    BYTE *hud = G_HUD;
    if (!hud || IsBadReadPtr(hud, HUD_ARROWS + N_ARROWS * ARROW_SIZE) || !arrows_ok()) return;
    if (SESSION[SES_GAMEMODE] == 3) return;               /* tag game: the fugitive's arrow is TagGame's own */
    BYTE *mgr = hud + HUD_ARROWS;
    for (int i = 0; i < game[GAME_NPLAYERS] && i < 6; i++) {
        BYTE *pl = player(game, i);
        if (!pl) continue;
        BYTE *ped = *(BYTE **)(pl + PL_PED);
        BYTE *a = NULL, *free_one = NULL;
        for (int k = 0; k < N_ARROWS; k++) {
            BYTE *x = mgr + k * ARROW_SIZE;
            if (!x[ARROW_IN_USE]) { if (!free_one) free_one = x; continue; }
            if (*(BYTE **)(x + ARROW_PLAYER) == pl && (*(LONG *)(x + ARROW_TYPE) == TARGET_PLAYER || *(LONG *)(x + ARROW_TYPE) == 0)
                && *(LONG *)(x + ARROW_TYPE2) == 0) { a = x; break; }
        }
        BOOL other = !pl[0];                                 /* Player +0: this machine's user */
        if (other && pl[PL_IN_USE] && ped) {
            if (a && *(LONG *)(a + ARROW_TYPE) == TARGET_PLAYER) continue;
            if (!a) {
                if (!free_one) { gl_log("slots: player %d arrow: no free HUD arrow", i); continue; }
                a = ((FnP)A_ARROW_ALLOC)(mgr);
                if (!a) continue;
            }
            ((Fn1)A_ARROW_PLAYER)(a + ARROW_PRIMARY, pl);
            ((Fn1)A_ARROW_COLOUR)(a, ped);
            gl_log("slots: player %d arrow on (HUD arrow %d)", i, (int)((a - mgr) / ARROW_SIZE));
        } else if (a && (!other || !pl[PL_IN_USE])) {
            ((Fn0)A_ARROW_CLEAR)(a);
            a[ARROW_IN_USE] = 0;
            gl_log("slots: player %d arrow off (HUD arrow %d)", i, (int)((a - mgr) / ARROW_SIZE));
        }
    }
}

/* ---------------------------------------------------------------- events */

void slots_reset(void)
{
    if (!slots_on()) return;
    EnterCriticalSection(&g_lock);
    g_head = g_tail = 0;
    g_redirect = FALSE;
    g_in_last = 0xFFFFFFFF;
    /* g_played stays: the session closes before the end screen is shown; a new game starts at a lower tick */
    LeaveCriticalSection(&g_lock);
}

/* any thread: place idx becomes empty/occupied right before the tick with counter `tick` (host's order) */
void slots_event(DWORD tick, int idx, BOOL occupied)
{
    if (!slots_on() || idx < 0 || idx >= 6) return;
    EnterCriticalSection(&g_lock);
    int next = (g_tail + 1) % MAX_EV;
    if (next == g_head) gl_log("slots: event queue full, event lost (tick %lu player %d)", tick, idx);
    else { g_ev[g_tail] = (SlotEv){ tick, (BYTE)idx, (BYTE)(occupied != 0) }; g_tail = next; }
    LeaveCriticalSection(&g_lock);
}

/* "<name> joined the game" / "<name> left the game" as a chat notice, on this machine only (display: the chat
 * lines are not game state). Not while a drop-in joiner catches up (old history), not for this machine's own
 * place, and once per place and tick: a tick simulated again shows nothing twice. GTA2 itself never says it:
 * a leaver's player stays in the session (its place is played by a bot), so no "has left" message comes. */
static void notice(int idx, BOOL joined, DWORD tick)
{
    if (ses_catchup_progress() >= 0 || (DWORD)idx == *(DWORD *)(NETPLAY + NP_OWN_IDX)) return;
    if (tick < 50) return;                       /* the start of a game: open places emptied at tick 0 and bots taking
                                                  * their places (session.c ai_balance) are no news */
    if (g_noticed[idx] >= tick + 1) return;
    g_noticed[idx] = tick + 1;
    WCHAR name[16], s[64];
    if (!netnames_get(idx, name, 16)) wcscpy(name, L"A player");
    if (!joined && g_who[idx][0]) wcscpy(name, g_who[idx]);
    _snwprintf(s, 63, joined ? L"%ls joined the game" : L"%ls left the game", name);
    s[63] = 0;
    chat_notice(s);
}
/* tick.c: right before every tick */
static void before_tick(void)
{
    if (g_rb_predicting) return;                 /* rollback.c: slot changes happen in real ticks only */
    if (!G_NETGAME) return;
    BYTE *game = G_GAME;
    if (!game || IsBadReadPtr(game, 0x40)) return;
    DWORD now = slots_now();
    if (now < g_played_tick) { memset(g_played, 0, sizeof g_played); memset(g_noticed, 0, sizeof g_noticed); memset(g_who, 0, sizeof g_who); }   /* a new game */
    for (;;) {
        EnterCriticalSection(&g_lock);
        if (g_head == g_tail || g_ev[g_head].tick > now) { LeaveCriticalSection(&g_lock); break; }
        SlotEv e = g_ev[g_head];
        g_head = (g_head + 1) % MAX_EV;
        LeaveCriticalSection(&g_lock);
        BYTE *pl = player(game, e.idx);
        if (!pl) { gl_log("slots: tick %lu: no player %d", now, e.idx); continue; }
        BOOL ok = TRUE, had = pl[PL_IN_USE] && *(BYTE **)(pl + PL_PED);
        if (e.occupied) ok = make_occupied(game, pl, e.idx); else make_empty(game, pl, e.idx);
        if (e.occupied ? ok && !had : had) notice(e.idx, e.occupied, now);
        if (!e.occupied) g_who[e.idx][0] = 0;
        else if (!netnames_get(e.idx, g_who[e.idx], 16)) g_who[e.idx][0] = 0;
        gl_log("slots: tick %lu: player %d %s%s", now, e.idx, e.occupied ? (ok ? "joins (ped spawned)" : "join FAILED") : "is empty (no ped)",
               e.tick != now ? " (LATE: event was for an earlier tick)" : "");
    }
    local_view(game);
    sync_player_arrows(game);
    g_played_tick = now;
    for (int i = 0; i < game[GAME_NPLAYERS] && i < 6; i++) {
        BYTE *p = player(game, i);
        if (p && p[PL_IN_USE] && *(BYTE **)(p + PL_PED)) {
            g_played[i] = 1;
            if (!g_who[i][0] && !netnames_get(i, g_who[i], 16)) g_who[i][0] = 0;
        }
    }
}

/* replaces both calls of GameSession::GetMaxPlayers 0x45E730 in the network end screen (rows set up in
 * ChangeMenuPage at 0x458B9E, values drawn in DrawMultiplayerScores at 0x455CAE): the rows end after the last
 * place anybody played in this game. Places nobody ever played (open slots, emptied at tick 0) were listed as
 * "Open slot (QUITTER)" with 0 frags (the user). A place someone played and left keeps its row and "(QUITTER)".
 * An unplayed place between played ones keeps its row (the rows are by place number). Display only. */
static BYTE __fastcall end_players_hook(void *session, void *edx)
{
    BYTE n = ((BYTE (__thiscall *)(void *))A_MAX_PLAYERS)(session), last = 0;
    DWORD own = *(DWORD *)(NETPLAY + NP_OWN_IDX);
    for (int i = 0; i < 6; i++) if (g_played[i] || (DWORD)i == own) last = (BYTE)(i + 1);
    return last && last < n ? last : n;
}

/* ---------------------------------------------------------------- hooks */

/* replaces `call SCRCMD_PLAYER_PED` at 0x481456 (ecx = script thread, unused): remember the command per player */
static void __fastcall player_ped_hook(void *thread, void *edx, BYTE *cmd)
{
    BYTE *game = G_GAME;
    BYTE *pl = game ? ((FnP)A_FIRST_NO_PED)(game) : NULL;
    if (pl) {
        int idx = pl[PL_INDEX];
        if (idx < 6) {
            if (idx == 0) memset(g_have_cmd, 0, sizeof g_have_cmd);   /* a new map loads */
            memcpy(g_cmd[idx], cmd, sizeof g_cmd[idx]);   /* the script data may not stay */
            g_have_cmd[idx] = 1;
        }
    }
    ((Fn1)A_PLAYER_PED)(thread, cmd);
}

static void inlat_sample(DWORD v);

/* replaces `call read local input` at 0x462778 (ecx = 0x5ECAC8) in the network step */
static DWORD __fastcall read_input_hook(void *keys, void *edx)
{
    DWORD v = ((FnD)A_READ_INPUT)(keys);
    DWORD own = *(DWORD *)(NETPLAY + NP_OWN_IDX);
    if (own >= 6) return v;
    BYTE b = NETPLAY[NP_FRAME + own];                    /* number of the frame this input goes out with */
    DWORD f = g_in_last == 0xFFFFFFFF ? b : g_in_last + (BYTE)(b - (BYTE)g_in_last);
    g_in_last = f;
    DWORD rec;
    if (ses_replay_input(f, &rec)) return rec;           /* drop-in catch-up: the place's recorded input */
    inlat_sample(v);
    rb_local_input(v);
    if (ses_live_input(f, v, &rec)) return rec;          /* host-paced: what the host made of our input */
    return v;
}

/* ---- tests (GTA2_TEST=1 + GTA2_TEST_INPUTLAT=1): how long a change of the local buttons (low 12 bits) takes from
 * being read to being in the local player's input word right before ExecuteGame. One log line per change. */
static int g_inlat = -1;
static struct { DWORD v; LARGE_INTEGER t; } g_iq[64];
static int g_niq;
static DWORD g_iq_last = 0xFFFFFFFF, g_io_last = 0xFFFFFFFF;
static void inlat_sample(DWORD v)
{
    if (g_inlat < 0) { char e[4]; g_inlat = GetEnvironmentVariableA("GTA2_TEST", e, sizeof e) && e[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_INPUTLAT", e, sizeof e) && e[0] == '1'; }
    if (!g_inlat || (v & 0xFFF) == g_iq_last) return;
    g_iq_last = v & 0xFFF;
    if (g_niq == 64) { memmove(g_iq, g_iq + 1, 63 * sizeof *g_iq); g_niq--; }
    g_iq[g_niq].v = v & 0xFFF;
    QueryPerformanceCounter(&g_iq[g_niq].t);
    g_niq++;
}
void inlat_observe(void)
{
    BYTE *game = G_GAME, *pl = game && g_inlat > 0 ? *(BYTE **)(game + GAME_LOCAL_PL) : NULL;
    if (!pl) return;
    DWORD u = *(DWORD *)(pl + PL_INPUT) & 0xFFF;
    if (u == g_io_last) return;
    g_io_last = u;
    for (int i = 0; i < g_niq; i++) {
        if (g_iq[i].v != u) continue;
        LARGE_INTEGER now, fr;
        QueryPerformanceCounter(&now); QueryPerformanceFrequency(&fr);
        DWORD us = (DWORD)((now.QuadPart - g_iq[i].t.QuadPart) * 1000000 / fr.QuadPart);
        gl_log("inputlat: buttons %03lX read -> used %lu.%lu ms", (unsigned long)u, (unsigned long)(us / 1000), (unsigned long)(us % 1000 / 100));
        memmove(g_iq, g_iq + i + 1, (g_niq - i - 1) * sizeof *g_iq);
        g_niq -= i + 1;
        return;
    }
}

void slots_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) { g_ok = 0; return; }
    InitializeCriticalSection(&g_lock);
    if (!slots_on()) return;
    if (!tick_add(before_tick, NULL)) { g_ok = 0; return; }
    patch_call(A_CALL_PLAYER_PED, (void *)player_ped_hook);
    patch_call(A_CALL_READ_INPUT, (void *)read_input_hook);
    if (call_to(A_CALL_MAX_ROWS, A_MAX_PLAYERS) && call_to(A_CALL_MAX_DRAW, A_MAX_PLAYERS)) {
        patch_call(A_CALL_MAX_ROWS, (void *)end_players_hook);
        patch_call(A_CALL_MAX_DRAW, (void *)end_players_hook);
    } else gl_log("slots: unknown end screen code, unplayed places stay listed");
    gl_log("slots: dynamic player slots on (6 places, empty places without a ped)");
}

DWORD slots_last_frame(void) { return g_in_last; }
