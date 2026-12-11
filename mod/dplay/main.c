/* gta2-online dplayx.dll: loaded by gta2.exe and GTA2 Manager instead of Windows' DirectPlay.
 *
 * - portable registry (portreg.c): settings in gta2-settings.ini in the game folder (single exe: in
 *   Documents\My Games\GTA2, see vfs.c)
 * - DirectPlay 4 replacement with LAN and Steam transports (dplay.c)
 */
#include "gta2online.h"
#include <stdio.h>
#include <stdarg.h>
#include <objbase.h>

char g_game_dir[MAX_PATH];
HMODULE g_self;
static char g_log[MAX_PATH];
static CRITICAL_SECTION g_log_lock;
static char g_proc[64];

/* Keep the log under 2 MB: past that it is cut in place to its newest ~1 MB (from a whole line on), so the lines
 * before a crash survive. Several processes write the same log (GTA2 Manager + the game, LAN tests): the file is
 * opened with full sharing; a line another process appends during the cut may be lost, nothing worse. */
#define LOG_MAX (2u << 20)
#define LOG_KEEP (1u << 20)

static void log_trim(const char *path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(h, NULL);
    char *buf = size != INVALID_FILE_SIZE && size > LOG_MAX ? HeapAlloc(GetProcessHeap(), 0, LOG_KEEP) : NULL;
    DWORD got = 0;
    if (buf && SetFilePointer(h, (LONG)(size - LOG_KEEP), NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
        ReadFile(h, buf, LOG_KEEP, &got, NULL) && got) {
        DWORD from = 0;
        while (from < got && buf[from] != '\n') from++;   /* the first whole line */
        if (from < got) from++;
        static const char head[] = "(older lines removed to keep the log under 2 MB)\r\n";
        DWORD w1 = 0, w2 = 0;
        SetFilePointer(h, 0, NULL, FILE_BEGIN);
        if (WriteFile(h, head, sizeof head - 1, &w1, NULL) && WriteFile(h, buf + from, got - from, &w2, NULL))
            SetEndOfFile(h);
    }
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    CloseHandle(h);
}

void gl_log(const char *fmt, ...)
{
    static LONG lines;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    EnterCriticalSection(&g_log_lock);
    FILE *f = fopen(g_log, "ab");
    if (f) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "%02d:%02d:%02d.%03d %s[%lu] %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                g_proc, GetCurrentProcessId(), buf);
        long size = ++lines % 64 == 0 ? ftell(f) : 0;   /* the size now and then (append mode: the end) */
        fclose(f);
        if (size > (long)LOG_MAX) log_trim(g_log);
    }
    LeaveCriticalSection(&g_log_lock);
}

/* The log normally sits next to the settings (Documents\My Games\GTA2, or the game folder). GTA2 Manager can
 * point it to another folder (setting LogFolder, e.g. a OneDrive folder so a developer can read it). */
static char g_log_dir[MAX_PATH];

const char *gl_log_default_dir(void) { return g_log_dir; }

/* the folder the log is written to right now */
void gl_log_dir_now(char *out, size_t cap)
{
    EnterCriticalSection(&g_log_lock);
    lstrcpynA(out, g_log, (int)cap);
    LeaveCriticalSection(&g_log_lock);
    char *slash = strrchr(out, '\\');
    if (slash) *slash = 0;
}

void gl_log_folder_apply(void)
{
    char dir[MAX_PATH], path[MAX_PATH];
    portreg_get_own_str("LogFolder", dir, sizeof dir);
    char t[4];                                   /* test runs keep their log in the test folder */
    if (GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1' &&
        !(GetEnvironmentVariableA("GTA2_TEST_LOGFOLDER", t, sizeof t) && t[0] == '1')) dir[0] = 0;
    size_t n = strlen(dir);
    while (n > 3 && (dir[n - 1] == '\\' || dir[n - 1] == '/')) dir[--n] = 0;
    if (n) CreateDirectoryA(dir, NULL);          /* fine if it already exists */
    DWORD at = n ? GetFileAttributesA(dir) : INVALID_FILE_ATTRIBUTES;
    if (n && at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY))
        snprintf(path, sizeof path, "%s%sgta2-online.log", dir, dir[n - 1] == '\\' ? "" : "\\");
    else {
        if (n) gl_log("log folder %s not usable, log stays here", dir);
        snprintf(path, sizeof path, "%s\\gta2-online.log", g_log_dir);
    }
    EnterCriticalSection(&g_log_lock);
    BOOL moved = _stricmp(path, g_log) != 0;
    LeaveCriticalSection(&g_log_lock);
    if (!moved) return;
    gl_log("log continues in %s", path);
    log_trim(path);
    EnterCriticalSection(&g_log_lock);
    lstrcpynA(g_log, path, sizeof g_log);
    LeaveCriticalSection(&g_log_lock);
}

/* ---------------------------------------------------------------- COM: DirectPlay objects */

static const GUID CLSID_DirectPlay_ = { 0xD1EB6D20, 0x8923, 0x11D0, { 0x9D, 0x97, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
static const GUID CLSID_DirectPlayLobby_ = { 0x2FE8F810, 0xB2A5, 0x11D0, { 0xA7, 0x87, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };


static HRESULT WINAPI (*real_CoCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);

static HRESULT WINAPI h_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID *out)
{
    /* DirectPlay comes from this DLL, never from Windows (its DirectPlay feature stays off) */
    if (IsEqualGUID(clsid, &CLSID_DirectPlay_)) return outer ? CLASS_E_NOAGGREGATION : dp_create(iid, out, FALSE);
    if (IsEqualGUID(clsid, &CLSID_DirectPlayLobby_)) return outer ? CLASS_E_NOAGGREGATION : dp_create(iid, out, TRUE);
    return real_CoCreateInstance(clsid, outer, ctx, iid, out);
}

/* ---------------------------------------------------------------- dplayx exports (see dplayx.def) */

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID i, void **out) { (void)c; (void)i; if (out) *out = NULL; return CLASS_E_CLASSNOTAVAILABLE; }
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }     /* never touches the registry */
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }
DWORD gdwDPlaySPRefCount;

