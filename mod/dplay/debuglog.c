/* Debug log: crash reports, minidumps and freeze detection.
 *
 * GTA2 Manager > Welcome > Log file > "Debug log (crash reports)" (setting DebugLog in our key, off by default;
 * GTA2_DEBUGLOG=1 turns it on too). Read once when the DLL loads, so it counts from the next start.
 *
 * Always (also with the switch off): a crash that ends the program (an exception nobody handles) gets a
 * "CRASH" line in gta2-online.log, after the FAULT line and stack scan of main.c's fault logger.
 *
 * With the debug log on, also:
 *  - a crash report (crashes\crash-<exe>-<date>.txt next to gta2-online.log): exception, registers, the call
 *    chain (frame pointers) and a stack scan, every loaded module, the last lines of the log; plus a minidump
 *    (.dmp, dbghelp from System32) that a debugger opens. The newest 5 reports are kept.
 *  - freeze detection: when the main window has not answered for 15 s (IsHungAppWindow) the main thread's place
 *    and stack go into the log ("HANG"), with a report and a minidump; once per freeze, "hang over" when it ends.
 *  - an exit check: a run that ended without a clean exit (killed, power loss, or a crash past every handler)
 *    is reported at the next start of the same program.
 *  - system information at start and a health line every minute (memory, handles, threads), every hard fault
 *    in the log (not only the first 20).
 *
 * Test helpers (GTA2_TEST=1 only): GTA2_TEST_CRASH=<s> makes the game thread fault <s> seconds after the first
 * game tick, GTA2_TEST_HANG=<s> makes it sleep 15 s at that point.
 */
#include "gta2online.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <dbghelp.h>

static BOOL g_on;
static DWORD g_main_tid;
static HANDLE g_main_thread;
static char g_exe[64];                  /* gta2.exe / gta2 manager.exe, as in the log */
static LPTOP_LEVEL_EXCEPTION_FILTER g_next_filter;
static LPTOP_LEVEL_EXCEPTION_FILTER (WINAPI *real_SetUnhandledExceptionFilter)(LPTOP_LEVEL_EXCEPTION_FILTER);
static char g_marker[MAX_PATH];
static int g_hang_secs;                 /* hang report: how long the window has not answered */

BOOL gl_debug_on(void) { return g_on; }

void gl_dbg(const char *fmt, ...)
{
    if (!g_on) return;
    char buf[1900];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    gl_log("debug: %s", buf);
}

/* ---------------------------------------------------------------- the last log lines, for crash reports */

#define RING_N 48
#define RING_W 240
static char g_ring[RING_N][RING_W];
static volatile LONG g_ring_at;

void debuglog_ring(const char *line)
{
    if (!g_on) return;
    LONG i = InterlockedIncrement(&g_ring_at) - 1;
    lstrcpynA(g_ring[i % RING_N], line, RING_W);
}

/* ---------------------------------------------------------------- files */

static void crash_dir(char *out, size_t cap)
{
    char dir[MAX_PATH];
    gl_log_dir_now(dir, sizeof dir);
    snprintf(out, cap, "%s\\crashes", dir);
    CreateDirectoryA(out, NULL);
}

/* keep the newest few reports: names carry the date, so the alphabetical first is the oldest */
static void prune(const char *dir, const char *pattern, int keep)
{
    char find[MAX_PATH], names[64][MAX_PATH];
    int n = 0;
    snprintf(find, sizeof find, "%s\\%s", dir, pattern);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(find, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { if (n < 64) lstrcpynA(names[n++], fd.cFileName, MAX_PATH); } while (FindNextFileA(h, &fd));
    FindClose(h);
    while (n > keep) {
        int oldest = 0;
        for (int i = 1; i < n; i++) if (lstrcmpiA(names[i], names[oldest]) < 0) oldest = i;
        char p[MAX_PATH];
        snprintf(p, sizeof p, "%s\\%s", dir, names[oldest]);
        DeleteFileA(p);
        lstrcpynA(names[oldest], names[--n], MAX_PATH);
    }
}

static const char *code_name(DWORD c)
{
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "float divide by zero";
    case EXCEPTION_FLT_INVALID_OPERATION: return "float invalid operation";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misalignment";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xE06D7363: return "C++ exception";
    case 0xC0000409: return "stack buffer overrun / fast fail";
    case 0xC0000374: return "heap corruption";
    }
    return "exception";
}

