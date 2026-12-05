/* Camera zoom-out (gta2.exe 9.6 only): see more of the map, adjustable with the mouse wheel.
 *
 * Every player has a game camera (Player+0x90) and a view camera (Player+0x14C). The game camera is
 * part of the simulation: traffic and ped spawning, removing what is off screen, crime reports, police
 * roadblocks and script checks use it. Network games are lockstep, so it is never touched here. Each
 * frame Player::Service (0x4A7E80) copies the game camera into the view camera; only drawing, sound
 * and exploding scores use the view camera. Right after that copy (the call to
 * Player::UpdateSoundListener at 0x4A812A) the view camera's zoom is scaled and its screen scale and
 * view rectangle are recomputed (Camera::UpdateBoundaries, 0x41E7A0).
 *
 * - Hor+ aspect: the game shows the same world width at every resolution, so 16:9 / 21:9 showed less
 *   vertically than 4:3. The zoom is scaled by (4/3) / (width/height) on wider screens, and the map's
 *   block range height factor (0x6636C8, 0.75 = the 4:3 screen) follows the screen's height/width.
 * - Extra zoom-out: mouse wheel (DirectInput mouse lZ; WM_MOUSEWHEEL when the game has no mouse),
 *   PageUp/PageDown, eased towards the target. Range 1.0 (original) .. ZOOM_MAX.
 * - The map's per-layer block list (MapRenderer+0x1C, 1500 entries, filled by 0x46BB90 without a
 *   bounds check and with a linear duplicate search) is replaced by the same list built with a lookup
 *   table and capped at 1500, so a wide view can never write past it.
 *
 * Test mode (GTA2_TEST=1): no real mouse or keys; GTA2_TEST_ZOOM=<factor> sets a fixed zoom-out.
 * The HUD target arrows and player name labels still use the game camera (local only, no desync).
 * RTX renderer (rtx.c): only the wheel zoom; the mod frames the view at the desktop's aspect itself.
 * - Shadows: Sprite::Draw (0x4BE060) draws a ped/car/object shadow as the same sprite moved
 *   5 * ui_scale screen pixels right and down (ui_scale = screen width / 640, camera +0xA8), whatever
 *   the zoom. With the extra zoom-out (and Hor+) the sprites got smaller but that offset did not, so
 *   shadows stood apart from the peds and they seemed to float. The offset now uses ui_scale times
 *   the zoom factor applied here (patch at 0x4BE380), so it keeps the original size relative to the
 *   sprites.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define ZOOM_DEFAULT 1.25   /* extra zoom-out at start (1.0 = original view) */
#define ZOOM_MAX     2.0    /* largest extra zoom-out: keeps the block list under 1500 up to about 21:9 */
#define ZOOM_STEP    1.10   /* one wheel notch / one key repeat multiplies the target by this */
#define ZOOM_EASE    0.15   /* seconds: time constant towards the target */

/* gta2.exe 9.6 addresses */
#define VA_SERVICE_CALL   0x4A812A   /* call Player::UpdateSoundListener (ecx = Player) */
#define VA_SOUND_LISTENER 0x4A4C90
#define VA_UPDATE_BOUNDS  0x41E7A0   /* Camera::UpdateBoundaries (thiscall) */
#define VA_ADD_DRAW_LIST  0x46BB90   /* MapRenderer::AddToDrawList(int *x, int *y) (thiscall, ret 8) */
#define VA_ASPECT_PUSH    0x4721B1   /* push offset of the block range height factor in MapRenderer::Draw */
#define VA_ASPECT         0x6636C8   /* Fix16 0.75 */
#define VA_MOUSE_DEVICE   0x6735A8   /* IDirectInputDevice8 *: SysMouse, exclusive, never read by the game */
#define VA_VIEW_CAMERA    0x5E3CC4   /* Camera * the world is drawn with (set each drawn frame) */
#define DRAW_LIST_MAX     1500
#define FIX_ONE           16384

