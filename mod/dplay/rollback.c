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
    static void WINAPI my_##name args { if (!g_rb_predicting || (h && h == g_snd_pass)) real_##name call; else g_ail_calls_predicted++; }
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
/* more setters of a sample's data: a predicted tick must not change what a real sample plays */
AIL_VOID(AIL_set_sample_address, (void *h, const void *p, unsigned n), (h, p, n))
AIL_VOID(AIL_set_sample_type, (void *h, int f, unsigned fl), (h, f, fl))
AIL_VOID(AIL_set_sample_loop_block, (void *h, int a, int b), (h, a, b))
AIL_VOID(AIL_init_sample, (void *h), (h))
AIL_VOID(AIL_set_3D_sample_loop_block, (void *h, int a, int b), (h, a, b))
AIL_VOID(AIL_set_3D_sample_float_distances, (void *h, float a, float b, float c, float d), (h, a, b, c, d))
static void (WINAPI *real_AIL_delay)(int ms);                     /* the music fade-out waits 1 ms per volume step */
static void WINAPI my_AIL_delay(int ms) { if (!g_rb_predicting) real_AIL_delay(ms); else g_ail_calls_predicted++; }
static int (WINAPI *real_AIL_set_3D_sample_info)(void *h, void *info);
static int WINAPI my_AIL_set_3D_sample_info(void *h, void *info)
{
    if (!g_rb_predicting || (h && h == g_snd_pass)) return real_AIL_set_3D_sample_info(h, info);
    g_ail_calls_predicted++;
    return 1;                                            /* the game then "starts" it: skipped as well */
}

/* Streams (the car radio, music: gta2.exe keeps the handles at sound object +0x9C, slot 0 radio, 1 voice).
 * A predicted tick that opens a stream gets a made-up handle: the game stores it in its own memory, which the
 * restore puts back, so it never reaches the real game. Every stream call on a made-up handle is a no-op, also
 * outside predicted ticks (draws between ticks see the predicted memory). Real handles: a predicted tick does
 * not close, start or change them (the confirmed state still owns them); queries give real values.
 * Before 0.4.67 a predicted tick opened and started a real radio stream whose handle the restore then lost: the
 * confirmed tick opened a second one (radio heard twice) and the lost one played on after leaving the car. */
#define FAKE_STREAMS 64
static BYTE g_fake_stream[FAKE_STREAMS];
static int g_fake_next;
static LONG g_streams_open;                              /* real streams open now (opened minus closed) */
static DWORD g_stream_fakes;                             /* made-up handles given to predicted ticks */
static int g_stream_old;                                 /* tests: GTA2_TEST_OLDSTREAMS=1, streams as before 0.4.67 (logged) */
static int fake_stream(void *h) { return (BYTE *)h >= g_fake_stream && (BYTE *)h < g_fake_stream + FAKE_STREAMS; }
static int g_predicted;                         /* below: the game memory holds a predicted state now */
static DWORD game_tick(void) { BYTE *r = *(BYTE *volatile *)0x5E8108; return r ? *(DWORD *)r : 0; }

