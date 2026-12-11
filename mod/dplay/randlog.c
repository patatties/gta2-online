/* Random draw log (finding where a network game goes out of sync): GTA2_RANDLOG=1.
 * Without the variable nothing is patched and nothing runs.
 *
 * The desync detector (syncprobe.c) says THAT two machines differ, at the next checkpoint. Nearly every difference
 * shows first in the random numbers: one machine draws one more or one less, and from there everything drifts.
 * This log has every draw with who asked for it, per game tick, so mod/test/randdiff.ps1 can name the first draw
 * that one machine made and the other did not, and the code that made it.
 *
 * gta2.exe 9.6f: every random number comes from the static CRT rand() 0x4D71F7 (holdrand at 0x595410; called
 * directly from 7 places, the rng helpers around 0x472D00, and through the jump at 0x472650). Its first five bytes
 * become a jump to our copy of it, which draws the same number and writes one line.
 *
 * <log folder>\gta2-randlog-<pid>.txt:
 *   T <tick> <state>                          a real game tick begins (tick counter, rand state before it)
 *   s <state> <ret> <ret> <ret>               a draw inside that tick: the state before it and the return addresses
 *                                             up the stack (the caller of rand first; found by a stack scan, so
 *                                             the ones after the first are a good guess, not a proof)
 *   o ...                                     a draw outside any tick (drawing, menus): must not happen in a
 *                                             network game unless rollback undoes it
 *   x ...                                     a draw on another thread than the game's
 *   E <tick> <state> <draws>                  the tick is done: state after it, draws in it
 * Ticks that rollback.c predicts and undoes are not logged. The file is flushed after every tick. */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

#define A_RAND      0x4D71F7
#define G_HOLDRAND  (*(volatile DWORD *)0x595410)
#define G_RNG       (*(BYTE *volatile *)0x5E8108)
#define TEXT_LO     0x401000u
#define TEXT_HI     0x56DBC0u
#define BUF_SIZE    (1u << 20)
#define MAX_BYTES   (1024ull << 20)

static HANDLE g_file = INVALID_HANDLE_VALUE;
static char *g_buf;
static DWORD g_used;
static unsigned long long g_written;
static int g_in_tick;
static DWORD g_tick, g_draws, g_thread;
static CRITICAL_SECTION g_cs;

static void flush(void)
{
    DWORD w;
    if (g_file != INVALID_HANDLE_VALUE && g_used) {
        WriteFile(g_file, g_buf, g_used, &w, NULL);
        g_written += g_used;
        if (g_written > MAX_BYTES) {
            static const char full[] = "full\n";
            WriteFile(g_file, full, sizeof full - 1, &w, NULL);
            CloseHandle(g_file);
            g_file = INVALID_HANDLE_VALUE;
            gl_log("randlog: the log is full (1 GB), no more draws logged");
        }
    }
    g_used = 0;
}

static char *hex(char *p, DWORD v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) *p++ = "0123456789ABCDEF"[(v >> (4 * i)) & 15];
    return p;
}

