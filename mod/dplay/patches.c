/* Code patches applied in memory when the game starts; the files on disk stay as Rockstar shipped
 * them. Every patch checks the original bytes first and is skipped (and logged) when they differ. */
#include "gta2online.h"
#include <string.h>
#include <mmsystem.h>   /* timeBeginPeriod */

typedef struct {
    const char *exe;             /* process the patch belongs to */
    DWORD va;                    /* address in the exe image (base 0x400000, never relocated) */
    const char *orig, *repl;     /* bytes as hex */
    const char *why;
} Patch;

static const Patch g_patches[] = {
    /* GTA2 Manager lists only exact 4:3 modes (height/width == 0.75); widescreen modes were dropped.
     * Both checks (count + fill) become NOPs; the 640x480 minimum stays. */
    { "gta2 manager.exe", 0x409150, "7A01", "9090", "resolution list: allow widescreen (count)" },
    { "gta2 manager.exe", 0x4091CA, "7A41", "9090", "resolution list: allow widescreen (fill)" },
};

static int unhex(const char *s, BYTE *out)
{
    int n = 0;
    for (; s[0] && s[1]; s += 2) {
        char b[3] = { s[0], s[1], 0 };
        out[n++] = (BYTE)strtoul(b, NULL, 16);
    }
    return n;
}

/* GTA2 Manager: the widescreen patches are in place (this process) */
BOOL patches_widescreen(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    return !_stricmp(base, "gta2 manager.exe") && !memcmp((void *)0x409150, "\x90\x90", 2) && !memcmp((void *)0x4091CA, "\x90\x90", 2);
}

void patches_apply(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    /* GTA2 never sets the Windows timer to 1 ms: with the default 15.6 ms steps its 33 ms frames took up to
     * 47 ms (about 21 fps; a network game measured ~24 ticks/s). 1 ms timer while the game runs. */
    if (!_stricmp(base, "gta2.exe")) timeBeginPeriod(1);
    for (size_t i = 0; i < sizeof g_patches / sizeof *g_patches; i++) {
        const Patch *p = &g_patches[i];
        if (_stricmp(base, p->exe)) continue;
        BYTE orig[64], repl[64];
        int n = unhex(p->orig, orig);
        if (unhex(p->repl, repl) != n) continue;
        BYTE *at = (BYTE *)(ULONG_PTR)p->va;
        if (memcmp(at, orig, n)) { gl_log("patch skipped (bytes differ): %s", p->why); continue; }
        DWORD old;
        VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
        memcpy(at, repl, n);
        VirtualProtect(at, n, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, n);
    }
}

