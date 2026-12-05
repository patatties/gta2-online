/* Lockstep desync detector (tests only): GTA2_SYNCPROBE=1 (every 100 game ticks) or =<n> (every n ticks).
 * Without the variable nothing is patched and nothing runs.
 *
 * GTA2 network games are pure input lockstep: every machine simulates the same game from the same inputs.
 * In a network game this logs, every n ticks of the game's own tick counter, one line per machine:
 *   sync: frame <tick> rng <CRT rand state> rnd <last per-tick draw> players <i:idx@x,y,z | i:none ...>
 *         cars <n> peds <n> hash <FNV-1a over all of it plus every car's and ped's position>
 * mod/test/synccheck.ps1 matches the lines of two or more processes by frame and reports the first difference.
 *
 * gta2.exe 9.6f (evidence in the comments; names from the gta2_re decompilation):
 *   - the call at 0x461937 in ExecuteGame 0x461930 (call Game::ExecuteGame 0x45C3B0, ecx = game) runs once per
 *     simulated tick on every machine, in single player and network games; fps.c calls ExecuteGame too, so
 *     both main loops pass here. The probe wraps that call and looks at the state right after the tick.
 *   - tick counter: gpRng [0x5E8108] -> +0 (rng::AdvanceCycle 0x44AA30: inc [esi]; [esi+4] = rand();
 *     called once per Game::Update 0x45C1F0 at 0x45C357). Zeroed by its constructor 0x45A960.
 *   - RNG: the game uses the static CRT rand() 0x4D71F7: holdrand at 0x595410 (imul 0x343FD, add 0x269EC3).
 *   - game object [0x5EB4FC]: players at +4 (Player*[6]), player count byte at +0x23 (Game::Update loop).
 *     Player: +0x2E index (getter 0x4219D0), +0x8E in use, +0x2C4 ped. Ped: +0x1AC/+0x1B0/+0x1B4 x, y, z
 *     (Fix16 getters 0x403A00, 0x403A10, 0x416B50), +0x160 next ped (PedPool::UpdatePool 0x445960).
 *   - ped pool [0x5E5BBC]: +4 first active ped. Car pool [0x5E4CA0]: +4 first active car (CarPool update
 *     0x42A2D0), Car +0x4C next, +0x50 sprite; Sprite +0x00 rotation, +0x14/+0x18/+0x1C x, y, z.
 *
 * GTA2_SYNCPROBE_NUDGE=<tick> (test of the detector): once at that tick this machine's rand state changes,
 * so its game drifts away from the others. */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

void syncprobe_init(void);

#define A_CALL_GAME_EXEC 0x461937      /* call Game::ExecuteGame in ExecuteGame 0x461930 */
#define A_GAME_EXEC      0x45C3B0      /* bool __thiscall Game::ExecuteGame(Game*) */
#define A_ADVANCE_CYCLE  0x44AA30
#define A_RAND           0x4D71F7

#define G_NETGAME   (*(volatile int *)0x673E2C)
#define G_GAME      (*(BYTE *volatile *)0x5EB4FC)
#define G_RNG       (*(BYTE *volatile *)0x5E8108)
#define G_HOLDRAND  (*(volatile DWORD *)0x595410)
#define G_PEDPOOL   (*(BYTE *volatile *)0x5E5BBC)
#define G_CARPOOL   (*(BYTE *volatile *)0x5E4CA0)

#define GAME_PLAYERS   0x04
#define GAME_NPLAYERS  0x23
#define PL_INDEX       0x2E
#define PL_IN_USE      0x8E
#define PL_PED         0x2C4
#define PED_POS        0x1AC
#define PED_NEXT       0x160
#define POOL_FIRST     0x04
#define CAR_NEXT       0x4C
#define CAR_SPRITE     0x50
#define SPR_ROT        0x00
#define SPR_POS        0x14
#define LIST_MAX       4000            /* far more than either pool holds */

typedef BYTE (__thiscall *GameExec_t)(void *);

static DWORD g_every = 100;
static DWORD g_last = 0xFFFFFFFF;      /* tick logged last */
static DWORD g_nudge;                  /* 0 = none */