/* Player and Camera fields */
#define PL_DEBUG_CAM  0x6C
#define PL_VIEW_CAM   0x14C
#define CAM_WIDTH     0x68
#define CAM_HEIGHT    0x6C
#define CAM_ZOOM      0xA4       /* current zoom (field_98_cur_pos.zoom) */
#define CAM_UI_SCALE  0xA8       /* Fix16 screen width / 640 */
#define VA_SHADOW_OFS 0x4BE380   /* Sprite::Draw: mov ecx,[view camera]; mov [esp+1C],5; add ecx,0A8h -> ui_scale * 5 */

typedef void (__fastcall *ThisNoArgs)(void *self, void *edx);   /* thiscall without stack arguments */

static double g_target = ZOOM_DEFAULT, g_cur = ZOOM_DEFAULT;
static LARGE_INTEGER g_freq, g_last;
static BOOL g_test, g_input_ready, g_di_ok;
static volatile LONG g_wheel;      /* WM_MOUSEWHEEL units not yet used */
static HHOOK g_msg_hook;
static int g_last_aspect;
static LONG g_shadow_scale = FIX_ONE;   /* Fix16 read by the patched shadow offset: ui_scale * zoom factor */
static BOOL g_rtx;                 /* RTX renderer (rtx.c): wheel zoom only */

/* ---------------------------------------------------------------- patching */

static BOOL write_code(DWORD va, const BYTE *orig, const BYTE *repl, int n, const char *why)
{
    BYTE *at = (BYTE *)(ULONG_PTR)va;
    if (memcmp(at, orig, n)) { gl_log("zoom: patch skipped (bytes differ): %s", why); return FALSE; }
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, repl, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return TRUE;
}

/* call/jmp rel32 at va to target, after checking the original bytes */
static BOOL patch_rel32(DWORD va, const BYTE *orig, BYTE op, void *target, const char *why)
{
    BYTE repl[5] = { op };
    DWORD rel = (DWORD)(ULONG_PTR)target - (va + 5);
    memcpy(repl + 1, &rel, 4);
    return write_code(va, orig, repl, 5, why);
}

/* ---------------------------------------------------------------- input */

static LRESULT CALLBACK msg_hook(int code, WPARAM wp, LPARAM lp)
{
    MSG *m = (MSG *)lp;
    if (code == HC_ACTION && wp == PM_REMOVE && m && m->message == WM_MOUSEWHEEL)
        InterlockedExchangeAdd(&g_wheel, (short)HIWORD(m->wParam));
    return CallNextHookEx(g_msg_hook, code, wp, lp);
}

static BOOL game_has_focus(void)
{
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    return fg && GetWindowThreadProcessId(fg, &pid) && pid == GetCurrentProcessId();
}

typedef HRESULT (WINAPI *GetState_t)(void *, DWORD, void *);

/* wheel notches since the last frame (positive = towards the user = zoom out) */
static double read_input(void)
{
    double notches = 0;
    if (!g_input_ready) {          /* first frame: game thread, its window exists */
        g_input_ready = TRUE;
        g_msg_hook = SetWindowsHookExA(WH_GETMESSAGE, msg_hook, NULL, GetCurrentThreadId());
        gl_log("zoom: wheel message hook %s", g_msg_hook ? "on" : "failed");
    }
    void *mouse = *(void **)(ULONG_PTR)VA_MOUSE_DEVICE;
    LONG st[4] = { 0 };            /* DIMOUSESTATE: lX, lY, lZ, buttons (the game's data format, 16 bytes) */
    BOOL di = mouse && SUCCEEDED(((GetState_t)(*(void ***)mouse)[9])(mouse, sizeof st, st));
    if (di != g_di_ok) { g_di_ok = di; gl_log("zoom: DirectInput mouse wheel %s", di ? "in use" : "not available, window messages"); }
    LONG msg = InterlockedExchange(&g_wheel, 0);
    if (di) notches -= st[2] / 120.0;
    else notches -= msg / 120.0;   /* wheel away from the user (positive delta) zooms in */

    static DWORD next_key;
    DWORD now = GetTickCount();
    if (game_has_focus() && (int)(now - next_key) >= 0) {
        BOOL up = GetAsyncKeyState(VK_PRIOR) < 0, down = GetAsyncKeyState(VK_NEXT) < 0;
        if (up != down) { notches += down ? 1 : -1; next_key = now + 80; }
    }
    return notches;
}