/* "module+offset" for an address */
static void where(const void *addr, char *out, size_t cap)
{
    HMODULE m = NULL;
    char p[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, addr, &m) &&
        GetModuleFileNameA(m, p, sizeof p)) {
        const char *b = strrchr(p, '\\') ? strrchr(p, '\\') + 1 : p;
        snprintf(out, cap, "%s+%lX", b, (unsigned long)((const BYTE *)addr - (const BYTE *)m));
    } else snprintf(out, cap, "%p", addr);
}

static BOOL readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return FALSE;
    return (const BYTE *)p + n <= (const BYTE *)mbi.BaseAddress + mbi.RegionSize;
}

/* the call chain through saved frame pointers (gta2.exe and most DLLs keep ebp frames) */
static void frame_chain(FILE *f, const CONTEXT *c)
{
    DWORD *fp = (DWORD *)c->Ebp;
    char w[MAX_PATH + 16];
    for (int i = 0; i < 32; i++) {
        if (!fp || ((DWORD)fp & 3) || !readable(fp, 8) || (DWORD)fp < c->Esp) break;
        DWORD ret = fp[1];
        if (!ret) break;
        where((void *)ret, w, sizeof w);
        fprintf(f, "  #%-2d %08lX %s\r\n", i + 1, ret, w);
        DWORD *up = (DWORD *)fp[0];
        if (up <= fp) break;
        fp = up;
    }
}

