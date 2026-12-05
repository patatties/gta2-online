/* Screen size and color depth questions of gta2.exe and binkw32.dll (intro movie).
 *
 * - The Bink player draws the movie straight into the DirectDraw primary surface the game gives it, and
 *   centers it with the screen size from GetSystemMetrics / GetDeviceCaps: the real desktop (e.g.
 *   3440x1440). In fullscreen the primary surface is the game's mode (e.g. 1920x1080), so the movie was
 *   written past its end and the game crashed (binkw32.dll+E7C8). Bink now gets the size and depth of
 *   that primary surface.
 * - GTA2 allows window mode only on a 16-bit desktop (GetDeviceCaps(BITSPIXEL) == 16, see readme.txt);
 *   every modern desktop is 32-bit, so windowed games fell back to fullscreen. gta2.exe is told 16 bit;
 *   dgVoodoo draws the game's 16-bit image in a 32-bit window without problems.
 */
#include "gta2online.h"
#include <string.h>

static HMODULE g_bink, g_exe;
static void *g_primary;                       /* IDirectDrawSurface the game gave Bink */

typedef HRESULT (WINAPI *GetDesc_t)(void *, void *);

/* size and depth of the primary surface; FALSE when unknown */
static BOOL primary_mode(int *w, int *h, int *bits)
{
    if (!g_primary) return FALSE;
    DWORD desc[27] = { sizeof desc };          /* DDSURFACEDESC: size, flags, height, width, pitch, ... bit count at [21] */
    if (FAILED(((GetDesc_t)(*(void ***)g_primary)[22])(g_primary, desc)) || !desc[3]) return FALSE;
    *w = (int)desc[3]; *h = (int)desc[2]; *bits = (int)desc[21];
    return TRUE;
}

static HMODULE caller_module(void *ret)
{
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, ret, &m);
    return m;
}

static int WINAPI h_GetDeviceCaps(HDC dc, int index)
{
    int r = GetDeviceCaps(dc, index);
    HMODULE from = caller_module(__builtin_return_address(0));
    int w, h, bits;
    if (from == g_bink && primary_mode(&w, &h, &bits)) {
        if (index == HORZRES) return w;
        if (index == VERTRES) return h;
        if (index == BITSPIXEL) return bits;
    }
    if (from == g_exe && index == BITSPIXEL && r > 16) return 16;
    return r;
}

static int WINAPI h_GetSystemMetrics(int index)
{
    int w, h, bits;
    if ((index == SM_CXSCREEN || index == SM_CYSCREEN) && caller_module(__builtin_return_address(0)) == g_bink && primary_mode(&w, &h, &bits))
        return index == SM_CXSCREEN ? w : h;
    return GetSystemMetrics(index);
}

static int (WINAPI *real_SetDDPrimary)(void *);
static int WINAPI h_SetDDPrimary(void *surf)
{
    g_primary = surf;
    int w = 0, h = 0, bits = 0;
    primary_mode(&w, &h, &bits);
    gl_log("bink: movie on a %dx%d %d-bit screen", w, h, bits);
    return real_SetDDPrimary(surf);
}

/* BINKBUFFER (Bink 1.x), the fields used here */
enum { BB_WIDTH = 0, BB_HEIGHT = 1, BB_BUFFER = 5, BB_PITCH = 6, BB_SCREENW = 9, BB_SCREENH = 10, BB_DESTX = 20, BB_DESTY = 21 };

/* gta2.exe locks the Bink buffer and copies each frame to buf->Buffer. Bink points that into the primary
 * surface at (destx, desty); if that does not fit on the screen, the movie goes to the screen's center. */
static int (WINAPI *real_BufferLock)(DWORD *);
static int WINAPI h_BufferLock(DWORD *b)
{
    int r = real_BufferLock(b);
    int w, h, bits;
    if (r && b && b[BB_BUFFER] && primary_mode(&w, &h, &bits) && bits >= 8) {
        int bpp = bits / 8;
        int dx = (int)b[BB_DESTX], dy = (int)b[BB_DESTY], bw = (int)b[BB_WIDTH], bh = (int)b[BB_HEIGHT];
        long pitch = (long)b[BB_PITCH];
        static int logged;
        if (!logged++)
            gl_log("bink: frame at %d,%d (%dx%d) on a %dx%d screen, pitch %ld, screen size Bink uses %lux%lu",
                   dx, dy, bw, bh, w, h, pitch, b[BB_SCREENW], b[BB_SCREENH]);
        if (dx < 0 || dy < 0 || dx + bw > w || dy + bh > h) {
            BYTE *base = (BYTE *)b[BB_BUFFER] - (long)dy * pitch - (long)dx * bpp;
            int nx = w > bw ? (w - bw) / 2 : 0, ny = h > bh ? (h - bh) / 2 : 0;
            b[BB_BUFFER] = (DWORD)(base + (long)ny * pitch + (long)nx * bpp);
            b[BB_DESTX] = (DWORD)nx; b[BB_DESTY] = (DWORD)ny;
            if (logged == 1) gl_log("bink: frame moved to %d,%d to stay on the screen", nx, ny);
        }
    }
    return r;
}

void bink_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    g_exe = GetModuleHandleA(NULL);
    char path[MAX_PATH];
    wsprintfA(path, "%s\\binkw32.dll", g_game_dir);
    g_bink = LoadLibraryA(path);                /* already loaded: gta2.exe imports it */
    real_SetDDPrimary = g_bink ? (void *)GetProcAddress(g_bink, "_BinkBufferSetDDPrimary@4") : NULL;
    real_BufferLock = g_bink ? (void *)GetProcAddress(g_bink, "_BinkBufferLock@4") : NULL;
    static const HookDef hooks[] = {
        { "gdi32.dll", "GetDeviceCaps", (void *)h_GetDeviceCaps, 0 },
        { "user32.dll", "GetSystemMetrics", (void *)h_GetSystemMetrics, 0 },
        { "binkw32.dll", "_BinkBufferSetDDPrimary@4", (void *)h_SetDDPrimary, 0 },
        { "binkw32.dll", "_BinkBufferLock@4", (void *)h_BufferLock, 0 },
    };
    /* RTX renderer: the mod plays (or skips, intro= in gta2dx9.ini) the movie without DirectDraw itself;
       only the 16-bit answer stays (GTA2 allows its window mode only on a 16-bit desktop) */
    if (rtx_active()) { hooks_register(hooks, 1); return; }
    hooks_register(hooks, real_SetDDPrimary && real_BufferLock ? 4 : 2);
}