static void *(WINAPI *real_AIL_open_stream)(void *dig, const char *name, int mem);
static void *WINAPI my_AIL_open_stream(void *dig, const char *name, int mem)
{
    if (g_rb_predicting && !g_stream_old) {
        g_ail_calls_predicted++; g_stream_fakes++;
        return &g_fake_stream[g_fake_next++ % FAKE_STREAMS];
    }
    void *h = real_AIL_open_stream(dig, name, mem);
    if (h) InterlockedIncrement(&g_streams_open);
    gl_log("sound: stream %p opened at tick %lu (%s)%s%s, %ld open", h, (unsigned long)game_tick(), name ? name : "?", g_rb_predicting ? " IN A PREDICTED TICK" : "", g_predicted ? " IN A PREDICTED STATE" : "", (long)g_streams_open);
    return h;
}
static void (WINAPI *real_AIL_close_stream)(void *h);
static void WINAPI my_AIL_close_stream(void *h)
{
    if (fake_stream(h)) return;
    if (g_rb_predicting && !g_stream_old) { g_ail_calls_predicted++; return; }
    if (h) InterlockedDecrement(&g_streams_open);
    gl_log("sound: stream %p closed at tick %lu%s%s, %ld open", h, (unsigned long)game_tick(), g_rb_predicting ? " IN A PREDICTED TICK" : "", g_predicted ? " IN A PREDICTED STATE" : "", (long)g_streams_open);
    real_AIL_close_stream(h);
}
#define STREAM_VOID(name, args, call) \
    static void (WINAPI *real_##name) args; \
    static void WINAPI my_##name args { if (fake_stream(h)) return; if (g_rb_predicting && !g_stream_old) { g_ail_calls_predicted++; return; } real_##name call; }
STREAM_VOID(AIL_start_stream, (void *h), (h))
STREAM_VOID(AIL_set_stream_volume, (void *h, int v), (h, v))
STREAM_VOID(AIL_set_stream_loop_count, (void *h, int v), (h, v))
STREAM_VOID(AIL_set_stream_ms_position, (void *h, int v), (h, v))
STREAM_VOID(AIL_set_stream_playback_rate, (void *h, int v), (h, v))
#define STREAM_QUERY(name, fake) \
    static int (WINAPI *real_##name)(void *h); \
    static int WINAPI my_##name(void *h) { return fake_stream(h) ? (fake) : real_##name(h); }
STREAM_QUERY(AIL_stream_status, 4)                       /* SMP_PLAYING */
STREAM_QUERY(AIL_stream_volume, 127)
STREAM_QUERY(AIL_stream_playback_rate, 22050)
static void (WINAPI *real_AIL_stream_ms_position)(void *h, int *total, int *cur);
static void WINAPI my_AIL_stream_ms_position(void *h, int *total, int *cur)
{
    if (!fake_stream(h)) { real_AIL_stream_ms_position(h, total, cur); return; }
    if (total) *total = 0;
    if (cur) *cur = 0;
}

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
static DWORD g_build_gen;                    /* counts build(): the ranges (and their places in the buffer) changed */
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
    g_nr = 0; g_build_gen++;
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
    static DWORD since_build;                                    /* heap segments can grow without a hooked call: list again every 5 s */
    if (g_built_changes != g_alloc_changes || !g_nr || ++since_build >= 125) { since_build = 0; if (!build()) { g_have = 0; return FALSE; } }
    long long t0 = us_now();
    for (int i = 0; i < g_nr; i++) memcpy(g_buf + g_r[i].off, g_r[i].p, g_r[i].n);
    g_st.snaps++; g_st.snap_us += us_now() - t0;
    g_have = 1;
    return TRUE;
}

/* ---- game memory the restore leaves as it is ----
 * Memory that only the drawing code writes belongs to the picture, not to the simulation: no tick reads or writes
 * it, so nothing is lost by keeping it, and putting it back to an earlier moment breaks what it stands for.
 *   - The sprite mask cache ([0x5E85C0], 0x3CC bytes: 48 entries of 0x14 and a use counter at +0x3C0; its 256 KB
 *     of pixels at +0x3C4): which of 48 textures holds which car with its damage, lights and open doors (built in
 *     DamageAreaFlags 0x44B0C0 when a sprite is drawn, entry picked by least recent use 0x44AE20). The textures
 *     themselves live in the video driver and are never put back. Restored, an entry named the car it held a few
 *     frames ago while its texture had been drawn over for another car since: that car was then drawn with the
 *     other's damage or lights until the entry was reused, and cars were built into textures again every tick.
 * Found by comparing with reG2's rollback set (its list of globals a restore must skip), checked with the
 * frame-write check above. Tests: GTA2_TEST_NOKEEP=1 restores everything as before 0.4.79. */
#define G_SPRITE_MASKS (*(BYTE *volatile *)0x5E85C0)
static int g_keep_off;

/* the live contents of [p, p+n) into the snapshot: the restore then writes back what is there already */
static void keep_live(BYTE *p, SIZE_T n)
{
    for (int i = 0; i < g_nr; i++) {
        BYTE *a = p > g_r[i].p ? p : g_r[i].p;
        BYTE *b = p + n < g_r[i].p + g_r[i].n ? p + n : g_r[i].p + g_r[i].n;
        if (a < b) memcpy(g_buf + g_r[i].off + (a - g_r[i].p), a, b - a);
    }
}

static void keep_frame_state(void)
{
    BYTE *masks = G_SPRITE_MASKS;
    if (g_keep_off || !masks || IsBadReadPtr(masks, 0x3CC)) return;
    BYTE *pixels = *(BYTE **)(masks + 0x3C4);
    keep_live(masks, 0x3CC);
    if (pixels && !IsBadReadPtr(pixels, 0x40000)) keep_live(pixels, 0x40000);
}

/* put the saved state back: only the pages that differ are written */
BOOL rb_load(void)
{
    if (!g_have) return FALSE;
    long long t0 = us_now();
    DWORD pages = 0;
    keep_frame_state();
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
    gl_log("rollback: state %.2f MB (%d ranges), %lu saves avg %lld us, %lu restores avg %lld us (avg %lu pages, max %lu), list rebuilt %lu times avg %lld us, sound calls skipped %lu (stream opens %lu), real streams open %ld",
           g_total / 1048576.0, g_nr, (unsigned long)g_st.snaps, g_st.snap_us / g_st.snaps, (unsigned long)g_st.restores,
           g_st.restores ? g_st.restore_us / g_st.restores : 0, (unsigned long)(g_st.restores ? g_st.pages / g_st.restores : 0),
           (unsigned long)g_st.max_pages, (unsigned long)g_st.builds, g_st.builds ? g_st.build_us / g_st.builds : 0,
           (unsigned long)g_ail_calls_predicted, (unsigned long)g_stream_fakes, (long)g_streams_open);
    memset(&g_st, 0, sizeof g_st);
}

/* ---- frame-write check (tests: GTA2_RB_FRAMEWRITES=1) ----
 * With prediction the game memory is put back to the confirmed state before every tick (rb_tick_start). Whatever
 * wrote game memory since the prediction ran - the draws, a window message, another thread, our own code - is
 * undone with it. For most of it that is right or harmless; for memory that only such code writes it loses
 * something for good (a cache says a texture holds what was drawn over since, a counter never advances).
 * This check lists that memory: right after predicting, the whole state is copied a second time; right before the
 * restore it is compared with the live memory. Every dword that differs was written between the ticks. It is also
 * noted whether predicted ticks, or the input step and the confirmed tick, ever change the same dword ("tick",
 * "step"): memory with neither is written by frame code only, and the restore can only do harm there.
 * The list is logged every 20 s and when the game ends ("rollback: frame write ..." lines). */
#define FW_TICK 1
#define FW_STEP 2
#define FW_SLOTS 65536
typedef struct { DWORD addr, hits, was, now; BYTE flags; } FwEnt;
static int g_fw;                             /* GTA2_RB_FRAMEWRITES=1 */
static BYTE *g_fw_buf; static SIZE_T g_fw_size;
static DWORD g_fw_gen; static int g_fw_have;
static FwEnt *g_fw_tab; static DWORD g_fw_n, g_fw_lost, g_fw_checks;

static FwEnt *fw_slot(DWORD addr, BOOL add)
{
    DWORD i = (addr * 2654435761u) >> 16;
    for (int probe = 0; probe < 64; probe++, i = (i + 1) & (FW_SLOTS - 1)) {
        if (g_fw_tab[i].addr == addr) return &g_fw_tab[i];
        if (!g_fw_tab[i].addr) {
            if (!add || g_fw_n >= FW_SLOTS / 2) break;
            g_fw_tab[i].addr = addr; g_fw_n++;
            return &g_fw_tab[i];
        }
    }
    if (add) g_fw_lost++;
    return NULL;
}

/* the saved copy (in buf) of the dword at addr, NULL when addr is in no range */
static DWORD *saved_at(BYTE *buf, DWORD addr)
{
    int lo = 0, hi = g_nr - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if ((BYTE *)(ULONG_PTR)addr < g_r[mid].p) hi = mid - 1;
        else if ((BYTE *)(ULONG_PTR)addr + 4 > g_r[mid].p + g_r[mid].n) lo = mid + 1;
        else return (DWORD *)(buf + g_r[mid].off + ((BYTE *)(ULONG_PTR)addr - g_r[mid].p));
    }
    return NULL;
}

