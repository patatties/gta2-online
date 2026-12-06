/* Rollback / prediction for network games (GTA2_ROLLBACK, work in progress, off by default).
 *
 * The game stays GTA2's own deterministic lockstep (host-paced, session.c): every machine computes the same
 * "confirmed" ticks. This file can save the whole game state between two ticks, run extra "predicted" ticks
 * on top of it (to draw the local player's input before the host has confirmed it) and put the saved state back
 * exactly, so the confirmed simulation never notices.
 *
 * Game state = memory gta2.exe owns and nothing else:
 *   - gta2.exe's .data/.bss (0x57C000..0x677000);
 *   - every heap gta2.exe creates (its CRT heap: HeapCreate called from gta2.exe's import table) - all its
 *     regions as HeapWalk lists them, large blocks included;
 *   - every VirtualAlloc reservation made from gta2.exe's import table (the CRT's small-block heap, game pools);
 *   - our own per-tick state that changes the simulation: variables marked RB_STATE (section .rbstate).
 * Memory of other modules (DirectDraw/dgVoodoo, the sound library, Steam, our network code) is never saved or
 * put back. Measured 2026-12-07 (LAN test, Downtown): one ExecuteGame writes 0.7-1.0 MB (36-63 KB really change);
 * the draws between two ticks write 1.7-2.9 MB more, mostly outside gta2's own memory.
 *
 * During predicted ticks g_rb_predicting is set: tick hooks with their own bookkeeping (slots.c slot events,
 * syncprobe.c) do nothing, network sends are dropped, sound calls of gta2.exe into mss32 are not made.
 *
 * GTA2_RB_PROOF=<k> (tests): every tick, on every machine, k ticks are run with made-up inputs and then undone
 * before the real tick; the desync detector (-Sync) proves the undo is exact. */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

#define DATA_START 0x57C000
#define DATA_END   0x677000
#define MAX_RANGES 4096
#define MAX_OWNED  1024

volatile int g_rb_predicting;

static int g_on = -1;                       /* rollback wanted (GTA2_ROLLBACK / proof mode) */
static int g_proof;                         /* GTA2_RB_PROOF=<k> */
static int g_proof_client_only;             /* GTA2_RB_PROOF_CLIENT=1: only clients run the made-up ticks (mixed test) */
static CRITICAL_SECTION g_lock;

/* ---- what gta2.exe allocates */
static HANDLE g_heaps[16]; static int g_nheaps;
static BYTE *g_owned[MAX_OWNED]; static int g_nowned;     /* allocation bases of gta2.exe's VirtualAlloc calls */
static volatile LONG g_alloc_changes;

static HANDLE (WINAPI *real_HeapCreate)(DWORD, SIZE_T, SIZE_T);
static BOOL (WINAPI *real_HeapDestroy)(HANDLE);
static LPVOID (WINAPI *real_VirtualAlloc)(LPVOID, SIZE_T, DWORD, DWORD);
static BOOL (WINAPI *real_VirtualFree)(LPVOID, SIZE_T, DWORD);

static HANDLE WINAPI my_HeapCreate(DWORD f, SIZE_T init, SIZE_T max)
{
    HANDLE h = real_HeapCreate(f, init, max);
    if (h) { EnterCriticalSection(&g_lock); if (g_nheaps < 16) g_heaps[g_nheaps++] = h; InterlockedIncrement(&g_alloc_changes); LeaveCriticalSection(&g_lock); }
    return h;
}
static BOOL WINAPI my_HeapDestroy(HANDLE h)
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_nheaps; i++) if (g_heaps[i] == h) { g_heaps[i] = g_heaps[--g_nheaps]; break; }
    InterlockedIncrement(&g_alloc_changes);
    LeaveCriticalSection(&g_lock);
    return real_HeapDestroy(h);
}
static LPVOID WINAPI my_VirtualAlloc(LPVOID a, SIZE_T s, DWORD t, DWORD p)
{
    LPVOID r = real_VirtualAlloc(a, s, t, p);
    if (r) {
        MEMORY_BASIC_INFORMATION mi;
        if (VirtualQuery(r, &mi, sizeof mi)) {
            BYTE *base = mi.AllocationBase;
            EnterCriticalSection(&g_lock);
            int i;
            for (i = 0; i < g_nowned && g_owned[i] != base; i++) {}
            if (i == g_nowned && g_nowned < MAX_OWNED) g_owned[g_nowned++] = base;
            if (g_rb_predicting) gl_log("rollback: gta2.exe VirtualAlloc during a predicted tick (%p, %lu)", r, (unsigned long)s);
            InterlockedIncrement(&g_alloc_changes);
            LeaveCriticalSection(&g_lock);
        }
    }
    return r;
}
static BOOL WINAPI my_VirtualFree(LPVOID a, SIZE_T s, DWORD t)
{
    if (t & MEM_RELEASE) {
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < g_nowned; i++) if (g_owned[i] == a) { g_owned[i] = g_owned[--g_nowned]; break; }
        LeaveCriticalSection(&g_lock);
    }
    InterlockedIncrement(&g_alloc_changes);
    return real_VirtualFree(a, s, t);
}