/* ---------------------------------------------------------------- crash log
 * Logs access violations and other hard faults (first chance) with module + offset, then lets
 * the normal handling go on. At most 20 per process (500 with the debug log on). A fault nobody handles
 * ends the program: debuglog.c logs that ("CRASH") and, with the debug log on, writes a crash report. */

/* likely return addresses on the stack: values that point into a loaded module */
void gl_stack_scan(DWORD esp, char *line, size_t cap)
{
    int n = 0, found = 0;
    line[0] = 0;
    DWORD *sp = (DWORD *)esp;
    for (int i = 0; i < 512 && found < 24; i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
        HMODULE rm;
        char rp[MAX_PATH];
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (void *)sp[i], &rm) &&
            GetModuleFileNameA(rm, rp, sizeof rp)) {
            const char *rb = strrchr(rp, '\\') ? strrchr(rp, '\\') + 1 : rp;
            n += snprintf(line + n, cap - n, " %s+%lX", rb, (unsigned long)(sp[i] - (DWORD)rm));
            found++;
            if (n > (int)cap - 64) break;
        }
    }
}

static LONG CALLBACK fault_logger(EXCEPTION_POINTERS *ep)
{
    static LONG count;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&count) > (gl_debug_on() ? 500 : 20)) return EXCEPTION_CONTINUE_SEARCH;
    void *addr = ep->ExceptionRecord->ExceptionAddress;
    HMODULE m = NULL;
    char mod[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, addr, &m))
        GetModuleFileNameA(m, mod, sizeof mod);
    const char *base = strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod;
    CONTEXT *c = ep->ContextRecord;
    gl_log("FAULT %08lX at %p (%s+%lX) info %lX/%p  eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX esp=%08lX",
           code, addr, base, (unsigned long)((BYTE *)addr - (BYTE *)m),
           ep->ExceptionRecord->NumberParameters > 0 ? (unsigned long)ep->ExceptionRecord->ExceptionInformation[0] : 0,
           ep->ExceptionRecord->NumberParameters > 1 ? (void *)ep->ExceptionRecord->ExceptionInformation[1] : NULL,
           c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Esp);
    char line[1024];
    gl_stack_scan(c->Esp, line, sizeof line);
    gl_log("  stack:%s", line);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ---------------------------------------------------------------- entry */

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_log_lock);
        GetModuleFileNameA(inst, g_game_dir, sizeof g_game_dir);
        char *slash = strrchr(g_game_dir, '\\');
        if (slash) *slash = 0;
        const char *saves = vfs_saves_dir();      /* single exe: log and settings in Documents\My Games\GTA2 */
        lstrcpynA(g_log_dir, saves ? saves : g_game_dir, sizeof g_log_dir);
        snprintf(g_log, sizeof g_log, "%s\\gta2-online.log", g_log_dir);
        char exe[MAX_PATH];
        GetModuleFileNameA(NULL, exe, sizeof exe);
        const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
        lstrcpynA(g_proc, base, sizeof g_proc);
        log_trim(g_log);

        AddVectoredExceptionHandler(1, fault_logger);
        ses_init();
        vfs_init();
        portreg_init(saves ? saves : g_game_dir);
        gl_log_folder_apply();          /* the settings are read now: the log may go to the chosen folder */
        gl_log("gta2-online %s loaded, game folder %s", GTA2_VERSION, g_game_dir);
        debuglog_init();                /* crash handler; with the debug log on: reports, freeze watchdog */
        unlock_levels(saves ? saves : g_game_dir);
        real_CoCreateInstance = hooks_original("ole32.dll", "CoCreateInstance");
        static const HookDef com[] = { { "ole32.dll", "CoCreateInstance", (void *)h_CoCreateInstance } };
        hooks_register(com, 1);
        texup_init();                   /* before testmode_init: it decides whether DirectDraw is hooked */
        testmode_init();
        inputgate_init();               /* after testmode_init: the gate wraps the scripted test keys */
        patches_apply();
        fps_init();
        pad_init();
        keys2_init();                   /* W A S D + F and the mouse, through pad.c's input detour */
        slots_init();                   /* before syncprobe_init: slot changes run before the probe looks */
        bots_init();                    /* after slots_init: a bot decides once the tick's slot changes are in */
        syncprobe_init();
        bink_init();
        zoom_init();
        police_init();
        gameplay_init();
        crashfix_init();
        fpscounter_init();
        chat_init();
        scoreboard_init();
        tagtime_init();
        arrows_init();
        perdraw_init();
        widehud_init();
        pools_init();
        explo_init();
        pickups_init();
        persist_init();                 /* after zoom_init: kept peds need its pedestrian limit patch */
        randlog_init();                 /* tests (GTA2_RANDLOG): last, so its tick hooks sit right around the tick */
        rollback_init();                /* hooks gta2.exe imports before its CRT starts */
        managerui_init();
        lobbyui_init();
        passui_init();
        update_init();                  /* after vfs_init: never in the one-file GTA2.exe */
        hooks_apply_all();
    } else if (reason == DLL_PROCESS_DETACH) {
        debuglog_exit();                /* a clean exit */
        portreg_shutdown();
    }
    return TRUE;
}
