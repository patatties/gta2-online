/* Larger sprite grid pools (gta2.exe 9.6f). Every sprite (car, ped, object, explosion) is entered in a map grid
 * so collisions and explosions find what is near: a column list (12-byte cells, pool at 0x5E6688, 6000) and in
 * every cell a list of sprites (8-byte nodes, pool at 0x5E6684, 4096). The pools are fixed free lists that the
 * game never checks: taking a node from an empty one reads through NULL (0x447352 for the sprite nodes). With the
 * kept wrecks and peds (persist.c), the wider simulation range and a chain of car explosions the user's game ran
 * out of sprite nodes (crash after a car bomb set off several other cars).
 *
 * Both pools are made POOL_SCALE times larger where the game builds them (SpriteGrid init 0x4471B0): the size
 * pushed for the allocation, the free list loop count and the end-of-list offset in their constructors
 * (0x4468C0, 0x4468F0, used only there). Same on every machine: lockstep-safe.
 *
 * Monitor: every pool of this kind in gta2.exe (found by the unchecked pop "mov r,[ecx]; mov x,[r+next];
 * mov [ecx],x") is sampled once a second, read only, and a log line every minute gives per pool the fewest free
 * places and the most seen. Stress test (3440x1440 shape, zoom 2, 6 stars, rockets into traffic, 5 minutes):
 * only the peds (200) came close, 15 free (persist.c and zoom.c keep room for them); grid nodes 13.4k of 16k
 * free, sprites 3.4k of 5k, cars 177 of 306, the rest well clear. */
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

/* The shared Ped_List node pool (block pointer 0x5E5FBC): 99 nodes of 8 bytes (a Ped pointer and the next node),
 * built on first use by the constructor at 0x4355E0 out of the block allocated by the operator new call at
 * 0x441783 (object size 0x324 = 8 + 99 * 8 + 4). Every Ped_List (e.g. the path list Ped_List::
 * AddPedToBackIfMissing 0x445F30 adds a ped to when it starts finding a path) takes its nodes from it, and the
 * pool's pop 0x445EF0 does not check for an empty list: at six stars all army soldiers on foot hunt the player at
 * once (police.c army_hunt), more than 99 peds want a path node at the same time and the pop reads through NULL
 * (FAULT at 0x445EF2, AddPedToBackIfMissing, from the ped state machine). PEDLIST_SCALE times larger: 396 nodes.
 * Same on every machine: lockstep-safe. */
#define PEDLIST_SCALE 4
#define PEDLIST_NODES 99
static const struct { DWORD at; DWORD orig; DWORD repl; } g_patch_pedlist[] = {
    { 0x44177F, 0x00000324, 8 + PEDLIST_NODES * PEDLIST_SCALE * 8 + 4 },   /* pushl size at 0x44177E */
    { 0x4355E5, 0x00000063, PEDLIST_NODES * PEDLIST_SCALE },               /* mov $0x63, %ecx at 0x4355E4 */
    { 0x4355FF, 0x00000320, 8 + PEDLIST_NODES * PEDLIST_SCALE * 8 },       /* movl $0, 0x320(%eax) at 0x4355FD */
};


/* every fixed free-list pool whose pop the game never checks (found by the pop pattern "mov r,[ecx];
   mov x,[r+next]; mov [ecx],x"): the global holding the pool, the offset of an element's next pointer */