/* ---- mss32 calls of gta2.exe: not made during predicted ticks (sounds of a tick play once, when it is real) */
static DWORD g_ail_calls_predicted;
#define AIL_VOID(name, args, call) \
    static void (WINAPI *real_##name) args; \
    static void WINAPI my_##name args { if (!g_rb_predicting) real_##name call; else g_ail_calls_predicted++; }
AIL_VOID(AIL_start_sample, (void *h), (h))
AIL_VOID(AIL_end_sample, (void *h), (h))
AIL_VOID(AIL_start_3D_sample, (void *h), (h))
AIL_VOID(AIL_end_3D_sample, (void *h), (h))
AIL_VOID(AIL_set_sample_volume, (void *h, int v), (h, v))
AIL_VOID(AIL_set_sample_pan, (void *h, int v), (h, v))
AIL_VOID(AIL_set_sample_playback_rate, (void *h, int v), (h, v))
AIL_VOID(AIL_set_sample_loop_count, (void *h, int v), (h, v))
AIL_VOID(AIL_set_3D_sample_volume, (void *h, int v), (h, v))
AIL_VOID(AIL_set_3D_sample_playback_rate, (void *h, int v), (h, v))
AIL_VOID(AIL_set_3D_sample_loop_count, (void *h, int v), (h, v))
AIL_VOID(AIL_set_3D_position, (void *h, float x, float y, float z), (h, x, y, z))

/* ---- import table of gta2.exe */
static void patch_exe(const char *dll, const char *func, void *hook, void **real)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    HMODULE m = GetModuleHandleA(dll);
    void *target = m ? (void *)GetProcAddress(m, func) : NULL;
    if (!target || !dir->VirtualAddress) return;
    for (IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress); imp->Name; imp++) {
        if (_stricmp((const char *)(base + imp->Name), dll)) continue;
        for (IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk); t->u1.Function; t++) {
            if ((void *)t->u1.Function != target) continue;
            DWORD old;
            VirtualProtect(&t->u1.Function, sizeof t->u1.Function, PAGE_READWRITE, &old);
            *real = target;
            t->u1.Function = (ULONG_PTR)hook;
            VirtualProtect(&t->u1.Function, sizeof t->u1.Function, old, &old);
        }
    }
}

/* ---- the saved state */
typedef struct { BYTE *p; SIZE_T n; SIZE_T off; } Range;
static Range g_r[MAX_RANGES]; static int g_nr;
static SIZE_T g_total;
static BYTE *g_buf; static SIZE_T g_buf_res, g_buf_com;
static LONG g_built_changes = -1;
static int g_have;                           /* a snapshot is held */
static struct { DWORD snaps, restores, pages, builds; long long snap_us, restore_us, build_us; DWORD max_pages; } g_st;

static long long us_now(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000000 / f.QuadPart;
}

static int writable(DWORD p) { p &= 0xFF; return p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY; }