/* right after predicting: the second copy */
static void fw_snapshot(void)
{
    g_fw_have = 0;
    if (!g_fw_tab) g_fw_tab = VirtualAlloc(NULL, FW_SLOTS * sizeof(FwEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (g_total > g_fw_size) {
        if (g_fw_buf) real_VirtualFree(g_fw_buf, 0, MEM_RELEASE);
        g_fw_size = g_total + (16u << 20);
        g_fw_buf = VirtualAlloc(NULL, g_fw_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_fw_buf) g_fw_size = 0;
    }
    if (!g_fw_buf || !g_fw_tab) return;
    for (int i = 0; i < g_nr; i++) memcpy(g_fw_buf + g_r[i].off, g_r[i].p, g_r[i].n);
    g_fw_gen = g_build_gen;
    g_fw_have = 1;
}

/* right before the restore: what was written since the second copy */
static void fw_check(void)
{
    if (!g_fw_have || g_fw_gen != g_build_gen) return;
    g_fw_have = 0;
    g_fw_checks++;
    for (int i = 0; i < g_nr; i++) {
        BYTE *p = g_r[i].p, *s = g_fw_buf + g_r[i].off;
        SIZE_T n = g_r[i].n & ~(SIZE_T)3;
        for (SIZE_T o = 0; o < n; o += 4096) {
            SIZE_T k = n - o < 4096 ? n - o : 4096;
            if (!memcmp(p + o, s + o, k)) continue;
            for (SIZE_T q = o; q < o + k; q += 4) {
                DWORD was = *(DWORD *)(s + q), now = *(DWORD *)(p + q);
                if (was == now) continue;
                FwEnt *e = fw_slot((DWORD)(ULONG_PTR)(p + q), TRUE);
                if (!e) continue;
                if (!e->hits) e->was = was;
                e->now = now; e->hits++;
            }
        }
    }
}

/* which of the listed dwords differ between the saved confirmed state and the live memory: flag them */
static void fw_flag(BYTE flag)
{
    if (!g_fw_tab || !g_have) return;
    for (DWORD i = 0; i < FW_SLOTS; i++) {
        FwEnt *e = &g_fw_tab[i];
        if (!e->addr || (e->flags & flag)) continue;
        DWORD *s = saved_at(g_buf, e->addr);
        if (s && *s != *(DWORD *)(ULONG_PTR)e->addr) e->flags |= flag;
    }
}

static int fw_cmp(const void *a, const void *b) { const FwEnt *x = a, *y = b; return x->addr < y->addr ? -1 : x->addr > y->addr; }

/* "[0x5E4CA0]+0x1234": the pointer in gta2.exe's .data nearest below a heap address */
static void fw_owner(DWORD addr, char *out, size_t cap)
{
    DWORD best = 0, at = 0;
    for (DWORD a = DATA_START; a + 4 <= DATA_END; a += 4) {
        DWORD v = *(DWORD *)(ULONG_PTR)a;
        if (v <= addr && v > best && addr - v < 0x200000) { best = v; at = a; }
    }
    if (best) snprintf(out, cap, " = [0x%06lX]+0x%lX", (unsigned long)at, (unsigned long)(addr - best)); else out[0] = 0;
}

static void fw_report(BOOL final)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (!g_fw || !g_fw_tab || !g_fw_n) return;
    if (!last) last = now;
    if (!final && now - last < 20000) return;
    last = now;
    FwEnt *v = malloc(g_fw_n * sizeof *v);
    if (!v) return;
    DWORD n = 0, only = 0, data = 0;
    for (DWORD i = 0; i < FW_SLOTS && n < g_fw_n; i++) if (g_fw_tab[i].addr) v[n++] = g_fw_tab[i];
    qsort(v, n, sizeof *v, fw_cmp);
    for (DWORD i = 0; i < n; i++) { only += !v[i].flags; data += v[i].addr >= DATA_START && v[i].addr < DATA_END; }
    gl_log("rollback: frame writes after %lu ticks: %lu dwords written between ticks (%lu in gta2 .data, %lu on its heaps), %lu of them by frame code only%s",
           (unsigned long)g_fw_checks, (unsigned long)n, (unsigned long)data, (unsigned long)(n - data), (unsigned long)only,
           g_fw_lost ? " (table full: more were not listed)" : "");
    int lines = 0, owners = 0;
    for (DWORD i = 0; i < n && lines < 400; ) {
        DWORD j = i + 1, hits = v[i].hits;
        while (j < n && v[j].addr == v[j - 1].addr + 4 && v[j].flags == v[i].flags) { if (v[j].hits > hits) hits = v[j].hits; j++; }
        BOOL in_data = v[i].addr >= DATA_START && v[i].addr < DATA_END;
        char own[48] = "";
        if (!in_data && owners < 80) { fw_owner(v[i].addr, own, sizeof own); owners++; }
        gl_log("rollback: frame write %s 0x%08lX +%lu bytes%s: %s%s%s, in %lu of %lu ticks, %08lX -> %08lX",
               in_data ? "data" : "heap", (unsigned long)v[i].addr, (unsigned long)((j - i) * 4), own,
               v[i].flags ? "also" : "frame code only", v[i].flags & FW_TICK ? " tick" : "", v[i].flags & FW_STEP ? " step" : "",
               (unsigned long)hits, (unsigned long)g_fw_checks, (unsigned long)v[i].was, (unsigned long)v[i].now);
        lines++;
        i = j;
    }
    free(v);
}

/* ---- window messages that change the game (focus, size, Alt+Enter) ----
 * gta2.exe's window procedure 0x4D0A00 acts on a few messages itself: losing the focus releases the mouse device
 * and the sound driver and may close the screen, getting it back reacquires them and sets the video mode again,
 * Alt+Enter and maximize switch the screen mode, WM_SIZE keeps the minimized state. All of that is written into
 * game memory, between two ticks - where, with prediction, the memory holds a predicted state that the next tick
 * start throws away: the released device pointer came back (freed), the sound driver's state was the one before
 * the release. So such a message first gets the confirmed state back and the prediction is dropped; the handler
 * then changes the confirmed state and nothing is undone. The picture waits for the next tick (fps.c), 40 ms.
 * A message that arrives inside a predicted tick or a draw cannot be handled this way (the state must not change
 * under running game code); that is logged. Tests: GTA2_TEST_OLDFOCUS=1 leaves messages as before 0.4.79;
 * GTA2_TEST_FOCUS=<s>: every s seconds the game window gets WM_KILLFOCUS and 300 ms later WM_SETFOCUS. */
#define A_WNDPROC      0x4D0A00
#define A_WNDPROC_REG  0x4D1245           /* mov dword [esp+0x5C], 0x4D0A00: WNDCLASS.lpfnWndProc in WinMain */
static HWND g_game_hwnd;
static int g_wm_old;
static DWORD g_wm_confirmed, g_wm_unsafe;
static void confirmed_back(void);

static LRESULT WINAPI my_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (!g_game_hwnd) g_game_hwnd = h;
    if (g_predicted && !g_wm_old &&
        (m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_ACTIVATE || m == WM_SIZE || m == WM_DESTROY || m == WM_SYSCOMMAND ||
         (m == WM_SYSKEYDOWN && w == VK_RETURN))) {
        if (g_rb_predicting || fps_draw_alpha() >= 0) {
            g_wm_unsafe++;
            gl_log("rollback: window message 0x%X inside %s: handled on the predicted state", m, g_rb_predicting ? "a predicted tick" : "a draw");
        } else {
            confirmed_back();
            g_wm_confirmed++;
            gl_dbg("rollback: window message 0x%X: confirmed state back first (%lu so far)", m, (unsigned long)g_wm_confirmed);
        }
    }
    return ((WNDPROC)A_WNDPROC)(h, m, w, l);
}