static char *dec(char *p, DWORD v)
{
    char t[12];
    int n = 0;
    do t[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *p++ = t[--n];
    return p;
}

/* is v the address right after a call instruction in gta2.exe's code? target: where a direct call goes, else 0 */
static BOOL after_call(DWORD v, DWORD *target)
{
    if (v < TEXT_LO + 8 || v >= TEXT_HI) return FALSE;
    const BYTE *b = (const BYTE *)v;
    *target = 0;
    if (b[-5] == 0xE8) { *target = v + *(const LONG *)(b - 4); return *target >= TEXT_LO && *target < TEXT_HI; }
    if (b[-2] == 0xFF && (b[-1] & 0x38) == 0x10 && (b[-1] & 0xC0) != 0x40 && (b[-1] & 0xC7) != 0x05) return TRUE;   /* call reg / [reg] */
    if (b[-3] == 0xFF && (b[-2] & 0xF8) == 0x50) return TRUE;                         /* call [reg+disp8] */
    if (b[-6] == 0xFF && ((b[-5] & 0xF8) == 0x90 || b[-5] == 0x15)) return TRUE;     /* call [reg+disp32] / [addr] */
    return FALSE;
}

/* our rand(): the same number as gta2.exe's, and a log line. Reached by a jump, so the stack is the caller's. */
static int __cdecl my_rand(void)
{
    DWORD before = G_HOLDRAND;
    DWORD state = before * 0x343FD + 0x269EC3;
    G_HOLDRAND = state;
    int r = (int)((state >> 16) & 0x7FFF);
    if (g_rb_predicting || g_file == INVALID_HANDLE_VALUE) return r;

    DWORD *sp = (DWORD *)__builtin_frame_address(0) + 1;      /* the return address of rand() */
    DWORD *top = (DWORD *)((NT_TIB *)NtCurrentTeb())->StackBase;
    DWORD ret[3] = { 0, 0, 0 }, target, prev = 0;
    int n = 0;
    for (int i = 0; i < 160 && n < 3 && sp + i < top; i++) {
        DWORD v = sp[i];
        if (!after_call(v, &target)) continue;
        /* a direct call must go to the function the frame below returned into (or to a jump to it) */
        if (n && target && !(target <= prev && prev - target < 0x4000) && *(const BYTE *)target != 0xE9) continue;
        ret[n++] = prev = v;
    }

    DWORD me = GetCurrentThreadId();
    EnterCriticalSection(&g_cs);
    if (g_file != INVALID_HANDLE_VALUE) {
        if (g_used + 64 > BUF_SIZE) flush();
        char *p = g_buf + g_used;
        *p++ = g_thread && me != g_thread ? 'x' : g_in_tick ? 's' : 'o';
        *p++ = ' '; p = hex(p, before, 8);
        for (int i = 0; i < 3; i++) { *p++ = ' '; p = hex(p, ret[i], 6); }
        *p++ = '\n';
        g_used = (DWORD)(p - g_buf);
        if (g_in_tick && me == g_thread) g_draws++;
    }
    LeaveCriticalSection(&g_cs);
    return r;
}

static void mark(char kind, DWORD tick, DWORD state, int draws)
{
    EnterCriticalSection(&g_cs);
    if (g_file != INVALID_HANDLE_VALUE) {
        if (g_used + 64 > BUF_SIZE) flush();
        char *p = g_buf + g_used;
        *p++ = kind; *p++ = ' '; p = dec(p, tick); *p++ = ' '; p = hex(p, state, 8);
        if (draws >= 0) { *p++ = ' '; p = dec(p, (DWORD)draws); }
        *p++ = '\n';
        g_used = (DWORD)(p - g_buf);
        if (kind == 'E') flush();
    }
    LeaveCriticalSection(&g_cs);
}

static void before_tick(void)
{
    if (g_rb_predicting) return;
    BYTE *rng = G_RNG;
    g_tick = rng && !IsBadReadPtr(rng, 4) ? *(DWORD *)rng : 0;
    g_thread = GetCurrentThreadId();
    g_draws = 0;
    mark('T', g_tick, G_HOLDRAND, -1);
    g_in_tick = 1;
}

static void after_tick(void)
{
    if (g_rb_predicting) return;
    g_in_tick = 0;
    mark('E', g_tick, G_HOLDRAND, (int)g_draws);
}

void randlog_init(void)
{
    char v[MAX_PATH], exe[MAX_PATH], dir[MAX_PATH], path[MAX_PATH];
    if (!GetEnvironmentVariableA("GTA2_RANDLOG", v, sizeof v) || !v[0] || v[0] == '0') return;
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;

    static const BYTE rnd[] = { 0xA1, 0x10, 0x54, 0x59, 0x00, 0x69, 0xC0, 0xFD, 0x43, 0x03, 0x00, 0x05, 0xC3, 0x9E, 0x26, 0x00,
                                0xA3, 0x10, 0x54, 0x59, 0x00, 0x33, 0xC0, 0x66, 0xA1, 0x12, 0x54, 0x59, 0x00, 0x25, 0xFF, 0x7F, 0x00, 0x00, 0xC3 };
    if (IsBadReadPtr((void *)A_RAND, sizeof rnd) || memcmp((void *)A_RAND, rnd, sizeof rnd)) { gl_log("randlog: not installed (unknown gta2.exe)"); return; }
    g_buf = VirtualAlloc(NULL, BUF_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    gl_log_dir_now(dir, sizeof dir);
    snprintf(path, sizeof path, "%s\\gta2-randlog-%lu.txt", dir, (unsigned long)GetCurrentProcessId());
    g_file = g_buf ? CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
    if (g_file == INVALID_HANDLE_VALUE) { gl_log("randlog: cannot write %s (error %lu)", path, GetLastError()); return; }
    InitializeCriticalSection(&g_cs);
    if (!tick_add(before_tick, after_tick)) { CloseHandle(g_file); g_file = INVALID_HANDLE_VALUE; return; }

    BYTE jmp[5] = { 0xE9 };
    LONG rel = (LONG)((DWORD)(ULONG_PTR)my_rand - (A_RAND + 5));
    memcpy(jmp + 1, &rel, 4);
    DWORD old;
    VirtualProtect((void *)A_RAND, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)A_RAND, jmp, 5);
    VirtualProtect((void *)A_RAND, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)A_RAND, 5);
    gl_log("randlog: every rand() draw is logged to %s", path);
}