static void add_range(BYTE *p, SIZE_T n)
{
    if (!n) return;
    for (int i = 0; i < g_nr; i++)                                   /* never twice (a heap region inside an owned block) */
        if (p < g_r[i].p + g_r[i].n && g_r[i].p < p + n) return;
    if (g_nr < MAX_RANGES) { g_r[g_nr].p = p; g_r[g_nr].n = n; g_nr++; }
}

/* committed writable pages of [lo, hi) */
static void add_committed(BYTE *lo, BYTE *hi)
{
    MEMORY_BASIC_INFORMATION mi;
    for (BYTE *p = lo; p < hi && VirtualQuery(p, &mi, sizeof mi); p = (BYTE *)mi.BaseAddress + mi.RegionSize) {
        BYTE *a = p, *b = (BYTE *)mi.BaseAddress + mi.RegionSize;
        if (b > hi) b = hi;
        if (mi.State == MEM_COMMIT && writable(mi.Protect) && !(mi.Protect & PAGE_GUARD)) add_range(a, b - a);
    }
}

static void add_allocation(BYTE *base)
{
    MEMORY_BASIC_INFORMATION mi;
    for (BYTE *p = base; VirtualQuery(p, &mi, sizeof mi) && mi.AllocationBase == base; p = (BYTE *)mi.BaseAddress + mi.RegionSize)
        if (mi.State == MEM_COMMIT && writable(mi.Protect) && !(mi.Protect & PAGE_GUARD)) add_range(mi.BaseAddress, mi.RegionSize);
}

/* .data$rbst_a < .data$rbst_b (RB_STATE variables) < .data$rbst_z: the linker sorts grouped sections by name */
static BYTE __start_rbstate[16] __attribute__((section(".data$rbst_a"), used));
static BYTE __stop_rbstate[16] __attribute__((section(".data$rbst_z"), used));

static int range_cmp(const void *a, const void *b) { const Range *x = a, *y = b; return x->p < y->p ? -1 : x->p > y->p; }

/* the list of ranges to save (game thread, between ticks) */
static BOOL build(void)
{
    long long t0 = us_now();
    g_nr = 0;
    add_committed((BYTE *)DATA_START, (BYTE *)DATA_END);
    EnterCriticalSection(&g_lock);
    g_built_changes = g_alloc_changes;
    BYTE *owned[MAX_OWNED]; int nowned = g_nowned; memcpy(owned, g_owned, nowned * sizeof *owned);
    HANDLE heaps[16]; int nheaps = g_nheaps; memcpy(heaps, g_heaps, nheaps * sizeof *heaps);
    LeaveCriticalSection(&g_lock);
    for (int i = 0; i < nowned; i++) add_allocation(owned[i]);
    for (int h = 0; h < nheaps; h++) {
        static struct { BYTE *lo, *hi; } reg[256];
        BYTE *bases[512]; int nb = 0, nreg = 0;
        PROCESS_HEAP_ENTRY e = { 0 };
        if (!HeapLock(heaps[h])) continue;
        while (HeapWalk(heaps[h], &e)) {
            BYTE *a = e.lpData;
            if (e.wFlags & PROCESS_HEAP_REGION) {
                if (nreg < 256) { reg[nreg].lo = e.Region.lpFirstBlock; reg[nreg].hi = e.Region.lpLastBlock; nreg++; }
            } else if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {          /* a block outside the regions: a large block */
                int k; for (k = 0; k < nreg && !(a >= reg[k].lo && a < reg[k].hi); k++) {}
                if (k < nreg) continue;
            } else continue;
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery(a, &mi, sizeof mi)) continue;
            int k; for (k = 0; k < nb && bases[k] != mi.AllocationBase; k++) {}
            if (k == nb && nb < 512) bases[nb++] = mi.AllocationBase;
        }
        HeapUnlock(heaps[h]);
        for (int k = 0; k < nb; k++) add_allocation(bases[k]);
    }
    if (__stop_rbstate > __start_rbstate + 16) add_range(__start_rbstate, __stop_rbstate - __start_rbstate);
    qsort(g_r, g_nr, sizeof *g_r, range_cmp);
    g_total = 0;
    for (int i = 0; i < g_nr; i++) { g_r[i].off = g_total; g_total += (g_r[i].n + 15) & ~(SIZE_T)15; }
    if (!g_buf) {
        g_buf_res = 512u << 20;
        while (!g_buf && g_buf_res >= (64u << 20)) { g_buf = VirtualAlloc(NULL, g_buf_res, MEM_RESERVE, PAGE_NOACCESS); if (!g_buf) g_buf_res /= 2; }
        if (!g_buf) { gl_log("rollback: no room for a snapshot buffer"); return FALSE; }
    }
    if (g_total > g_buf_res) { gl_log("rollback: game state %lu MB is larger than the buffer", (unsigned long)(g_total >> 20)); return FALSE; }
    if (g_total > g_buf_com) { if (!VirtualAlloc(g_buf, g_total, MEM_COMMIT, PAGE_READWRITE)) return FALSE; g_buf_com = g_total; }
    g_st.builds++; g_st.build_us += us_now() - t0;
    static int logged;
    if (!logged || g_st.builds % 500 == 0) {
        logged = 1;
        SIZE_T data = 0, rbs = 0;
        for (int i = 0; i < g_nr; i++) {
            if (g_r[i].p >= (BYTE *)DATA_START && g_r[i].p < (BYTE *)DATA_END) data += g_r[i].n;
            else if (g_r[i].p == __start_rbstate) rbs += g_r[i].n;
        }
        gl_log("rollback: game state %.2f MB in %d ranges (gta2 .data %lu KB, %d heaps, %d own allocations, our state %lu bytes), listed in %lld us",
               g_total / 1048576.0, g_nr, (unsigned long)(data >> 10), nheaps, nowned, (unsigned long)rbs, us_now() - t0);
    }
    return TRUE;
}