static DWORD WINAPI focus_test_thread(void *arg)
{
    DWORD every = (DWORD)(ULONG_PTR)arg;
    for (;;) {
        Sleep(every * 1000);
        if (!g_game_hwnd || !*(BYTE *volatile *)0x5EB4FC) continue;   /* only while a game runs */
        gl_log("rollback: test: WM_KILLFOCUS, then WM_SETFOCUS, to the game window");
        PostMessageA(g_game_hwnd, WM_KILLFOCUS, 0, 0);
        Sleep(300);
        PostMessageA(g_game_hwnd, WM_SETFOCUS, 0, 0);
    }
    return 0;
}

static void wndproc_init(void)
{
    static const BYTE reg[] = { 0xC7, 0x44, 0x24, 0x5C, 0x00, 0x0A, 0x4D, 0x00 };
    char v[16], t[4];
    BOOL test = GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1';
    if (IsBadReadPtr((void *)A_WNDPROC_REG, sizeof reg) || memcmp((void *)A_WNDPROC_REG, reg, sizeof reg)) {
        gl_log("rollback: window procedure not hooked (unknown gta2.exe)");
        return;
    }
    DWORD old, hook = (DWORD)(ULONG_PTR)my_wndproc;
    VirtualProtect((void *)(A_WNDPROC_REG + 4), 4, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)(A_WNDPROC_REG + 4), &hook, 4);
    VirtualProtect((void *)(A_WNDPROC_REG + 4), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)A_WNDPROC_REG, 8);
    g_wm_old = test && GetEnvironmentVariableA("GTA2_TEST_OLDFOCUS", v, sizeof v) && v[0] == '1';
    if (g_wm_old) gl_log("rollback: test: window messages handled on the predicted state as before 0.4.79");
    if (test && GetEnvironmentVariableA("GTA2_TEST_FOCUS", v, sizeof v) && atoi(v) > 0) {
        HANDLE th = CreateThread(NULL, 0, focus_test_thread, (void *)(ULONG_PTR)atoi(v), 0, NULL);
        if (th) CloseHandle(th);
        gl_log("rollback: test: focus lost and back every %d s", atoi(v));
    }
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