/* ---------------------------------------------------------------- per frame */

static void update_factor(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = g_last.QuadPart ? (double)(now.QuadPart - g_last.QuadPart) / (double)g_freq.QuadPart : 0;
    g_last = now;
    if (dt > 0.25) dt = 0.25;
    if (!g_test) {
        double n = read_input();
        if (n != 0) {
            double t = g_target * pow(ZOOM_STEP, n);
            if (t < 1.0) t = 1.0;
            if (t > ZOOM_MAX) t = ZOOM_MAX;
            if (t != g_target) { g_target = t; gl_log("zoom: target %.2f", t); }
        }
    }
    double a = dt / ZOOM_EASE;
    g_cur += (g_target - g_cur) * (a > 1 ? 1 : a);
    if (g_cur - g_target < 0.001 && g_target - g_cur < 0.001) g_cur = g_target;
}

/* replaces the call to Player::UpdateSoundListener at the end of Player::Service */
static void __fastcall service_hook(BYTE *player, void *edx)
{
    if (player && !*(int *)(player + PL_DEBUG_CAM)) {   /* debug camera: the view camera is its own */
        BYTE *cam = player + PL_VIEW_CAM;
        int zoom = *(int *)(cam + CAM_ZOOM), w = *(int *)(cam + CAM_WIDTH), h = *(int *)(cam + CAM_HEIGHT);
        if (zoom > 0) {
            update_factor();
            double k = 1.0 / g_cur;
            /* RTX renderer: it frames the game's vertical extent at its own (desktop) aspect itself, and
               GTA2's screen size only lays out its HUD there: no Hor+ here */
            if (!g_rtx && w > 0 && h > 0 && w * 3 > h * 4) k *= (4.0 / 3.0) * h / w;   /* Hor+ */
            int z = (int)(zoom * k + 0.5);
            *(int *)(cam + CAM_ZOOM) = z > 0 ? z : 1;
            ((ThisNoArgs)VA_UPDATE_BOUNDS)(cam, NULL);
            if (*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam || !*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA) {   /* drawn camera */
                LONG s = (LONG)(*(LONG *)(cam + CAM_UI_SCALE) * (zoom > 0 ? (double)*(int *)(cam + CAM_ZOOM) / zoom : 1.0) + 0.5);
                g_shadow_scale = s > 0 ? s : 1;
            }
            if (!g_rtx && w > 0 && h > 0 && *(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam) {   /* drawn camera only; block rows: height/width of the screen (0.75 at 4:3, as the original) */
                int aspect = w * 3 == h * 4 ? 0x3000 : (int)((double)h * FIX_ONE / w + 0.5);
                *(int *)(ULONG_PTR)VA_ASPECT = aspect;
                if (aspect != g_last_aspect) { g_last_aspect = aspect; gl_log("zoom: screen %dx%d, block rows %.3f", w, h, aspect / (double)FIX_ONE); }
            }
        }
    }
    ((ThisNoArgs)VA_SOUND_LISTENER)(player, edx);
}

/* ---------------------------------------------------------------- map block list */

/* Same list as the original (appended in call order, duplicates of the current layer skipped), but
   the duplicate check is a table lookup and the list never grows past its 1500 entries. */
#define GRID 512                  /* block coordinates -128..383 */
#define GRID_OFS 128
static WORD g_seen[GRID][GRID];
static WORD g_gen = 1;
static BOOL g_full_logged;

static void __fastcall add_draw_list(BYTE *self, void *edx, int *px, int *py)
{
    int *count = (int *)(self + 0x2EFC);
    int *list = (int *)(self + 0x1C);
    int x = *px, y = *py, n = *count;
    if (n <= 0) {                 /* new layer (MapRenderer::ResetCount) */
        n = 0;
        if (++g_gen == 0) { memset(g_seen, 0, sizeof g_seen); g_gen = 1; }
    }
    unsigned gx = (unsigned)(x + GRID_OFS), gy = (unsigned)(y + GRID_OFS);
    if (gx < GRID && gy < GRID) {
        if (g_seen[gy][gx] == g_gen) return;
        if (n >= DRAW_LIST_MAX) goto full;
        g_seen[gy][gx] = g_gen;
    } else {                      /* far outside the map: the original linear search */
        for (int i = n - 1; i >= 0; i--)
            if (list[2 * i] == x && list[2 * i + 1] == y) return;
        if (n >= DRAW_LIST_MAX) goto full;
    }
    list[2 * n] = x;
    list[2 * n + 1] = y;
    *count = n + 1;
    return;
full:
    if (!g_full_logged) { g_full_logged = TRUE; gl_log("zoom: map block list full (%d), outer blocks left out", DRAW_LIST_MAX); }
}

/* ---------------------------------------------------------------- setup */

void zoom_init(void)
{
    char exe[MAX_PATH], v[32];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;

    /* the functions the hooks call must be the ones expected */
    static const BYTE bounds[] = { 0x83, 0xEC, 0x10, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x57, 0x8D, 0x44, 0x24, 0x14, 0x8B, 0x4E, 0x68, 0x8D, 0xBE, 0xA4 };
    static const BYTE listener[] = { 0x8B, 0x41, 0x4C, 0x85, 0xC0, 0x74, 0x09, 0x81, 0xC1, 0x4C, 0x01, 0x00, 0x00 };
    static const BYTE aspect_push[] = { 0x68, 0xC8, 0x36, 0x66, 0x00 };
    if (memcmp((void *)VA_UPDATE_BOUNDS, bounds, sizeof bounds) || memcmp((void *)VA_SOUND_LISTENER, listener, sizeof listener) ||
        memcmp((void *)VA_ASPECT_PUSH, aspect_push, sizeof aspect_push)) {
        gl_log("zoom: not installed (unknown gta2.exe)");
        return;
    }

    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    g_rtx = rtx_active();
    if (g_test) {
        g_target = g_cur = 1.0;
        if (GetEnvironmentVariableA("GTA2_TEST_ZOOM", v, sizeof v)) g_target = g_cur = atof(v);
        if (g_cur < 1.0) g_target = g_cur = 1.0;
        if (g_cur > ZOOM_MAX) g_target = g_cur = ZOOM_MAX;
    }
    QueryPerformanceFrequency(&g_freq);

    static const BYTE add_orig[] = { 0x53, 0x55, 0x56, 0x57, 0x8B };   /* push ebx/ebp/esi/edi; mov edi,ecx */
    if (!patch_rel32(VA_ADD_DRAW_LIST, add_orig, 0xE9, (void *)add_draw_list, "map block list")) return;   /* never zoom without the bound */
    static const BYTE call_orig[] = { 0xE8, 0x61, 0xCB, 0xFF, 0xFF };   /* call 0x4A4C90 */
    if (patch_rel32(VA_SERVICE_CALL, call_orig, 0xE8, (void *)service_hook, "view camera zoom"))
        gl_log("zoom: view camera zoom on (start %.2f, max %.2f%s)", g_cur, ZOOM_MAX, g_test ? ", test mode: no mouse/keys" : "");
    else return;

    /* shadow offset: "mov ecx,[view camera] / mov [esp+1C],5 / add ecx,0A8h" becomes
       "mov ecx,offset g_shadow_scale; nop / mov [esp+1C],5 / 6 nops"; Fix16 * 5 at 0x401BD0 follows */
    static const BYTE shadow_orig[] = { 0x8B, 0x0D, 0xC4, 0x3C, 0x5E, 0x00, 0xC7, 0x44, 0x24, 0x1C, 0x05, 0x00, 0x00, 0x00, 0x81, 0xC1, 0xA8, 0x00, 0x00, 0x00 };
    BYTE shadow_new[sizeof shadow_orig] = { 0xB9, 0, 0, 0, 0, 0x90, 0xC7, 0x44, 0x24, 0x1C, 0x05, 0x00, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    LONG *ps = &g_shadow_scale;
    memcpy(shadow_new + 1, &ps, 4);
    if (write_code(VA_SHADOW_OFS, shadow_orig, shadow_new, sizeof shadow_orig, "shadow offset follows the zoom"))
        gl_log("zoom: shadow offset scaled with the zoom");
}