/* save the game state (game thread, between two ticks) */
BOOL rb_save(void)
{
    if (g_built_changes != g_alloc_changes || !g_nr) { if (!build()) { g_have = 0; return FALSE; } }
    long long t0 = us_now();
    for (int i = 0; i < g_nr; i++) memcpy(g_buf + g_r[i].off, g_r[i].p, g_r[i].n);
    g_st.snaps++; g_st.snap_us += us_now() - t0;
    g_have = 1;
    return TRUE;
}

/* put the saved state back: only the pages that differ are written */
BOOL rb_load(void)
{
    if (!g_have) return FALSE;
    long long t0 = us_now();
    DWORD pages = 0;
    for (int i = 0; i < g_nr; i++) {
        BYTE *p = g_r[i].p, *s = g_buf + g_r[i].off;
        SIZE_T n = g_r[i].n;
        for (SIZE_T o = 0; o < n; o += 4096) {
            SIZE_T k = n - o < 4096 ? n - o : 4096;
            if (memcmp(p + o, s + o, k)) { memcpy(p + o, s + o, k); pages++; }
        }
    }
    g_st.restores++; g_st.pages += pages; if (pages > g_st.max_pages) g_st.max_pages = pages;
    g_st.restore_us += us_now() - t0;
    if (g_alloc_changes != g_built_changes) gl_log("rollback: gta2.exe allocated or freed memory during predicted ticks");
    return TRUE;
}

static void stats(void)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (!last) last = now;
    if (now - last < 10000 || !g_st.snaps) return;
    last = now;
    gl_log("rollback: state %.2f MB (%d ranges), %lu saves avg %lld us, %lu restores avg %lld us (avg %lu pages, max %lu), list rebuilt %lu times avg %lld us, sound calls skipped %lu",
           g_total / 1048576.0, g_nr, (unsigned long)g_st.snaps, g_st.snap_us / g_st.snaps, (unsigned long)g_st.restores,
           g_st.restores ? g_st.restore_us / g_st.restores : 0, (unsigned long)(g_st.restores ? g_st.pages / g_st.restores : 0),
           (unsigned long)g_st.max_pages, (unsigned long)g_st.builds, g_st.builds ? g_st.build_us / g_st.builds : 0,
           (unsigned long)g_ail_calls_predicted);
    memset(&g_st, 0, sizeof g_st);
}