/* ---- prediction (GTA2_ROLLBACK=1, network games with host-paced lockstep) ----
 * fps.c, every network tick: rb_tick_start() before the input step puts the confirmed state back (if the last tick
 * left a predicted one); then the game's own input step and confirmed ExecuteGame run as always; rb_tick_end()
 * saves that confirmed state and runs P predicted ticks on top of it, and the draws until the next tick show the
 * predicted state. P = the client's input lead (its own inputs for those frames are known: they were sent for
 * them) + run-ahead (GTA2_RUNAHEAD, default 1: one more tick, the newest inputs repeated; on the host this is
 * the only predicted tick). Other players' inputs are their last confirmed ones. */
static int g_mode = -1;                     /* rb_setting(): 0 classic netcode, 1 rollback (tests: 2 clients only, 3 host only) */
static int g_runahead = 1;
static int g_predicted;                     /* the game memory holds a predicted state now */
static BYTE *g_pred_game, *g_pred_rng;
static DWORD g_pred_count;                  /* the game tick counter right after predicting */
static LONG g_pred_changes;
static DWORD g_local_last;                  /* slots.c: the newest local input read */
static struct { DWORD ticks, predicted, discards, max_p; long long pred_us, total_us; } g_ps;

#define PACE_KEYEV 0x3FF000u
#define GAME_LOCAL_PL 0x38
#define G_RNG (*(BYTE *volatile *)0x5E8108)

