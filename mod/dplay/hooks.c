/* Import address table hooks.
 *
 * Only modules that live in the game folder are patched (gta2.exe, GTA2 Manager, d3ddll.dll,
 * dmavideo.dll, ...). Modules loaded later through LoadLibrary are patched right after they load.
 */
#include "gta2online.h"
#include <psapi.h>
#include <string.h>

#define MAX_HOOKS 128
static HookDef g_hooks[MAX_HOOKS];
static int g_count;
static CRITICAL_SECTION g_lock;
static BOOL g_init;

static HMODULE (WINAPI *real_LoadLibraryA)(LPCSTR);
static HMODULE (WINAPI *real_LoadLibraryExA)(LPCSTR, HANDLE, DWORD);

void *hooks_original(const char *dll, const char *func)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryA(dll);
    return m ? (void *)GetProcAddress(m, func) : NULL;
}

/* 0 = not ours, 1 = game module, 2 = dgVoodoo (DDraw.dll, D3DImm.dll), 3 = RTX mod (gta2dx9*.dll) */
static int in_game_dir(HMODULE m)
{
    char path[MAX_PATH];
    if (!GetModuleFileNameA(m, path, sizeof path)) return FALSE;
    size_t n = strlen(g_game_dir);
    if (_strnicmp(path, g_game_dir, n) || path[n] != '\\' || strchr(path + n + 1, '\\')) return FALSE;
    const char *leaf = path + n + 1;
    /* dgVoodoo subclasses the game window itself: it only gets the hooks marked .dgvoodoo */
    if (!_stricmp(leaf, "ddraw.dll") || !_stricmp(leaf, "d3dimm.dll")) return 2;
    /* RTX mode (rtx.c): the mod's renderer and video device read their own files beside gta2.exe and get
       only the hooks marked .rtx; RTX Remix (d3d9.dll) is never touched */
    if (!_strnicmp(leaf, "gta2dx9", 7)) return 3;
    if (!_stricmp(leaf, "d3d9.dll")) return 0;
    return 1;
}

static void patch_module(HMODULE m, int kind)
{
    BYTE *base = (BYTE *)m;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress) return;
    for (IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress); imp->Name; imp++) {
        const char *dll = (const char *)(base + imp->Name);
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (int h = 0; h < g_count; h++) {
            if (_stricmp(dll, g_hooks[h].dll)) continue;
            if (kind == 1 && g_hooks[h].rtx == 2) continue;
            if (kind == 2 && !g_hooks[h].dgvoodoo) continue;
            if (kind == 3 && !g_hooks[h].rtx) continue;
            void *target = hooks_original(g_hooks[h].dll, g_hooks[h].func);
            if (!target) continue;
            for (IMAGE_THUNK_DATA *t = iat; t->u1.Function; t++) {
                if ((void *)t->u1.Function != target) continue;
                DWORD old;
                VirtualProtect(&t->u1.Function, sizeof t->u1.Function, PAGE_READWRITE, &old);
                t->u1.Function = (ULONG_PTR)g_hooks[h].hook;
                VirtualProtect(&t->u1.Function, sizeof t->u1.Function, old, &old);
            }
        }
    }
}

void hooks_apply_all(void)
{
    EnterCriticalSection(&g_lock);
    static HMODULE mods[1024];
    DWORD need = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
        DWORD n = need / sizeof *mods;
        if (n > 1024) n = 1024;
        for (DWORD i = 0; i < n; i++)
        {
            int kind = mods[i] != g_self ? in_game_dir(mods[i]) : 0;
            if (kind) patch_module(mods[i], kind);
        }
    }
    LeaveCriticalSection(&g_lock);
}

static HMODULE WINAPI h_LoadLibraryA(LPCSTR name)
{
    HMODULE m = real_LoadLibraryA(name);
    if (m) hooks_apply_all();
    return m;
}

static HMODULE WINAPI h_LoadLibraryExA(LPCSTR name, HANDLE f, DWORD flags)
{
    HMODULE m = real_LoadLibraryExA(name, f, flags);
    if (m && !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE | 0x40))) hooks_apply_all();
    return m;
}

void hooks_register(const HookDef *defs, int count)
{
    if (!g_init) {
        g_init = TRUE;
        InitializeCriticalSection(&g_lock);
        real_LoadLibraryA = hooks_original("kernel32.dll", "LoadLibraryA");
        real_LoadLibraryExA = hooks_original("kernel32.dll", "LoadLibraryExA");
        g_hooks[g_count++] = (HookDef){ "kernel32.dll", "LoadLibraryA", (void *)h_LoadLibraryA };
        g_hooks[g_count++] = (HookDef){ "kernel32.dll", "LoadLibraryExA", (void *)h_LoadLibraryExA };
    }
    for (int i = 0; i < count && g_count < MAX_HOOKS; i++) g_hooks[g_count++] = defs[i];
}
