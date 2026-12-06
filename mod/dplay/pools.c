/* Larger sprite grid pools (gta2.exe 9.6f). Every sprite (car, ped, object, explosion) is entered in a map grid
 * so collisions and explosions find what is near: a column list (12-byte cells, pool at 0x5E6688, 6000) and in
 * every cell a list of sprites (8-byte nodes, pool at 0x5E6684, 4096). The pools are fixed free lists that the
 * game never checks: taking a node from an empty one reads through NULL (0x447352 for the sprite nodes). With the
 * kept wrecks and peds (persist.c), the wider simulation range and a chain of car explosions the user's game ran
 * out of sprite nodes (crash after a car bomb set off several other cars).
 *
 * Both pools are made POOL_SCALE times larger where the game builds them (SpriteGrid init 0x4471B0): the size
 * pushed for the allocation, the free list loop count and the end-of-list offset in their constructors
 * (0x4468C0, 0x4468F0, used only there). Same on every machine: lockstep-safe. A log line every minute in game
 * says how many are free. */
#include "gta2online.h"
#include <string.h>

#define POOL_SCALE 4
#define G_NODES    (*(BYTE *volatile *)0x5E6684)   /* 8-byte nodes: value, next (+4) */
#define G_CELLS    (*(BYTE *volatile *)0x5E6688)   /* 12-byte cells: ..., next (+8) */
#define NODES      4096
#define CELLS      6000

static const struct { DWORD at; DWORD orig; DWORD repl; } g_patch[] = {
    { 0x4471B7, 0x8004,  8 * NODES * POOL_SCALE + 4 },    /* push size: nodes */
    { 0x4468C5, 0xFFF,   NODES * POOL_SCALE - 1 },        /* mov ecx, count - 1 */
    { 0x4468DF, 0x8000,  8 * NODES * POOL_SCALE },        /* mov [eax + end], 0 */
    { 0x4471F8, 0x11944, 12 * CELLS * POOL_SCALE + 4 },   /* push size: cells */
    { 0x4468F5, 0x176F,  CELLS * POOL_SCALE - 1 },
    { 0x44690F, 0x11940, 12 * CELLS * POOL_SCALE },
};

static int free_count(BYTE *pool, int next_ofs, int max)
{
    int n = 0;
    for (BYTE *p = pool ? *(BYTE **)pool : NULL; p && n < max; p = *(BYTE **)(p + next_ofs)) n++;
    return n;
}

static void pools_tick(void)
{
    static DWORD n;
    static int low_nodes = 1 << 30, low_cells = 1 << 30;
    if (!G_NODES || !G_CELLS) return;
    if (n % 30 == 0) {   /* the lowest free counts, sampled once a second */
        int a = free_count(G_NODES, 4, NODES * POOL_SCALE), b = free_count(G_CELLS, 8, CELLS * POOL_SCALE);
        if (a < low_nodes) low_nodes = a;
        if (b < low_cells) low_cells = b;
    }
    if (++n % 1800 == 0) {
        gl_log("pools: sprite grid, fewest free in the last minute: nodes %d of %d, cells %d of %d",
               low_nodes, NODES * POOL_SCALE, low_cells, CELLS * POOL_SCALE);
        low_nodes = low_cells = 1 << 30;
    }
}

void pools_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    int n = (int)(sizeof g_patch / sizeof *g_patch);
    for (int i = 0; i < n; i++)
        if (*(DWORD *)(ULONG_PTR)g_patch[i].at != g_patch[i].orig) { gl_log("pools: unknown gta2.exe, sprite grid pools unchanged"); return; }
    for (int i = 0; i < n; i++) {
        DWORD old, *p = (DWORD *)(ULONG_PTR)g_patch[i].at;
        VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old);
        *p = g_patch[i].repl;
        VirtualProtect(p, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, 4);
    }
    tick_add(pools_tick, NULL);
    gl_log("pools: sprite grid pools x%d (nodes %d, cells %d)", POOL_SCALE, NODES * POOL_SCALE, CELLS * POOL_SCALE);
}