/* prediction check: every player's ped position predicted for a frame vs. the confirmed one later */
static struct { DWORD f; LONG p[6][3]; BYTE have[6]; } g_pp[64];
static struct { DWORD n, exact, local_n, local_exact; double sum, local_sum; LONG max, local_max; } g_pe;
static BOOL ped_pos(BYTE *pl, LONG out[3])
{
    BYTE *ped = pl ? *(BYTE **)(pl + 0x2C4) : NULL;
    if (!ped || IsBadReadPtr(ped + 0x1AC, 12)) return FALSE;
    memcpy(out, ped + 0x1AC, 12);
    return TRUE;
}
static void pred_record(DWORD f, BYTE *game, int np)
{
    typeof(g_pp[0]) *e = &g_pp[f & 63];
    e->f = f;
    for (int i = 0; i < 6; i++) e->have[i] = i < np && ped_pos(*(BYTE **)(game + GAME_PLAYERS + 4 * i), e->p[i]);
}
static void pred_compare(DWORD f, BYTE *game, int np)
{
    typeof(g_pp[0]) *e = &g_pp[f & 63];
    if (e->f != f) return;
    BYTE *local = *(BYTE **)(game + GAME_LOCAL_PL);
    for (int i = 0; i < np && i < 6; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        LONG c[3];
        if (!e->have[i] || !ped_pos(pl, c)) continue;
        LONG d = labs(c[0] - e->p[i][0]) + labs(c[1] - e->p[i][1]);
        if (pl == local) { g_pe.local_n++; g_pe.local_exact += !d; g_pe.local_sum += d; if (d > g_pe.local_max) g_pe.local_max = d; }
        else { g_pe.n++; g_pe.exact += !d; g_pe.sum += d; if (d > g_pe.max) g_pe.max = d; }
    }
    e->f = 0xFFFFFFFF;
}

void rb_local_input(DWORD v) { g_local_last = v; }

int rb_wanted(void) { return g_mode == 1 || (g_mode == 2 && !ses_is_host()) || (g_mode == 3 && ses_is_host()); }

int rb_active(void)
{
    if (g_mode <= 0 || !G_GAME || !ses_host_paced()) return 0;
    if ((g_mode == 2 && ses_is_host()) || (g_mode == 3 && !ses_is_host())) return 0;
    BYTE *game = G_GAME;
    if (*(DWORD *)(game + 0x34) < 20) return 0;          /* drop-in catch-up runs at 1 ms per tick */
    return 1;
}

/* before the input step of a network tick: the confirmed state back */
void rb_tick_start(void)
{
    if (!g_predicted) return;
    g_predicted = 0;
    if (G_GAME != g_pred_game || G_RNG != g_pred_rng || !G_RNG || *(DWORD *)G_RNG != g_pred_count || g_alloc_changes != g_pred_changes) {   /* a new game or gta2 changed its memory meanwhile */
        g_ps.discards++;
        gl_log("rollback: predicted state dropped (%s)", G_GAME != g_pred_game ? "another game" : "memory changed");
        g_have = 0; g_fw_have = 0;
        return;
    }
    if (g_fw) fw_check();                    /* tests: what was written since the prediction */
    rb_load();
}

/* a window message is about to change the game (my_wndproc): the confirmed state back now, no predicted picture
 * until the next tick has predicted again */
static void confirmed_back(void)
{
    rb_tick_start();
    fps_rb_hold();
}

