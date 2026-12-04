/* gta2-online dplayx.dll: loaded by gta2.exe and GTA2 Manager instead of Windows' DirectPlay.
 *
 * - portable registry (portreg.c): settings in gta2-settings.ini in the game folder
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

void gl_log(const char *fmt, ...)
{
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
        fclose(f);
    }
    LeaveCriticalSection(&g_log_lock);
}

/* ---------------------------------------------------------------- COM: DirectPlay objects */

static const GUID CLSID_DirectPlay_ = { 0xD1EB6D20, 0x8923, 0x11D0, { 0x9D, 0x97, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
static const GUID CLSID_DirectPlayLobby_ = { 0x2FE8F810, 0xB2A5, 0x11D0, { 0xA7, 0x87, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };

static void guid_str(REFGUID g, char *out)
{
    sprintf(out, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3,
            g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}

#define DPERR_UNAVAILABLE ((HRESULT)0x8877021C)

static HRESULT WINAPI (*real_CoCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);

static HRESULT WINAPI h_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID *out)
{
    if (IsEqualGUID(clsid, &CLSID_DirectPlay_) || IsEqualGUID(clsid, &CLSID_DirectPlayLobby_)) {
        char c[40], i[40];
        guid_str(clsid, c); guid_str(iid, i);
        gl_log("CoCreateInstance %s %s -> not available yet", c, i);
        if (out) *out = NULL;
        return REGDB_E_CLASSNOTREG;
    }
    return real_CoCreateInstance(clsid, outer, ctx, iid, out);
}

/* ---------------------------------------------------------------- dplayx exports (see dplayx.def) */

HRESULT WINAPI DirectPlayCreate(GUID *sp, void **out, IUnknown *outer)
{
    (void)sp; (void)outer;
    gl_log("DirectPlayCreate -> not available yet");
    if (out) *out = NULL;
    return DPERR_UNAVAILABLE;
}

HRESULT WINAPI DirectPlayLobbyCreateA(GUID *sp, void **out, IUnknown *outer, void *data, DWORD size)
{
    (void)sp; (void)outer; (void)data; (void)size;
    gl_log("DirectPlayLobbyCreateA -> not available yet");
    if (out) *out = NULL;
    return DPERR_UNAVAILABLE;
}

HRESULT WINAPI DirectPlayLobbyCreateW(GUID *sp, void **out, IUnknown *outer, void *data, DWORD size)
{
    (void)sp; (void)outer; (void)data; (void)size;
    gl_log("DirectPlayLobbyCreateW -> not available yet");
    if (out) *out = NULL;
    return DPERR_UNAVAILABLE;
}

HRESULT WINAPI DirectPlayEnumerateA(void *cb, void *ctx) { (void)cb; (void)ctx; return DPERR_UNAVAILABLE; }
HRESULT WINAPI DirectPlayEnumerateW(void *cb, void *ctx) { (void)cb; (void)ctx; return DPERR_UNAVAILABLE; }
HRESULT WINAPI DirectPlayEnumerate(void *cb, void *ctx) { (void)cb; (void)ctx; return DPERR_UNAVAILABLE; }
HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID i, void **out) { (void)c; (void)i; if (out) *out = NULL; return CLASS_E_CLASSNOTAVAILABLE; }
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }     /* never touches the registry */
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }
DWORD gdwDPlaySPRefCount;

/* ---------------------------------------------------------------- crash log
 * Logs access violations and other hard faults (first chance) with module + offset, then lets
 * the normal handling go on. At most 20 per process. */
static LONG CALLBACK fault_logger(EXCEPTION_POINTERS *ep)
{
    static LONG count;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&count) > 20) return EXCEPTION_CONTINUE_SEARCH;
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
    /* likely return addresses on the stack: values that point into a loaded module */
    char line[1024];
    int n = 0, found = 0;
    DWORD *sp = (DWORD *)c->Esp;
    for (int i = 0; i < 512 && found < 24; i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) break;
        HMODULE rm;
        char rp[MAX_PATH];
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (void *)sp[i], &rm) &&
            GetModuleFileNameA(rm, rp, sizeof rp)) {
            const char *rb = strrchr(rp, '\\') ? strrchr(rp, '\\') + 1 : rp;
            n += snprintf(line + n, sizeof line - n, " %s+%lX", rb, (unsigned long)(sp[i] - (DWORD)rm));
            found++;
            if (n > (int)sizeof line - 64) break;
        }
    }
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
        snprintf(g_log, sizeof g_log, "%s\\gta2-online.log", g_game_dir);
        char exe[MAX_PATH];
        GetModuleFileNameA(NULL, exe, sizeof exe);
        const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
        lstrcpynA(g_proc, base, sizeof g_proc);
        WIN32_FILE_ATTRIBUTE_DATA fa;              /* keep the log small */
        if (GetFileAttributesExA(g_log, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 2u << 20) DeleteFileA(g_log);
        gl_log("gta2-online %s loaded, game folder %s", GTA2_VERSION, g_game_dir);

        AddVectoredExceptionHandler(1, fault_logger);
        portreg_init(g_game_dir);
        real_CoCreateInstance = hooks_original("ole32.dll", "CoCreateInstance");
        static const HookDef com[] = { { "ole32.dll", "CoCreateInstance", (void *)h_CoCreateInstance } };
        hooks_register(com, 1);
        testmode_init();
        patches_apply();
        managerui_init();
        hooks_apply_all();
    } else if (reason == DLL_PROCESS_DETACH) {
        portreg_shutdown();
    }
    return TRUE;
}
