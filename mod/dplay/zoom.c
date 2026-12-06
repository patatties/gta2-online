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
 * - Look-ahead (2027 edition): in a car the view camera leads in the driving direction, so you see what is coming
 *   instead of driving into the screen edge: per tick the target offset is the car's camera movement x LOOK_TICKS,
 *   capped at LOOK_FRAC of the visible half width / height (LOOK_FRAC_NET in network games, whose simulation
 *   range is fixed), and the offset eases towards it (LOOK_EASE per tick), back to the centre on foot. View camera
 *   only (local; the game camera and so the simulation are untouched); single player grows its simulation range
 *   by LOOK_FRAC so nothing pops in ahead. Crash shake: when the own car takes damage the view shakes a little,
 *   alternating and decaying like the game's own explosion shake. GTA2_LOOKAHEAD=0 turns both off.
 * Test mode (GTA2_TEST=1): no real mouse or keys; GTA2_TEST_ZOOM=<factor> sets a fixed zoom-out.
 * The HUD target arrows and player name labels still use the game camera (local only, no desync).
 * - Shadows: Sprite::Draw (0x4BE060) draws a ped/car/object shadow as the same sprite moved
 *   5 * ui_scale screen pixels right and down (ui_scale = screen width / 640, camera +0xA8), whatever
 *   the zoom. With the extra zoom-out (and Hor+) the sprites got smaller but that offset did not, so
 *   shadows stood apart from the peds and they seemed to float. The offset now uses ui_scale times
 *   the zoom factor applied here (patch at 0x4BE380), so it keeps the original size relative to the
 *   sprites.
 *
 * Simulation range: the game camera decides where peds and traffic appear and disappear (just outside its
 * view rectangle), so with Hor+ and the zoom-out they popped in and out inside the picture, worst on
 * 21:9. The rectangle is made larger by changing the constants Camera::UpdateBoundaries (0x41E7A0)
 * reads: its half width (Fix16 0.5, push at 0x41E7EF) and the height factor (0.75, push at 0x41E8E3)
 * now come from variables here, and so do the same two numbers in Camera::IsSpriteInView (0x41F180:
 * zoom * 2 at 0x41F1B7, 0.75 at 0x41F1FE; scripts' "on screen" and police target checks). A wider
 * rectangle with the same ped limits would make the streets emptier, so the per-screen ped limit
 * (zone density / 25 against the peds in view, 0x441049) and the dummy ped limit (PedManager+0,
 * 50, read at 0x4415F4) grow with its area, the dummy limit to at most VR_MAX_DUMMIES (ped pool: 200).
 * - Single player: factors from this screen's shape and the current zoom-out (plus a margin), so
 *   4:3 at the original zoom is the original game.
 * - Network games (lockstep, 0x673E2C set): every machine simulates every player's game camera, so
 *   the factors must be the same everywhere whatever the screens: fixed VR_NET_* values (21:9 at the
 *   start zoom, 16:9 a bit further out). Set before every tick (tick.c), never from local state.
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

/* simulation range (see the top): addresses of the game's own constants and the values read instead */
#define VA_BND_HALF_PUSH  0x41E7EF   /* UpdateBoundaries: push offset Fix16 0.5 (half width) */
#define VA_BND_VERT_PUSH  0x41E8E3   /* UpdateBoundaries: push offset Fix16 0.75 (height / width) */
#define VA_VIEW_TWO_PUSH  0x41F1B7   /* IsSpriteInView: push offset Fix16 2 (zoom * 2) */
#define VA_VIEW_VERT_PUSH 0x41F1FE   /* IsSpriteInView: push offset Fix16 0.75 */
#define VA_K_HALF         0x5E3F54
#define VA_K_VERT         0x5E3F34
#define VA_K_TWO          0x5E3E44
#define VA_K_VIEW_VERT    0x5E4008
#define VA_PED_CAP        0x441049   /* SpawnDummies: edx = zone ped density / 25 (sar/mov/xor/shr/add, 12 bytes) */
#define VA_MAX_DUMMIES    0x4415F4   /* Dummies: mov ax,[eax] (max dummy peds); cmp edx,3 (6 bytes) */
#define G_NETGAME         (*(volatile int *)0x673E2C)
#define VR_MARGIN         1.10       /* single player: beyond the picture (spawn and removal margins are fixed) */
#define LOOK_TICKS        16         /* look-ahead: camera movement per tick x this */
#define LOOK_FRAC         0.30       /* at most this part of the visible half width / height */
#define LOOK_FRAC_NET     0.10
#define LOOK_EASE         0.07       /* per tick towards the target offset */
#define PL_GAME_CAM       0x90
#define PL_PED            0x2C4
#define PED_CAR           0x16C
#define CAM_X             0x98
#define CAM_Y             0x9C
#define CAM_BOUNDS        0x78       /* view bounds: left, right, top, bottom */
static BOOL g_look_on = TRUE;
static double g_look_x, g_look_y;    /* current offset, world units (Fix16) */
static int g_look_px, g_look_py;     /* game camera position last tick */
static BYTE *g_look_player;
#define CAR_DAMAGE        0x74
#define SHAKE_PER_DAMAGE  6.0        /* Fix16 per damage point */
#define SHAKE_MAX         (0.35 * FIX_ONE)
static double g_shake;               /* current shake amplitude, Fix16 */
static int g_shake_sign = 1, g_shake_dmg = -1;
static BYTE *g_shake_car;
static BOOL g_look_test;            /* test mode: GTA2_TEST_LOOK=1 leads on foot too */
#define VR_MAX_DUMMIES    100
/* network games: x 2.5 / y 1.4 (21:9 at zoom-out 1.25 with the margin: 2.46 / 1.38) as exact Fix16 */
#define VR_NET_HALF       0x5000     /* 0.5 * 2.5 */
#define VR_NET_VERT       6881       /* 0.75 * 1.4 / 2.5 = 0.42 */
#define VR_NET_TWO        13107      /* 2 / 2.5 = 0.8 */
#define VR_NET_AREA       896        /* 2.5 * 1.4 in 1/256 */

LONG g_vr_half = 0x2000, g_vr_vert = 0x3000, g_vr_two = 0x8000, g_vr_area = 256;   /* read by the patched code */
LONG g_vr_peds = 256;               /* ped limits: area x crowd (2027 gameplay: CROWD), 1/256 */
#define CROWD 1.35                  /* 2027 gameplay: busier streets */
static LONG g_sp_half = 0x2000, g_sp_vert = 0x3000, g_sp_two = 0x8000, g_sp_area = 256;   /* single player wish */
static int g_vr_state;               /* 0 off, 1 patched (constants not checked yet), 2 on, -1 constants differ */
static int g_vr_was_net = -1;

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

/* ---------------------------------------------------------------- simulation range */

/* the values the patched code reads: fixed in network games, this screen's wish in single player */
static void vr_refresh(void)
{
    if (g_vr_state == 1) {           /* first use: the game's constants are initialised by now */
        LONG h = *(LONG *)VA_K_HALF, v = *(LONG *)VA_K_VERT, t = *(LONG *)VA_K_TWO, w = *(LONG *)VA_K_VIEW_VERT;
        if (h == 0x2000 && v == 0x3000 && t == 0x8000 && w == 0x3000) g_vr_state = 2;
        else {
            g_vr_state = -1;
            gl_log("zoom: simulation range off (constants %lx %lx %lx %lx, expected 2000 3000 8000 3000)", h, v, t, w);
        }
    }
    if (g_vr_state != 2) {           /* the original numbers */
        g_vr_half = 0x2000; g_vr_vert = 0x3000; g_vr_two = 0x8000; g_vr_area = 256; g_vr_peds = 256;
        return;
    }
    int net = G_NETGAME != 0;
    if (net) { g_vr_half = VR_NET_HALF; g_vr_vert = VR_NET_VERT; g_vr_two = VR_NET_TWO; g_vr_area = VR_NET_AREA; }
    else { g_vr_half = g_sp_half; g_vr_vert = g_sp_vert; g_vr_two = g_sp_two; g_vr_area = g_sp_area; }
    g_vr_peds = gameplay_active() ? (LONG)(g_vr_area * CROWD + 0.5) : g_vr_area;   /* same on every machine: network games always on */
    static LONG logged_half;
    if (net != g_vr_was_net || (!net && labs(g_vr_half - logged_half) >= 0x800)) {   /* single player: steps of 0.25 */
        g_vr_was_net = net;
        logged_half = g_vr_half;
        gl_log("zoom: simulation range %s: x %.2f, y %.2f", net ? "network (fixed)" : "single player",
               g_vr_half / (double)0x2000, g_vr_vert * (g_vr_half / (double)0x2000) / 0x3000);
    }
}

/* single player: the range this screen and zoom-out need (w x h screen, zoom-out z) */
static void vr_wish(int w, int h, double z)
{
    double fx = z, fy = z;
    if (w > 0 && h > 0 && w * 3 > h * 4) fx *= 0.75 * w / h;
    fx = fx > 1.001 ? fx * VR_MARGIN : 1.0;
    fy = fy > 1.001 ? fy * VR_MARGIN : 1.0;
    if (g_look_on) { fx *= 1.0 + LOOK_FRAC; fy *= 1.0 + LOOK_FRAC; }
    g_sp_half = (LONG)(0x2000 * fx + 0.5);
    g_sp_vert = (LONG)(0x3000 * fy / fx + 0.5);
    g_sp_two = (LONG)(0x8000 / fx + 0.5);
    g_sp_area = (LONG)(256 * fx * fy + 0.5);
}

static void vr_before_tick(void) { vr_refresh(); }

/* replaces "sar edx,3; mov eax,edx; xor ecx,ecx; shr eax,1Fh; add edx,eax" (edx = density / 25) at 0x441049:
   the same, then times the area factor */
__attribute__((naked)) static void vr_ped_cap(void)
{
    __asm__ volatile(
        "sarl $3, %edx\n\t"
        "movl %edx, %eax\n\t"
        "shrl $31, %eax\n\t"
        "addl %eax, %edx\n\t"
        "imull _g_vr_peds, %edx\n\t"
        "sarl $8, %edx\n\t"
        "xorl %ecx, %ecx\n\t"
        "ret\n\t");
}

/* replaces "mov ax,[eax]; cmp edx,3" at 0x4415F4: max dummy peds times the area factor, at most
   VR_MAX_DUMMIES (never below the game's own number), plus the far-away peds persist.c keeps (they must not
   stop new ones near the players), flags of cmp edx,3 for the jle that follows */
__attribute__((naked)) static void vr_max_dummies(void)
{
    __asm__ volatile(
        "movswl (%eax), %eax\n\t"
        "pushl %ecx\n\t"
        "movl %eax, %ecx\n\t"
        "imull _g_vr_peds, %eax\n\t"
        "sarl $8, %eax\n\t"
        "cmpl $" STR(VR_MAX_DUMMIES) ", %eax\n\t"
        "jle 1f\n\t"
        "movl $" STR(VR_MAX_DUMMIES) ", %eax\n\t"
        "cmpl %ecx, %eax\n\t"
        "jge 1f\n\t"
        "movl %ecx, %eax\n"
        "1:\n\t"
        "addl _g_persist_extra_dummies, %eax\n\t"
        "popl %ecx\n\t"
        "cmpl $3, %edx\n\t"
        "ret\n\t");
}

/* persist.c keeps far-away peds only while they are added to the limit here (g_persist_extra_dummies) */
BOOL zoom_dummy_limit_patched(void) { return g_vr_state > 0; }

static BOOL patch_push(DWORD va, DWORD orig_ptr, LONG *var, const char *why)
{
    BYTE orig[5] = { 0x68 }, repl[5] = { 0x68 };
    DWORD p = (DWORD)(ULONG_PTR)var;
    memcpy(orig + 1, &orig_ptr, 4);
    memcpy(repl + 1, &p, 4);
    return write_code(va, orig, repl, 5, why);
}

static void vr_install(void)
{
    static const BYTE cap_orig[] = { 0xC1, 0xFA, 0x03, 0x8B, 0xC2, 0x33, 0xC9, 0xC1, 0xE8, 0x1F, 0x03, 0xD0 };
    static const BYTE max_orig[] = { 0x66, 0x8B, 0x00, 0x83, 0xFA, 0x03 };
    static const BYTE pushes[4][5] = {
        { 0x68, 0x54, 0x3F, 0x5E, 0x00 }, { 0x68, 0x34, 0x3F, 0x5E, 0x00 },
        { 0x68, 0x44, 0x3E, 0x5E, 0x00 }, { 0x68, 0x08, 0x40, 0x5E, 0x00 } };
    static const DWORD at[4] = { VA_BND_HALF_PUSH, VA_BND_VERT_PUSH, VA_VIEW_TWO_PUSH, VA_VIEW_VERT_PUSH };
    for (int i = 0; i < 4; i++) if (memcmp((void *)(ULONG_PTR)at[i], pushes[i], 5)) goto unknown;
    if (memcmp((void *)VA_PED_CAP, cap_orig, sizeof cap_orig) || memcmp((void *)VA_MAX_DUMMIES, max_orig, sizeof max_orig)) goto unknown;
    if (!tick_add(vr_before_tick, NULL)) goto unknown;   /* never without the per-tick network values */

    BYTE cap_new[sizeof cap_orig], max_new[sizeof max_orig];
    memset(cap_new, 0x90, sizeof cap_new);
    memset(max_new, 0x90, sizeof max_new);
    DWORD rel = (DWORD)(ULONG_PTR)vr_ped_cap - (VA_PED_CAP + 5);
    cap_new[0] = 0xE8; memcpy(cap_new + 1, &rel, 4);
    rel = (DWORD)(ULONG_PTR)vr_max_dummies - (VA_MAX_DUMMIES + 5);
    max_new[0] = 0xE8; memcpy(max_new + 1, &rel, 4);

    g_vr_state = 1;   /* the variables hold the original numbers until vr_refresh checked the game's */
    patch_push(VA_BND_HALF_PUSH, VA_K_HALF, &g_vr_half, "simulation range: width");
    patch_push(VA_BND_VERT_PUSH, VA_K_VERT, &g_vr_vert, "simulation range: height");
    patch_push(VA_VIEW_TWO_PUSH, VA_K_TWO, &g_vr_two, "simulation range: in view width");
    patch_push(VA_VIEW_VERT_PUSH, VA_K_VIEW_VERT, &g_vr_vert, "simulation range: in view height");
    write_code(VA_PED_CAP, cap_orig, cap_new, sizeof cap_orig, "simulation range: peds per screen");
    write_code(VA_MAX_DUMMIES, max_orig, max_new, sizeof max_orig, "simulation range: dummy peds");
    gl_log("zoom: simulation range follows the view (network games: fixed x 2.5, y 1.4)");
    return;
unknown:
    gl_log("zoom: simulation range not installed (unknown gta2.exe)");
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

/* look-ahead on the drawn view camera, once per tick (after its zoom and bounds are set) */
static void look_ahead(BYTE *player, BYTE *cam)
{
    int gx = *(int *)(player + PL_GAME_CAM + CAM_X), gy = *(int *)(player + PL_GAME_CAM + CAM_Y);
    BYTE *ped = *(BYTE **)(player + PL_PED);
    double tx = 0, ty = 0;
    if (player == g_look_player && ped && (*(void **)(ped + PED_CAR) || g_look_test)) {   /* test: on foot too */
        double dx = gx - g_look_px, dy = gy - g_look_py;
        if (dx * dx + dy * dy < (double)FIX_ONE * FIX_ONE) { tx = dx * LOOK_TICKS; ty = dy * LOOK_TICKS; }   /* no jumps (respawn) */
    }
    if (player != g_look_player) { g_look_x = g_look_y = 0; g_look_player = player; }
    g_look_px = gx; g_look_py = gy;
    int *b = (int *)(cam + CAM_BOUNDS);
    double f = G_NETGAME ? LOOK_FRAC_NET : LOOK_FRAC, mx = (b[1] - b[0]) * 0.5 * f, my = (b[3] - b[2]) * 0.5 * f;
    if (tx > mx) tx = mx; else if (tx < -mx) tx = -mx;
    if (ty > my) ty = my; else if (ty < -my) ty = -my;
    g_look_x += (tx - g_look_x) * LOOK_EASE;
    g_look_y += (ty - g_look_y) * LOOK_EASE;
    if (g_test && (g_look_x > 1 || g_look_x < -1 || g_look_y > 1 || g_look_y < -1)) {
        static int n;
        if (++n % 30 == 0) gl_log("zoom test: look-ahead %.2f, %.2f blocks (max %.2f, %.2f)", g_look_x / FIX_ONE, g_look_y / FIX_ONE, mx / FIX_ONE, my / FIX_ONE);
    }
    /* crash shake: the own car's damage (Car+0x74, s16, 32001 = exploded) going up shakes the view, alternating
       and decaying like the game's own explosion shake (Camera::ApplyShake 0x436140, x 0.75 per tick) */
    BYTE *car = ped ? *(BYTE **)(ped + PED_CAR) : NULL;
    int dmg = car ? *(SHORT *)(car + CAR_DAMAGE) : -1;
    if (car == g_shake_car && dmg > g_shake_dmg && g_shake_dmg >= 0) {
        double a = (dmg >= 32000 ? 3000 : dmg - g_shake_dmg) * SHAKE_PER_DAMAGE;
        if (a > SHAKE_MAX) a = SHAKE_MAX;
        if (a > g_shake) g_shake = a;
        if (g_test) gl_log("zoom test: crash shake %.2f blocks (damage %d -> %d)", g_shake / FIX_ONE, g_shake_dmg, dmg);
    }
    g_shake_car = car; g_shake_dmg = dmg;
    double sx = 0, sy = 0;
    if (g_shake > 64) {
        g_shake_sign = -g_shake_sign;
        sx = g_shake * g_shake_sign; sy = g_shake * g_shake_sign * 0.6;
        g_shake *= 0.75;
    } else g_shake = 0;
    *(int *)(cam + CAM_X) += (int)(g_look_x + sx);
    *(int *)(cam + CAM_Y) += (int)(g_look_y + sy);
    if ((int)(g_look_x + sx) || (int)(g_look_y + sy)) ((ThisNoArgs)VA_UPDATE_BOUNDS)(cam, NULL);
}

/* replaces the call to Player::UpdateSoundListener at the end of Player::Service */
static void __fastcall service_hook(BYTE *player, void *edx)
{
    if (player && !*(int *)(player + PL_DEBUG_CAM)) {   /* debug camera: the view camera is its own */
        BYTE *cam = player + PL_VIEW_CAM;
        int zoom = *(int *)(cam + CAM_ZOOM), w = *(int *)(cam + CAM_WIDTH), h = *(int *)(cam + CAM_HEIGHT);
        if (zoom > 0) {
            update_factor();
            if (g_vr_state > 0 && (*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam || !*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA)) {
                vr_wish(w, h, g_cur);   /* single player only: vr_refresh uses fixed values in network games */
                vr_refresh();
            }
            double k = 1.0 / g_cur;
            if (w > 0 && h > 0 && w * 3 > h * 4) k *= (4.0 / 3.0) * h / w;   /* Hor+ */
            int z = (int)(zoom * k + 0.5);
            *(int *)(cam + CAM_ZOOM) = z > 0 ? z : 1;
            ((ThisNoArgs)VA_UPDATE_BOUNDS)(cam, NULL);
            if (g_look_on && *(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam) look_ahead(player, cam);
            if (*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam || !*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA) {   /* drawn camera */
                LONG s = (LONG)(*(LONG *)(cam + CAM_UI_SCALE) * (zoom > 0 ? (double)*(int *)(cam + CAM_ZOOM) / zoom : 1.0) + 0.5);
                g_shadow_scale = s > 0 ? s : 1;
            }
            if (w > 0 && h > 0 && *(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam) {   /* drawn camera only; block rows: height/width of the screen (0.75 at 4:3, as the original) */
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
    if (GetEnvironmentVariableA("GTA2_LOOKAHEAD", v, sizeof v) && v[0] == '0') g_look_on = FALSE;
    if (g_test && GetEnvironmentVariableA("GTA2_TEST_LOOK", v, sizeof v) && v[0] == '1') g_look_test = TRUE;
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
    if (GetEnvironmentVariableA("GTA2_SIMRANGE", v, sizeof v) && v[0] == '0') gl_log("zoom: simulation range off (GTA2_SIMRANGE=0)");
    else vr_install();

    /* shadow offset: "mov ecx,[view camera] / mov [esp+1C],5 / add ecx,0A8h" becomes
       "mov ecx,offset g_shadow_scale; nop / mov [esp+1C],5 / 6 nops"; Fix16 * 5 at 0x401BD0 follows */
    static const BYTE shadow_orig[] = { 0x8B, 0x0D, 0xC4, 0x3C, 0x5E, 0x00, 0xC7, 0x44, 0x24, 0x1C, 0x05, 0x00, 0x00, 0x00, 0x81, 0xC1, 0xA8, 0x00, 0x00, 0x00 };
    BYTE shadow_new[sizeof shadow_orig] = { 0xB9, 0, 0, 0, 0, 0x90, 0xC7, 0x44, 0x24, 0x1C, 0x05, 0x00, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    LONG *ps = &g_shadow_scale;
    memcpy(shadow_new + 1, &ps, 4);
    if (write_code(VA_SHADOW_OFS, shadow_orig, shadow_new, sizeof shadow_orig, "shadow offset follows the zoom"))
        gl_log("zoom: shadow offset scaled with the zoom");
}