/* after the confirmed ExecuteGame of a network tick (frame = the frame it used) */
void rb_tick_end(DWORD frame, BOOL exiting)
{
    if (exiting || !rb_active()) { g_have = 0; smooth_reset(); return; }
    BYTE *game = G_GAME;
    if (!ses_is_host() && !ses_lead()) ses_set_lead(2);         /* clients: inputs aimed 2 frames ahead to start with */
    int lead = ses_is_host() ? 0 : ses_lead();
    int p = lead + g_runahead;
    if (p <= 0) return;
    long long t0 = us_now();
    if (g_fw) fw_flag(FW_STEP);              /* tests: listed memory the input step or this tick changed */
    if (!rb_save()) return;
    long long t1 = us_now();
    int np = game[GAME_NPLAYERS];
    if (np > 6) np = 6;
    pred_compare(frame, game, np);
    smooth_frame(frame, game, np, 0);                           /* smooth.c: k = 0, the confirmed state */
    BYTE *local = *(BYTE **)(game + GAME_LOCAL_PL);
    DWORD in[6];
    BYTE *pl[6];
    for (int i = 0; i < np; i++) { pl[i] = *(BYTE **)(game + GAME_PLAYERS + 4 * i); in[i] = pl[i] ? rbin_guess(i, pl[i], *(DWORD *)(pl[i] + PL_INPUT) & ~PACE_KEYEV) : 0; }   /* rbinput.c */
    g_rb_predicting = 1;
    for (int k = 1; k <= p; k++) {
        DWORD mine = g_local_last;
        if (lead && !ses_sent_input(frame + k, &mine)) mine = g_local_last;
        for (int i = 0; i < np; i++) if (pl[i]) *(DWORD *)(pl[i] + PL_INPUT) = pl[i] == local ? mine & ~PACE_KEYEV : in[i];
        ((Execute_t)A_EXECUTE)();
        smooth_frame(frame + k, game, np, k == p);
    }
    g_rb_predicting = 0;
    if (g_fw) { fw_flag(FW_TICK); fw_snapshot(); fw_report(FALSE); }   /* tests: frame-write check */
    pred_record(frame + p, game, np);
    g_predicted = 1; g_pred_game = game; g_pred_changes = g_alloc_changes;
    g_pred_rng = G_RNG; g_pred_count = G_RNG ? *(DWORD *)G_RNG : 0;
    long long t2 = us_now();
    g_ps.ticks++; g_ps.predicted += p; if ((DWORD)p > g_ps.max_p) g_ps.max_p = p;
    g_ps.pred_us += t2 - t1; g_ps.total_us += t2 - t0;
    static DWORD last;
    DWORD now = GetTickCount();
    if (!last) last = now;
    if (now - last >= 10000 && g_ps.ticks) {
        gl_log("rollback: %lu ticks, %lu.%lu predicted per tick (max %lu, lead %d, run-ahead %d), predicting %lld us, save+predict %lld us per tick, restore avg %lld us (%lu pages), dropped %lu, state %.2f MB, sound calls skipped %lu (stream opens %lu), real streams open %ld",
               (unsigned long)g_ps.ticks, (unsigned long)(g_ps.predicted / g_ps.ticks), (unsigned long)(g_ps.predicted * 10 / g_ps.ticks % 10),
               (unsigned long)g_ps.max_p, lead, g_runahead, g_ps.pred_us / g_ps.ticks, g_ps.total_us / g_ps.ticks,
               g_st.restores ? g_st.restore_us / g_st.restores : 0, (unsigned long)(g_st.restores ? g_st.pages / g_st.restores : 0),
               (unsigned long)g_ps.discards, g_total / 1048576.0, (unsigned long)g_ail_calls_predicted, (unsigned long)g_stream_fakes, (long)g_streams_open);
        if (g_pe.local_n || g_pe.n)
            gl_log("rollback: predicted vs confirmed ped positions: own %lu checks, %lu exact, avg %.0f max %ld; others %lu checks, %lu exact, avg %.0f max %ld (Fix16, 16384 = a block)",
                   (unsigned long)g_pe.local_n, (unsigned long)g_pe.local_exact, g_pe.local_n ? g_pe.local_sum / g_pe.local_n : 0.0, (long)g_pe.local_max,
                   (unsigned long)g_pe.n, (unsigned long)g_pe.exact, g_pe.n ? g_pe.sum / g_pe.n : 0.0, (long)g_pe.max);
        smooth_log();
        rbin_log();
        snd_log();
        memset(&g_pe, 0, sizeof g_pe);
        memset(&g_ps, 0, sizeof g_ps); memset(&g_st, 0, sizeof g_st);
        last = now;
    }
}

/* the game left the network game loop with a predicted state: put the confirmed one back */
void rb_drop(void)
{
    if (g_predicted && G_GAME == g_pred_game && G_RNG == g_pred_rng && G_RNG && *(DWORD *)G_RNG == g_pred_count && g_alloc_changes == g_pred_changes) rb_load();
    g_predicted = 0; g_have = 0; g_fw_have = 0;
    fw_report(TRUE);
    if (g_wm_confirmed || g_wm_unsafe)
        gl_log("rollback: %lu window messages handled on the confirmed state, %lu inside a tick or draw", (unsigned long)g_wm_confirmed, (unsigned long)g_wm_unsafe);
}