static const struct { const char *name; DWORD global; int next; DWORD size; } g_mon[] = {
    { "grid nodes", 0x5E6684, 0x04, 8 * NODES * POOL_SCALE + 4 }, { "grid cells", 0x5E6688, 0x08, 12 * CELLS * POOL_SCALE + 4 },
    { "peds", 0x5E5BBC, 0x160, 0x203AC }, { "ped objects", 0x66A3B4, 0x78, 0x11944 },
    { "cars", 0x5E4CA0, 0x4C, 0xE0C4 },   { "car 508c", 0x5E508C, 0x0C, 0x8F74 }, { "car ab7c", 0x66AB7C, 0x0C, 0xD264 },
    { "sprites", 0x66FF1C, 0x0C, 0x49B28 }, { "ff20", 0x66FF20, 0x2C, 0x5D598 }, { "6702bc", 0x6702BC, 0x04, 0x1C24 },
    { "669e70", 0x669E70, 0x3C, 0x947C }, { "665784", 0x665784, 0x00, 0x29178 }, { "665780", 0x665780, 0x08, 0x5A40 },
    { "66577c", 0x66577C, 0x00, 0x226C }, { "673944", 0x673944, 0x18, 0x2FDC }, { "5e580c", 0x5E580C, 0x04, 0x324 },
    { "5e580c", 0x5E580C, 0x04, 0x324 },  { "5e5fbc", 0x5E5FBC, 0x04, 8 + 99 * 4 * 8 + 4 },  { "5e9374", 0x5E9374, 0x0C, 0x2C4 },  { "5d7e58", 0x5D7E58, 0x04, 0xA4 },
};
#define MON (int)(sizeof g_mon / sizeof *g_mon)

/* the free list of a pool whose nodes all lie in its own block [pool, pool + size); -1 if one does not */
static int free_count_in(BYTE *pool, int next_ofs, DWORD size)
{
    int n = 0;
    BYTE *end = pool + size;
    for (BYTE *p = *(BYTE **)pool; p; p = *(BYTE **)(p + next_ofs)) {
        if (p < pool || p + next_ofs + 4 > end || ++n > 200000) return -1;
    }
    return n;
}

static void pools_tick(void)
{
    if (g_rb_predicting) return;                 /* monitor of real ticks only */
    static DWORD n;
    static int low[MON], high[MON], init;
    if (!init) { for (int i = 0; i < MON; i++) low[i] = 1 << 30; init = 1; }
    if (n % 30 == 0)   /* free counts, sampled once a second: the fewest and the most (about the size) */
        for (int i = 0; i < MON; i++) {
            BYTE *pool = *(BYTE **)(ULONG_PTR)g_mon[i].global;
            if (!pool) continue;
            int f = free_count_in(pool, g_mon[i].next, g_mon[i].size);
            if (f < 0) continue;   /* a node outside the pool's own block: not a pool of this shape */
            if (f < low[i]) low[i] = f;
            if (f > high[i]) high[i] = f;
        }
    if (++n % 1800 == 0) {
        char line[1024];
        int k = 0;
        for (int i = 0; i < MON && k < (int)sizeof line - 48; i++)
            if (low[i] != 1 << 30) k += wsprintfA(line + k, "%s%s %d/%d", k ? ", " : "", g_mon[i].name, low[i], high[i]);
        line[k] = 0;
        gl_log("pools: fewest free in the last minute / most free seen: %s", line);
        for (int i = 0; i < MON; i++) low[i] = 1 << 30;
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
    int n2 = (int)(sizeof g_patch_pedlist / sizeof *g_patch_pedlist), ok2 = 1;
    for (int i = 0; i < n2; i++) if (*(DWORD *)(ULONG_PTR)g_patch_pedlist[i].at != g_patch_pedlist[i].orig) ok2 = 0;
    if (ok2) {
        for (int i = 0; i < n2; i++) {
            DWORD old, *p = (DWORD *)(ULONG_PTR)g_patch_pedlist[i].at;
            VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old);
            *p = g_patch_pedlist[i].repl;
            VirtualProtect(p, 4, old, &old);
            FlushInstructionCache(GetCurrentProcess(), p, 4);
        }
    } else gl_log("pools: unknown gta2.exe, ped list pool unchanged");
    tick_add(pools_tick, NULL);
    gl_log("pools: sprite grid pools x%d (nodes %d, cells %d), ped list pool x%d (%d nodes)", POOL_SCALE, NODES * POOL_SCALE, CELLS * POOL_SCALE, PEDLIST_SCALE, PEDLIST_NODES * PEDLIST_SCALE);
}
