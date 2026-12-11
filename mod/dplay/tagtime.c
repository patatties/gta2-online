/* Tag games without a time limit (gta2.exe 9.6f): the score of a tag game is the time each player was "it", counted
 * once a second by TagGame::ExecuteGamemodeTick (0x4821C0). The original counts it only while the network time limit
 * runs (0x6626E4, set at the start when the lobby's time limit is not 0, cleared when it is over): in a tag game
 * without a time limit everybody stayed at 0:00 the whole game, so the end screen (and the scoreboard) had no winner.
 * Idea from the reG2 project (it counts the "it" time without a limit too); this is our own code.
 *
 * The test `mov eax, [0x6626E4]; test eax, eax; je` at 0x482202 becomes `call time_counts; test eax, eax; je`:
 * the time counts while the limit runs (as before) or when the game has no time limit (GameSession 0x5EC070 +0x444,
 * the lobby's minutes, 0 = none). A game whose time is over still stops counting. Game state, so it is the same on
 * every machine: the version check makes everyone run this code, the drop-in joiner recomputes with it, and games
 * with a time limit count exactly as before. GTA2_TAGTIME=0 turns it off (A/B tests). */
#include "gta2online.h"
#include <string.h>

#define VA_TEST          0x482202
#define VA_LIMIT_ON      0x6626E4
#define VA_SESSION       0x5EC070
#define SES_TIME_LIMIT   0x444

static const BYTE k_orig[9] = { 0xA1, 0xE4, 0x26, 0x66, 0x00, 0x85, 0xC0, 0x74, 0x15 };

static int __cdecl counts(void)
{
    return *(volatile LONG *)VA_LIMIT_ON != 0 || *(volatile LONG *)(VA_SESSION + SES_TIME_LIMIT) == 0;
}

/* called from the middle of the function: ecx (the "it" player, used right after) and edx kept */
__attribute__((naked)) static void time_counts(void)
{
    __asm__ volatile ("pushl %%ecx\n\tpushl %%edx\n\tcall %P0\n\tpopl %%edx\n\tpopl %%ecx\n\tret" : : "i"(counts));
}

void tagtime_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_TAGTIME", v, sizeof v) && v[0] == '0') { gl_log("tag time: original (GTA2_TAGTIME=0)"); return; }
    BYTE *at = (BYTE *)VA_TEST;
    if (memcmp(at, k_orig, sizeof k_orig)) { gl_log("tag time: unknown gta2.exe, off"); return; }
    DWORD old;
    VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    at[0] = 0xE8;
    *(DWORD *)(at + 1) = (DWORD)(ULONG_PTR)time_counts - (VA_TEST + 5);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    gl_log("tag time: \"it\" time counts in tag games without a time limit too");
}