/* Rollback is how online play works (since 0.4.55). The old netcode (host-paced lockstep without prediction)
 * stays as a fallback outside the normal UI: GTA2_ROLLBACK=0, or "ClassicNetcode"=dword:00000001 in the
 * [...\gta2-online] section of gta2-settings.ini. The old "Rollback" switch (0.4.50-0.4.53) is ignored: an "off"
 * stored there was only the old default. Tests: GTA2_ROLLBACK=2 clients only, 3 host only. */
int rb_setting(void)
{
    char v[16];
    if (GetEnvironmentVariableA("GTA2_ROLLBACK", v, sizeof v)) return atoi(v);
    return portreg_get_own("ClassicNetcode", 0) ? 0 : 1;
}

void rollback_init(void)
{
    char v[16];
    InitializeCriticalSection(&g_lock);
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) { g_mode = 0; return; }
    g_mode = rb_setting();
    if (GetEnvironmentVariableA("GTA2_RUNAHEAD", v, sizeof v)) g_runahead = atoi(v) < 0 ? 0 : atoi(v) > 2 ? 2 : atoi(v);
    if (g_mode <= 0) gl_log("rollback: off, classic netcode (%s)", GetEnvironmentVariableA("GTA2_ROLLBACK", v, sizeof v) ? "GTA2_ROLLBACK" : "ClassicNetcode in gta2-settings.ini");
    smooth_init();
    rbin_init();
    if (g_mode > 0) gl_log("rollback: prediction on%s (run-ahead %d)", g_mode == 2 ? " for clients" : g_mode == 3 ? " for the host" : "", g_runahead);
    if (GetEnvironmentVariableA("GTA2_RB_PROOF", v, sizeof v) && atoi(v) > 0) g_proof = atoi(v) > 16 ? 16 : atoi(v);
    g_proof_client_only = GetEnvironmentVariableA("GTA2_RB_PROOF_CLIENT", v, sizeof v) && v[0] == '1';
    g_fw = GetEnvironmentVariableA("GTA2_RB_FRAMEWRITES", v, sizeof v) && v[0] == '1';
    g_keep_off = GetEnvironmentVariableA("GTA2_TEST_NOKEEP", v, sizeof v) && v[0] == '1';
    if (g_keep_off) gl_log("rollback: test: everything is restored, drawing-only memory too (as before 0.4.79)");
    if (g_fw) gl_log("rollback: test: memory written between ticks is listed (frame-write check)");
    wndproc_init();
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
        AIL_HOOK(AIL_set_sample_address, 12); AIL_HOOK(AIL_set_sample_type, 12); AIL_HOOK(AIL_set_sample_loop_block, 12);
        AIL_HOOK(AIL_init_sample, 4); AIL_HOOK(AIL_set_3D_sample_loop_block, 12); AIL_HOOK(AIL_set_3D_sample_float_distances, 20);
        AIL_HOOK(AIL_set_3D_sample_info, 8); AIL_HOOK(AIL_delay, 4);
        AIL_HOOK(AIL_open_stream, 12); AIL_HOOK(AIL_close_stream, 4); AIL_HOOK(AIL_start_stream, 4);
        AIL_HOOK(AIL_set_stream_volume, 8); AIL_HOOK(AIL_set_stream_loop_count, 8); AIL_HOOK(AIL_set_stream_ms_position, 8);
        AIL_HOOK(AIL_set_stream_playback_rate, 8); AIL_HOOK(AIL_stream_status, 4); AIL_HOOK(AIL_stream_volume, 4);
        AIL_HOOK(AIL_stream_playback_rate, 4); AIL_HOOK(AIL_stream_ms_position, 12);
        g_stream_old = GetEnvironmentVariableA("GTA2_TEST_OLDSTREAMS", v, sizeof v) && v[0] == '1';
        snd_init();                                      /* soundlog.c: one-shots of predicted ticks played right away, once */
        if (g_stream_old) gl_log("rollback: test: stream calls of predicted ticks are made as before 0.4.67");
        if (!real_AIL_open_stream || !real_AIL_close_stream || !real_AIL_start_stream || !real_AIL_stream_status || !real_AIL_stream_volume ||
            !real_AIL_stream_ms_position || !real_AIL_stream_playback_rate || !real_AIL_set_stream_volume || !real_AIL_set_stream_loop_count ||
            !real_AIL_set_stream_ms_position || !real_AIL_set_stream_playback_rate)
            gl_log("rollback: mss32 stream functions not all hooked");
    }
    gl_log("rollback: ownership hooks %s%s, heap %s, mss32 %s", real_VirtualAlloc ? "on" : "MISSING", g_proof ? " (proof mode)" : "",
           real_HeapCreate ? "hooked" : "MISSING", real_AIL_start_sample ? "hooked" : "not hooked");
    if (g_proof) gl_log("rollback: proof mode: %d made-up ticks run and undone before every network tick", g_proof);
}