/* ---- proof mode: fps.c calls this right before the real ExecuteGame of every network tick */
#define G_GAME     (*(BYTE *volatile *)0x5EB4FC)
#define GAME_PLAYERS 0x04
#define GAME_NPLAYERS 0x23
#define PL_INPUT   0x04
typedef BYTE (__cdecl *Execute_t)(void);
#define A_EXECUTE  0x461930

int rb_proof(void) { return g_proof; }

void rb_proof_tick(DWORD tick)
{
    if (!g_proof || !G_GAME) return;
    if (g_proof_client_only && ses_is_host()) return;
    BYTE *game = G_GAME;
    int np = game[GAME_NPLAYERS];
    if (np > 6) np = 6;
    DWORD saved_in[6] = {0};
    if (!rb_save()) return;
    for (int i = 0; i < np; i++) { BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i); if (pl) saved_in[i] = *(DWORD *)(pl + PL_INPUT); }
    g_rb_predicting = 1;
    for (int k = 0; k < g_proof; k++) {
        static const DWORD fake[6] = { 0x001, 0x011, 0x005, 0x049, 0x002, 0x018 };   /* forward, fire, turn, handbrake... */
        for (int i = 0; i < np; i++) { BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i); if (pl) *(DWORD *)(pl + PL_INPUT) = fake[(tick / 8 + k + i) % 6]; }
        ((Execute_t)A_EXECUTE)();
    }
    g_rb_predicting = 0;
    rb_load();
    for (int i = 0; i < np; i++) { BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i); if (pl && *(DWORD *)(pl + PL_INPUT) != saved_in[i]) gl_log("rollback: proof: player %d input not restored", i); }
    stats();
}

void rollback_init(void)
{
    char v[16];
    InitializeCriticalSection(&g_lock);
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) { g_on = 0; return; }
    if (GetEnvironmentVariableA("GTA2_RB_PROOF", v, sizeof v) && atoi(v) > 0) g_proof = atoi(v) > 16 ? 16 : atoi(v);
    g_proof_client_only = GetEnvironmentVariableA("GTA2_RB_PROOF_CLIENT", v, sizeof v) && v[0] == '1';
    /* the ownership hooks go in always (cheap): gta2.exe's CRT starts after this DLL */
    patch_exe("kernel32.dll", "HeapCreate", (void *)my_HeapCreate, (void **)&real_HeapCreate);
    patch_exe("kernel32.dll", "HeapDestroy", (void *)my_HeapDestroy, (void **)&real_HeapDestroy);
    patch_exe("kernel32.dll", "VirtualAlloc", (void *)my_VirtualAlloc, (void **)&real_VirtualAlloc);
    patch_exe("kernel32.dll", "VirtualFree", (void *)my_VirtualFree, (void **)&real_VirtualFree);
#define AIL_HOOK(name, n) patch_exe("mss32.dll", "_" #name "@" #n, (void *)my_##name, (void **)&real_##name)
    if (GetModuleHandleA("mss32.dll")) {
        AIL_HOOK(AIL_start_sample, 4); AIL_HOOK(AIL_end_sample, 4); AIL_HOOK(AIL_start_3D_sample, 4); AIL_HOOK(AIL_end_3D_sample, 4);
        AIL_HOOK(AIL_set_sample_volume, 8); AIL_HOOK(AIL_set_sample_pan, 8); AIL_HOOK(AIL_set_sample_playback_rate, 8);
        AIL_HOOK(AIL_set_sample_loop_count, 8); AIL_HOOK(AIL_set_3D_sample_volume, 8); AIL_HOOK(AIL_set_3D_sample_playback_rate, 8);
        AIL_HOOK(AIL_set_3D_sample_loop_count, 8); AIL_HOOK(AIL_set_3D_position, 16);
    }
    gl_log("rollback: ownership hooks %s%s, heap %s, mss32 %s", real_VirtualAlloc ? "on" : "MISSING", g_proof ? " (proof mode)" : "",
           real_HeapCreate ? "hooked" : "MISSING", real_AIL_start_sample ? "hooked" : "not hooked");
    if (g_proof) gl_log("rollback: proof mode: %d made-up ticks run and undone before every network tick", g_proof);
}