static void modules(FILE *f)
{
    HMODULE mods[256];
    DWORD need = 0;
    BOOL (WINAPI *enum_mods)(HANDLE, HMODULE *, DWORD, DWORD *) =
        (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules");
    if (!enum_mods || !enum_mods(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    int n = (int)(need / sizeof *mods);
    if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
        char p[MAX_PATH] = "?";
        GetModuleFileNameA(mods[i], p, sizeof p);
        BYTE *b = (BYTE *)mods[i];
        IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
        fprintf(f, "  %08lX %08lX %08lX %s\r\n", (DWORD)b, nt->OptionalHeader.SizeOfImage, nt->FileHeader.TimeDateStamp, p);
    }
}

typedef BOOL (WINAPI *MiniDumpWriteDump_t)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                           PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

static BOOL write_dump(const char *path, EXCEPTION_POINTERS *ep, DWORD tid)
{
    char sys[MAX_PATH], p[MAX_PATH];
    GetSystemDirectoryA(sys, sizeof sys);
    snprintf(p, sizeof p, "%s\\dbghelp.dll", sys);   /* never a dbghelp.dll from the game folder */
    HMODULE dh = LoadLibraryA(p);
    MiniDumpWriteDump_t mdw = dh ? (MiniDumpWriteDump_t)GetProcAddress(dh, "MiniDumpWriteDump") : NULL;
    if (!mdw) return FALSE;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    MINIDUMP_EXCEPTION_INFORMATION mei = { tid, ep, FALSE };
    BOOL ok = mdw(GetCurrentProcess(), GetCurrentProcessId(), f,
                  MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithUnloadedModules |
                  MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo,
                  ep ? &mei : NULL, NULL, NULL);
    CloseHandle(f);
    if (!ok) DeleteFileA(path);
    return ok;
}

/* ---------------------------------------------------------------- crash / hang reports */

typedef struct {
    const char *kind;                   /* "crash" or "hang" */
    EXCEPTION_POINTERS *ep;             /* crash: the exception; hang: NULL */
    CONTEXT *ctx;                       /* the thread's registers */
    DWORD tid;
    char txt[MAX_PATH], dmp[MAX_PATH];
    BOOL dump_ok;
} Report;

static void report_write(Report *r)
{
    char dir[MAX_PATH], stamp[32];
    crash_dir(dir, sizeof dir);
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    char exe[64];
    lstrcpynA(exe, g_exe, sizeof exe);
    for (char *s = exe; *s; s++) if (*s == ' ' || *s == '.') *s = '-';
    snprintf(r->txt, sizeof r->txt, "%s\\%s-%s-%s-%lu.txt", dir, r->kind, exe, stamp, GetCurrentProcessId());
    snprintf(r->dmp, sizeof r->dmp, "%s\\%s-%s-%s-%lu.dmp", dir, r->kind, exe, stamp, GetCurrentProcessId());

    FILE *f = fopen(r->txt, "wb");
    if (f) {
        fprintf(f, "gta2-online %s %s report, %s (pid %lu, thread %lu%s)\r\n", GTA2_VERSION, r->kind, g_exe,
                GetCurrentProcessId(), r->tid, r->tid == g_main_tid ? ", main thread" : "");
        fprintf(f, "time %04d-%02d-%02d %02d:%02d:%02d\r\n\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        char w[MAX_PATH + 16];
        if (r->ep) {
            EXCEPTION_RECORD *er = r->ep->ExceptionRecord;
            where(er->ExceptionAddress, w, sizeof w);
            fprintf(f, "exception %08lX (%s) at %p %s\r\n", er->ExceptionCode, code_name(er->ExceptionCode), er->ExceptionAddress, w);
            if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
                fprintf(f, "  %s address %p\r\n", er->ExceptionInformation[0] == 0 ? "reading" :
                        er->ExceptionInformation[0] == 8 ? "executing" : "writing", (void *)er->ExceptionInformation[1]);
        } else {
            where((void *)r->ctx->Eip, w, sizeof w);
            fprintf(f, "the main window did not answer for %d s; main thread at %08lX %s\r\n", g_hang_secs, r->ctx->Eip, w);
        }
        CONTEXT *c = r->ctx;
        fprintf(f, "\r\nregisters\r\n  eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX\r\n"
                   "  eip=%08lX esp=%08lX ebp=%08lX eflags=%08lX\r\n",
                c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Eip, c->Esp, c->Ebp, c->EFlags);
        fprintf(f, "\r\ncall chain (frame pointers)\r\n");
        frame_chain(f, c);
        char scan[1024];
        gl_stack_scan(c->Esp, scan, sizeof scan);
        fprintf(f, "\r\nstack scan (values that point into modules)\r\n %s\r\n", scan);
        fprintf(f, "\r\nmodules (base size timestamp path)\r\n");
        modules(f);
        fprintf(f, "\r\nlast log lines\r\n");
        LONG end = g_ring_at, start = end > RING_N ? end - RING_N : 0;
        for (LONG i = start; i < end; i++) fprintf(f, "  %s\r\n", g_ring[i % RING_N]);
        fclose(f);
    }
    r->dump_ok = write_dump(r->dmp, r->ep, r->tid);
    prune(dir, "*.txt", 5);
    prune(dir, "*.dmp", 5);
}

static DWORD WINAPI report_thread(void *p) { report_write((Report *)p); return 0; }

/* the crashing thread may have no stack left (stack overflow): the report is written by a new thread */
static void report(Report *r)
{
    HANDLE h = CreateThread(NULL, 256 * 1024, report_thread, r, 0, NULL);
    if (h) { WaitForSingleObject(h, 60000); CloseHandle(h); }
    else report_write(r);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    EXCEPTION_RECORD *er = ep->ExceptionRecord;
    char w[MAX_PATH + 16];
    where(er->ExceptionAddress, w, sizeof w);
    gl_log("CRASH: %s %08lX at %s in thread %lu%s; %s stops", code_name(er->ExceptionCode), er->ExceptionCode, w,
           GetCurrentThreadId(), GetCurrentThreadId() == g_main_tid ? " (main)" : "", g_exe);
    if (g_on) {
        Report r = { "crash", ep, ep->ContextRecord, GetCurrentThreadId() };
        report(&r);
        gl_log("crash report %s%s", r.txt, r.dump_ok ? " (+ .dmp)" : " (no minidump)");
    } else gl_log("(switch on the debug log in GTA2 Manager > Welcome > Log file for a crash report)");
    if (g_marker[0]) DeleteFileA(g_marker);    /* reported here: no "no clean exit" at the next start */
    return g_next_filter ? g_next_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

/* the game's C runtime installs its own filter at start: it goes behind ours instead of replacing it */
static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI h_SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER fn)
{
    LPTOP_LEVEL_EXCEPTION_FILTER prev = g_next_filter;
    if (fn != crash_filter) g_next_filter = fn;
    return prev;
}

/* ---------------------------------------------------------------- freeze watchdog and health line */

static HWND main_window(void)
{
    HWND found = NULL;
    for (HWND w = GetTopWindow(NULL); w; w = GetWindow(w, GW_HWNDNEXT)) {
        DWORD tid = GetWindowThreadProcessId(w, NULL);
        if (tid == g_main_tid && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) { found = w; break; }
    }
    return found;
}

static void hang_report(int secs)
{
    if (!g_main_thread) return;
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.ContextFlags = CONTEXT_FULL;
    if (SuspendThread(g_main_thread) == (DWORD)-1) return;
    BOOL ok = GetThreadContext(g_main_thread, &c);
    ResumeThread(g_main_thread);        /* before any call that may take a lock the main thread holds */
    if (!ok) return;
    char w[MAX_PATH + 16] = "?", scan[1024] = "";
    where((void *)c.Eip, w, sizeof w);  /* a frozen thread stays where it is */
    gl_stack_scan(c.Esp, scan, sizeof scan);
    gl_log("HANG: %s's window has not answered for %d s; main thread at %08lX %s", g_exe, secs, c.Eip, w);
    gl_log("  stack:%s", scan);
    g_hang_secs = secs;
    Report r = { "hang", NULL, &c, g_main_tid };
    report_write(&r);
    gl_log("hang report %s%s", r.txt, r.dump_ok ? " (+ .dmp)" : " (no minidump)");
}

static void health(void)
{
    typedef struct { DWORD cb, faults; SIZE_T peak_ws, ws, a, b, c, d, pagefile, peak_pagefile; } PMC;
    BOOL (WINAPI *pmi)(HANDLE, PMC *, DWORD) =
        (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
    PMC m = { sizeof m };
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    if (pmi && pmi(GetCurrentProcess(), &m, sizeof m))
        gl_dbg("health: memory %lu MB (peak %lu MB), private %lu MB, handles %lu",
               (unsigned long)(m.ws >> 20), (unsigned long)(m.peak_ws >> 20), (unsigned long)(m.pagefile >> 20), handles);
}

static DWORD WINAPI watchdog(void *p)
{
    (void)p;
    int hung = 0, reported = 0, tick = 0;
    for (;;) {
        Sleep(1000);
        if (++tick % 60 == 0) health();
        HWND w = main_window();
        if (w && IsHungAppWindow(w)) {
            if (++hung >= 10 && !reported) { reported = 1; hang_report(hung + 5); }   /* Windows calls it hung after 5 s */
        } else {
            if (reported) gl_log("hang over: %s answers again after about %d s", g_exe, hung + 5);
            hung = reported = 0;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- exit check */

/* a marker per running process in the crashes folder; a clean exit deletes it. A marker of the same program
 * whose process is gone means that run ended without a clean exit. */
static void exit_check(void)
{
    char dir[MAX_PATH], find[MAX_PATH], exe[64];
    crash_dir(dir, sizeof dir);
    lstrcpynA(exe, g_exe, sizeof exe);
    for (char *s = exe; *s; s++) if (*s == ' ' || *s == '.') *s = '-';
    snprintf(find, sizeof find, "%s\\running-%s-*.txt", dir, exe);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(find, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            unsigned long pid = strtoul(fd.cFileName + strlen("running-") + strlen(exe) + 1, NULL, 10);
            HANDLE ph = pid ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
            BOOL alive = FALSE;
            if (ph) {
                char img[MAX_PATH];
                DWORD n = sizeof img;
                alive = WaitForSingleObject(ph, 0) == WAIT_TIMEOUT && QueryFullProcessImageNameA(ph, 0, img, &n) &&
                        strstr(img, ".exe") != NULL;
                CloseHandle(ph);
            }
            if (alive) continue;
            char p[MAX_PATH], when[64] = "?";
            snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            FILE *f = fopen(p, "rb");
            if (f) { if (!fgets(when, sizeof when, f)) when[0] = 0; fclose(f); }
            gl_log("debug: the run of %s started %s (pid %lu) ended without a clean exit (killed, power off, or a crash "
                   "past every handler)", g_exe, when, pid);
            DeleteFileA(p);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    snprintf(g_marker, sizeof g_marker, "%s\\running-%s-%lu.txt", dir, exe, GetCurrentProcessId());
    FILE *f = fopen(g_marker, "wb");
    if (f) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        fclose(f);
    } else g_marker[0] = 0;
}

void debuglog_exit(void)
{
    if (g_marker[0]) DeleteFileA(g_marker);
    g_marker[0] = 0;
}

/* ---------------------------------------------------------------- system information */

static void sysinfo(void)
{
    OSVERSIONINFOW v = { sizeof v };
    LONG (WINAPI *rtl)(OSVERSIONINFOW *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    if (rtl) rtl(&v);
    MEMORYSTATUSEX ms = { sizeof ms };
    GlobalMemoryStatusEx(&ms);
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    gl_dbg("debug log on: Windows %lu.%lu build %lu, %lu CPUs, %llu MB RAM (%llu MB free), screen %dx%d",
           v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, si.dwNumberOfProcessors,
           (unsigned long long)(ms.ullTotalPhys >> 20), (unsigned long long)(ms.ullAvailPhys >> 20),
           GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    char cmd[512];
    lstrcpynA(cmd, GetCommandLineA(), sizeof cmd);
    gl_dbg("command line: %s", cmd);
}

/* ---------------------------------------------------------------- test helpers */

static DWORD g_test_delay, g_test_at, g_test_hang;   /* g_test_at: tick count when it happens, 0 not yet set */
static void test_tick(void)
{
    if (!g_test_delay) return;
    if (!g_test_at) { g_test_at = GetTickCount() + g_test_delay; return; }   /* the clock starts at the first tick */
    if ((LONG)(GetTickCount() - g_test_at) < 0) return;
    g_test_delay = 0;
    if (g_test_hang) {
        gl_log("test: game thread sleeps 15 s (GTA2_TEST_HANG)");
        Sleep(15000);
        gl_log("test: game thread awake again");
        return;
    }
    gl_log("test: game thread faults now (GTA2_TEST_CRASH)");
    *(volatile DWORD *)(ULONG_PTR)0x10 = 0;
}

static void test_init(void)
{
    char v[16];
    if (!GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) || v[0] != '1') return;
    DWORD s = 0;
    if (GetEnvironmentVariableA("GTA2_TEST_CRASH", v, sizeof v)) s = (DWORD)atoi(v);
    else if (GetEnvironmentVariableA("GTA2_TEST_HANG", v, sizeof v)) { s = (DWORD)atoi(v); g_test_hang = 1; }
    if (!s || _stricmp(g_exe, "gta2.exe") != 0) return;
    g_test_delay = s * 1000;
    tick_add(test_tick, NULL);
}

/* ---------------------------------------------------------------- start */

void debuglog_init(void)
{
    char exe[MAX_PATH], v[8];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    lstrcpynA(g_exe, base, sizeof g_exe);
    CharLowerA(g_exe);
    g_on = portreg_get_own("DebugLog", 0) != 0;
    if (GetEnvironmentVariableA("GTA2_DEBUGLOG", v, sizeof v)) g_on = v[0] == '1';

    /* DllMain runs in the program's main thread (dplayx.dll is a static import) */
    g_main_tid = GetCurrentThreadId();
    g_main_thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_main_tid);

    real_SetUnhandledExceptionFilter = hooks_original("kernel32.dll", "SetUnhandledExceptionFilter");
    if (!real_SetUnhandledExceptionFilter) real_SetUnhandledExceptionFilter = SetUnhandledExceptionFilter;
    g_next_filter = real_SetUnhandledExceptionFilter(crash_filter);
    static const HookDef h[] = { { "kernel32.dll", "SetUnhandledExceptionFilter", (void *)h_SetUnhandledExceptionFilter } };
    hooks_register(h, 1);

    test_init();
    if (!g_on) return;
    sysinfo();
    exit_check();
    if (_stricmp(g_exe, "gta2.exe") != 0) return;    /* the freeze watchdog only in the game itself */
    HANDLE t = CreateThread(NULL, 64 * 1024, watchdog, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