static DWORD fnv(DWORD h, const void *p, int n)
{
    const BYTE *b = p;
    for (int i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static BOOL readable(const void *p, int n)
{
    return p && !IsBadReadPtr(p, n);
}

static void probe(void)
{
    BYTE *game = G_GAME, *rng = G_RNG;
    if (!readable(game, 0x40) || !readable(rng, 8)) return;
    DWORD tick = *(DWORD *)rng;
    if (g_nudge && tick == g_nudge) {
        G_HOLDRAND ^= 0x1234;
        gl_log("sync: nudge at frame %lu: rand state changed on this machine (test)", tick);
        g_nudge = 0;
    }
    if (tick == g_last || tick % g_every) return;
    g_last = tick;

    DWORD hold = G_HOLDRAND, rnd = *(DWORD *)(rng + 4);
    DWORD h = 2166136261u;
    h = fnv(h, &tick, 4); h = fnv(h, &hold, 4); h = fnv(h, &rnd, 4);

    char line[1024];
    int n = snprintf(line, sizeof line, "sync: frame %lu rng %08lX rnd %lu players", tick, hold, rnd);
    int np = game[GAME_NPLAYERS];
    if (np > 6) np = 6;
    for (int i = 0; i < np; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        BYTE *ped = readable(pl, PL_PED + 4) && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
        if (readable(ped, PED_POS + 12)) {
            LONG *pos = (LONG *)(ped + PED_POS);
            n += snprintf(line + n, sizeof line - n, " %d:%u@%ld,%ld,%ld", i, (unsigned)pl[PL_INDEX], pos[0], pos[1], pos[2]);
            h = fnv(h, &i, 4); h = fnv(h, pos, 12);
        } else {
            n += snprintf(line + n, sizeof line - n, " %d:none", i);
            h = fnv(h, &i, 4);
        }
        if (n >= (int)sizeof line - 64) break;
    }

    int cars = 0, peds = 0;
    BYTE *pool = G_CARPOOL;
    BYTE *c = readable(pool, 8) ? *(BYTE **)(pool + POOL_FIRST) : NULL;
    for (; readable(c, CAR_SPRITE + 4) && cars < LIST_MAX; c = *(BYTE **)(c + CAR_NEXT)) {
        cars++;
        BYTE *spr = *(BYTE **)(c + CAR_SPRITE);
        if (readable(spr, SPR_POS + 12)) { h = fnv(h, spr + SPR_POS, 12); h = fnv(h, spr + SPR_ROT, 2); }
    }
    pool = G_PEDPOOL;
    BYTE *p = readable(pool, 8) ? *(BYTE **)(pool + POOL_FIRST) : NULL;
    for (; readable(p, PED_NEXT + 4) && peds < LIST_MAX; p = *(BYTE **)(p + PED_NEXT)) {
        peds++;
        h = fnv(h, p + PED_POS, 12);
    }
    h = fnv(h, &cars, 4); h = fnv(h, &peds, 4);
    snprintf(line + n, sizeof line - n, " cars %d peds %d hash %08lX", cars, peds, h);
    gl_log("%s", line);
}

/* replaces `call Game::ExecuteGame` at 0x461937 (ecx = game) */
static BYTE __fastcall game_exec_hook(void *game, void *edx)
{
    BYTE r = ((GameExec_t)A_GAME_EXEC)(game);
    if (G_NETGAME) probe();
    return r;
}

void syncprobe_init(void)
{
    char v[32], exe[MAX_PATH];
    if (!GetEnvironmentVariableA("GTA2_SYNCPROBE", v, sizeof v) || !v[0] || v[0] == '0') return;
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    long every = atol(v);
    if (every > 1) g_every = (DWORD)every;
    if (GetEnvironmentVariableA("GTA2_SYNCPROBE_NUDGE", v, sizeof v)) g_nudge = (DWORD)atol(v);

    /* the code the probe relies on must be the one expected */
    static const BYTE advance[] = { 0x56, 0x8B, 0xF1, 0xB9, 0x64, 0x37, 0x66, 0x00, 0xFF, 0x06, 0xE8 };   /* inc [esi]; call rand */
    static const BYTE rnd[] = { 0xA1, 0x10, 0x54, 0x59, 0x00, 0x69, 0xC0, 0xFD, 0x43, 0x03, 0x00 };       /* mov eax,[holdrand]; imul */
    static const BYTE upd_call[] = { 0x8B, 0x0D, 0x08, 0x81, 0x5E, 0x00, 0xE8 };                           /* 0x45C351: mov ecx,[gpRng]; call */
    BYTE *at = (BYTE *)A_CALL_GAME_EXEC;
    if (memcmp((void *)A_ADVANCE_CYCLE, advance, sizeof advance) || memcmp((void *)A_RAND, rnd, sizeof rnd) ||
        memcmp((void *)0x45C351, upd_call, sizeof upd_call) ||
        at[0] != 0xE8 || A_CALL_GAME_EXEC + 5 + *(LONG *)(at + 1) != A_GAME_EXEC) {
        gl_log("sync: probe not installed (unknown gta2.exe)");
        return;
    }
    LONG rel = (LONG)((DWORD)(ULONG_PTR)game_exec_hook - (A_CALL_GAME_EXEC + 5));
    DWORD old;
    VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    gl_log("sync: probe on, every %lu ticks%s", g_every, g_nudge ? " (nudge set)" : "");
}
