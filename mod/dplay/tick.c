/* One shared per-tick hook for every part of the mod that must act at an exact game tick.
 *
 * gta2.exe 9.6f: the call at 0x461937 in ExecuteGame 0x461930 (call Game::ExecuteGame 0x45C3B0, ecx = game) runs
 * once per simulated tick on every machine, in single player and network games; fps.c calls ExecuteGame too, so
 * both main loops pass here. The call is patched once to tick_call; every registered "before" function runs right
 * before the tick (slots.c: player slot changes at an agreed tick), every "after" function right after it
 * (syncprobe.c: the desync detector). Callers run in registration order. */
#include "gta2online.h"
#include <string.h>

#define A_CALL_GAME_EXEC 0x461937      /* call Game::ExecuteGame in ExecuteGame 0x461930 */
#define A_GAME_EXEC      0x45C3B0      /* bool __thiscall Game::ExecuteGame(Game*) */
#define MAX_FN 16                      /* normal play registers 9 before-functions (0.4.29) */

typedef BYTE (__thiscall *GameExec_t)(void *);

static TickFn g_before[MAX_FN], g_after[MAX_FN];
static int g_nbefore, g_nafter;
static int g_state;                    /* 0 not tried, 1 installed, -1 unknown gta2.exe */

/* replaces `call Game::ExecuteGame` at 0x461937 (ecx = game) */
static BYTE __fastcall tick_call(void *game, void *edx)
{
    for (int i = 0; i < g_nbefore; i++) g_before[i]();
    BYTE r = ((GameExec_t)A_GAME_EXEC)(game);
    for (int i = 0; i < g_nafter; i++) g_after[i]();
    return r;
}

static BOOL install(void)
{
    if (g_state) return g_state > 0;
    BYTE *at = (BYTE *)A_CALL_GAME_EXEC;
    if (IsBadReadPtr(at, 5) || at[0] != 0xE8 || A_CALL_GAME_EXEC + 5 + *(LONG *)(at + 1) != A_GAME_EXEC) {
        g_state = -1;
        gl_log("tick: hook not installed (unknown gta2.exe)");
        return FALSE;
    }
    LONG rel = (LONG)((DWORD)(ULONG_PTR)tick_call - (A_CALL_GAME_EXEC + 5));
    DWORD old;
    VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    g_state = 1;
    return TRUE;
}

/* called while the DLL loads (before the game runs): no locking needed */
BOOL tick_add(TickFn before, TickFn after)
{
    if (!install()) return FALSE;
    if ((before && g_nbefore >= MAX_FN) || (after && g_nafter >= MAX_FN)) {
        gl_log("tick: no room for another tick function (MAX_FN %d)", MAX_FN);
        return FALSE;
    }
    if (before) g_before[g_nbefore++] = before;
    if (after) g_after[g_nafter++] = after;
    return TRUE;
}
