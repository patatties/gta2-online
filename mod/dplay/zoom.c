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
 * The game halves the dummy limit above three stars (0x4415FC); zoom_dummy_limit does that on the
 * game's own limit and gives the kept pedestrians of persist.c and the type 4/6 peds their own places
 * (see there: without it Dummies 0x4415E0 spawned nothing from four stars on).
 * - Single player: factors from this screen's shape and the current zoom-out (plus a margin), so
 *   4:3 at the original zoom is the original game.
 * - Network games (lockstep, 0x673E2C set): every machine simulates every player's game camera, so
 *   the factors must be the same everywhere whatever the screens: fixed VR_NET_* values (21:9 at the
 *   start zoom, 16:9 a bit further out). Set before every tick (tick.c), never from local state.
 * - Traffic: the game keeps at most 16 traffic cars (CarManager +0x28 recycled + +0x40 proto-recycled) for
 *   all players together, so in the larger range traffic was thin and racing into a new area meant waiting
 *   for it. That limit grows with the area too (16 x area, at most VR_TRAFFIC_MAX): the immediates of the
 *   four checks (CanAllocateCarOfKind 0x420D3D and ...WithSpare 0x420C9D, SpawnTrafficCar 0x4B34FC,
 *   MakeTrafficForCurrCamera 0x4B4A86) are rewritten when the limit changes, and the two "count == 16"
 *   tests (je at 0x4B3514 and 0x4B4A89) become "count >= limit", so a limit that shrinks (zoom in) is safe.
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
static BOOL g_shadow_set;   /* g_shadow_scale computed for the drawn camera at least once */
LONG zoom_world_scale(void) { return g_shadow_set ? g_shadow_scale : 0; }   /* also the size of the HUD target arrows (arrows.c) */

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
#define VA_MAX_DUMMIES    0x4415F4   /* Dummies: mov ax,[eax] (max dummy peds); cmp edx,3 (6 bytes) -> call zoom_dummy_limit */
#define VA_DUMMY_HALVE    0x4415FC   /* Dummies: shrw ax (dummy limit halved at more than 3 stars; now a NOP) */
#define G_NETGAME         (*(volatile int *)0x673E2C)
#define VR_MARGIN         1.10       /* single player: beyond the picture (spawn and removal margins are fixed) */
#define VR_MAX_DUMMIES    100
#define VR_TRAFFIC_MAX    40         /* traffic cars (game: 16); car pool 306, persist.c keeps up to 80 more */
#define VA_TRAFFIC_SPARE  0x420C9D   /* CanAllocateCarOfKindWithSpare: cmp ecx,0Fh */
#define VA_TRAFFIC_ALLOC  0x420D3D   /* CanAllocateCarOfKind: cmp ecx,10h */
#define VA_TRAFFIC_SPAWN  0x4B34FC   /* SpawnTrafficCar: cmp ecx,10h (je at 0x4B3514) */
#define VA_TRAFFIC_MAKE   0x4B4A86   /* MakeTrafficForCurrCamera: cmp ecx,10h; je (0F 84) */
#define VA_TRAFFIC_JE1    0x4B3514
#define VA_TRAFFIC_JE2    0x4B4A89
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
static int g_traffic_ok, g_traffic_cap = 16;   /* traffic limit patched / the limit written into the code now */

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
    keys2_mouse(st[0], st[1], (DWORD)st[3], di);   /* keys2.c: the same reading for aim and buttons */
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

/* writes the traffic limit into the four checks (game thread: before a tick or in Player::Service) */
static void vr_set_traffic(int cap)
{
    if (!g_traffic_ok || cap == g_traffic_cap) return;
    static const DWORD at[4] = { VA_TRAFFIC_SPARE, VA_TRAFFIC_ALLOC, VA_TRAFFIC_SPAWN, VA_TRAFFIC_MAKE };
    for (int i = 0; i < 4; i++) {
        BYTE *imm = (BYTE *)(ULONG_PTR)(at[i] + 2);
        DWORD old;
        VirtualProtect(imm, 1, PAGE_EXECUTE_READWRITE, &old);
        *imm = (BYTE)(i == 0 ? cap - 1 : cap);
        VirtualProtect(imm, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), imm, 1);
    }
    g_traffic_cap = cap;
}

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
        vr_set_traffic(16);
        return;
    }
    int net = G_NETGAME != 0;
    if (net) { g_vr_half = VR_NET_HALF; g_vr_vert = VR_NET_VERT; g_vr_two = VR_NET_TWO; g_vr_area = VR_NET_AREA; }
    else { g_vr_half = g_sp_half; g_vr_vert = g_sp_vert; g_vr_two = g_sp_two; g_vr_area = g_sp_area; }
    g_vr_peds = gameplay_active() ? (LONG)(g_vr_area * CROWD + 0.5) : g_vr_area;   /* same on every machine: network games always on */
    int cap = (int)((16 * g_vr_area + 128) >> 8);   /* integers only: the same on every machine */
    vr_set_traffic(cap < 16 ? 16 : cap > VR_TRAFFIC_MAX ? VR_TRAFFIC_MAX : cap);
    static LONG logged_half;
    if (net != g_vr_was_net || (!net && labs(g_vr_half - logged_half) >= 0x800)) {   /* single player: steps of 0.25 */
        g_vr_was_net = net;
        logged_half = g_vr_half;
        gl_log("zoom: simulation range %s: x %.2f, y %.2f, traffic %d cars", net ? "network (fixed)" : "single player",
               g_vr_half / (double)0x2000, g_vr_vert * (g_vr_half / (double)0x2000) / 0x3000, g_traffic_cap);
    }
}

/* single player: the range this screen and zoom-out need (w x h screen, zoom-out z) */
static int g_test_aspect_w, g_test_aspect_h;   /* test mode: GTA2_TEST_ASPECT=<w>x<h> simulates that screen shape */
static void vr_wish(int w, int h, double z)
{
    double fx = z, fy = z;
    if (g_test_aspect_w > 0 && g_test_aspect_h > 0) { w = g_test_aspect_w; h = g_test_aspect_h; }
    if (w > 0 && h > 0 && w * 3 > h * 4) fx *= 0.75 * w / h;
    fx = fx > 1.001 ? fx * VR_MARGIN : 1.0;
    fy = fy > 1.001 ? fy * VR_MARGIN : 1.0;
    g_sp_half = (LONG)(0x2000 * fx + 0.5);
    g_sp_vert = (LONG)(0x3000 * fy / fx + 0.5);
    g_sp_two = (LONG)(0x8000 / fx + 0.5);
    g_sp_area = (LONG)(256 * fx * fy + 0.5);
}

static void vr_before_tick(void)
{
    vr_refresh();
    static DWORD n;
    if (g_test && g_traffic_ok && ++n % 250 == 0) {   /* test mode: how full the traffic limit is */
        BYTE *cm = *(BYTE **)(ULONG_PTR)0x5E4CA4;     /* CarManager */
        if (cm) gl_log("zoom: traffic cars %ld of %d", *(LONG *)(cm + 0x28) + *(LONG *)(cm + 0x40), g_traffic_cap);
    }
}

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

/* The dummy limit PedManager::Dummies (0x4415E0) uses: the game compares its dummy count (0x5E5BEA, Ped::
   StateMachineTick 0x445548: every active pedestrian of type 3, 4 and 6, on foot or in a vehicle) against
   mMaxDummyChars (PedManager +0, 50) and spawns new pavement pedestrians while the count is below it:
     - times the area factor, at most VR_MAX_DUMMIES (never below the game's own number);
     - halved at more than three stars (4, 5, 6: fewer people on the streets; the game's own shrw ax at
       0x4415FC, now a NOP). The halving is applied here, on the game's own limit only;
     - the kept pedestrians persist.c holds off screen are given back as places (they are counted by the game
       like any other, and without them the count sat at or above the limit and nothing new spawned from four
       stars on: with the halving done after adding them they only got half their places back);
     - pedestrians that are not the street's walking crowd (type 4 and 6: taxi customers, gang members, cops,
       passengers...) are counted by the game in the same number, so each of them gets a place of its own
       instead of taking the place of a walking pedestrian. With the far traffic (40 cars instead of 16) and
       the city that stays there can be dozens of taxi customers waiting around; they filled the whole
       (halved) limit and left no room for new pedestrians on foot.
   The result: new pedestrians spawn while fewer than the limit's worth of walking types 3 are around the
   players. At six stars those are army soldiers: SpawnPedestrianAt (0x4404F0, default branch 0x440A94) calls
   Police::SpawnWalkingGuard (0x4AA710) while the highest crew type in pursuit is army (0x66B7A0 + 0x65C == 6),
   which makes a walking army guard (occupation 31, army remap, SMG). All game state: lockstep-safe. */
LONG zoom_dummy_limit(int wanted)
{
    BYTE *pm = *(BYTE *volatile *)0x5E5BC0;
    int orig = pm ? *(short *)pm : 50;
    LONG full = (LONG)orig * g_vr_peds >> 8;
    if (full > VR_MAX_DUMMIES) full = VR_MAX_DUMMIES;
    if (full < orig) full = orig;
    LONG base = wanted > 3 ? full >> 1 : full;
    LONG other = 0;
    BYTE *pool = *(BYTE *volatile *)0x5E5BBC, *p = pool ? *(BYTE **)(pool + 4) : NULL;
    for (int k = 0; p && k < 1000; k++, p = *(BYTE **)(p + 0x160)) {
        int t = *(int *)(p + 0x238);
        if (t == 4 || t == 6) other++;
    }
    LONG lim = base + other + g_persist_kept_walking;
    return lim > 32767 ? 32767 : lim;
}

/* replaces "mov ax,[eax]; cmp edx,3" at 0x4415F4 (edx = mMaxWantedLevel 0x654): the limit from
   zoom_dummy_limit, flags of cmp edx,3 for the jle that follows */
__attribute__((naked)) static void vr_max_dummies(void)
{
    __asm__ volatile(
        "pushl %esi\n\t"
        "movl %edx, %esi\n\t"
        "pushl %edx\n\t"
        "call _zoom_dummy_limit\n\t"
        "addl $4, %esp\n\t"
        "popl %esi\n\t"
        "movl %esi, %edx\n\t"
        "cmpl $3, %edx\n\t"
        "ret\n\t");
}

/* Ped pool guard. PedManager::SpawnDummies (0x440CC0) checks the dummy limit once and then makes up to its
   attempts count of peds in a row through 0x4404F0 (stdcall, 4 arguments, result unused), which pops the ped
   pool (0x5E5BBC: free list head at +0, next at +0x160) without checking it. The original limit (50) never came
   near the pool (200); with the larger range and persist.c's kept peds the pool ran empty there and the pop
   read through NULL (the user's crash, 0x403896, after driving zoomed out and stopping). Now a dummy is only
   made while DUMMY_SPARE places stay free for police, drivers and missions. Game state only: lockstep-safe. */
#define VA_SPAWN_DUMMY_CALL 0x441144
#define VA_SPAWN_DUMMY      0x4404F0
#define VA_PEDPOOL          0x5E5BBC
#define DUMMY_SPARE         32
typedef void *(__stdcall *SpawnDummy_t)(int, int, int, int);
static DWORD g_dummies_skipped;

static void *__stdcall spawn_dummy_guard(int a, int b, int c, int d)
{
    BYTE *pool = *(BYTE **)(ULONG_PTR)VA_PEDPOOL, *p = pool ? *(BYTE **)pool : NULL;
    int n = 0;
    while (p && n < DUMMY_SPARE) { p = *(BYTE **)(p + 0x160); n++; }
    if (n < DUMMY_SPARE) {
        if (g_dummies_skipped++ % 300 == 0) gl_log("zoom: ped pool nearly full, new pedestrians wait (%lu)", g_dummies_skipped);
        return NULL;
    }
    return ((SpawnDummy_t)VA_SPAWN_DUMMY)(a, b, c, d);
}

/* persist.c keeps far-away peds only while they are added to the limit here (g_persist_kept_walking) */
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
    static const BYTE halve_orig[] = { 0x66, 0xD1, 0xE8 };
    static const BYTE pushes[4][5] = {
        { 0x68, 0x54, 0x3F, 0x5E, 0x00 }, { 0x68, 0x34, 0x3F, 0x5E, 0x00 },
        { 0x68, 0x44, 0x3E, 0x5E, 0x00 }, { 0x68, 0x08, 0x40, 0x5E, 0x00 } };
    static const DWORD at[4] = { VA_BND_HALF_PUSH, VA_BND_VERT_PUSH, VA_VIEW_TWO_PUSH, VA_VIEW_VERT_PUSH };
    for (int i = 0; i < 4; i++) if (memcmp((void *)(ULONG_PTR)at[i], pushes[i], 5)) goto unknown;
    if (memcmp((void *)VA_PED_CAP, cap_orig, sizeof cap_orig) || memcmp((void *)VA_MAX_DUMMIES, max_orig, sizeof max_orig) ||
        memcmp((void *)VA_DUMMY_HALVE, halve_orig, sizeof halve_orig)) goto unknown;
    BYTE spawn_orig[5] = { 0xE8 };
    DWORD spawn_rel = VA_SPAWN_DUMMY - (VA_SPAWN_DUMMY_CALL + 5);
    memcpy(spawn_orig + 1, &spawn_rel, 4);
    if (memcmp((void *)VA_SPAWN_DUMMY_CALL, spawn_orig, 5)) goto unknown;   /* never a larger limit without the guard */
    if (!tick_add(vr_before_tick, NULL)) goto unknown;   /* never without the per-tick network values */
    patch_rel32(VA_SPAWN_DUMMY_CALL, spawn_orig, 0xE8, (void *)spawn_dummy_guard, "ped pool guard");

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
    static const BYTE halve_new[] = { 0x90, 0x90, 0x90 };   /* vr_max_dummies halves the game's own limit itself */
    write_code(VA_DUMMY_HALVE, halve_orig, halve_new, sizeof halve_orig, "simulation range: dummy limit halving");
    static const BYTE t_spare[] = { 0x83, 0xF9, 0x0F }, t_cmp[] = { 0x83, 0xF9, 0x10 };
    static const BYTE je1[] = { 0x74, 0x19 }, jge1[] = { 0x7D, 0x19 };
    static const BYTE je2[] = { 0x0F, 0x84, 0x8F, 0x03, 0x00, 0x00 }, jge2[] = { 0x0F, 0x8D, 0x8F, 0x03, 0x00, 0x00 };
    if (!memcmp((void *)VA_TRAFFIC_SPARE, t_spare, 3) && !memcmp((void *)VA_TRAFFIC_ALLOC, t_cmp, 3) && !memcmp((void *)VA_TRAFFIC_SPAWN, t_cmp, 3) &&
        !memcmp((void *)VA_TRAFFIC_MAKE, t_cmp, 3) && !memcmp((void *)VA_TRAFFIC_JE1, je1, 2) && !memcmp((void *)VA_TRAFFIC_JE2, je2, 6)) {
        write_code(VA_TRAFFIC_JE1, je1, jge1, 2, "traffic limit: >= in SpawnTrafficCar");
        write_code(VA_TRAFFIC_JE2, je2, jge2, 6, "traffic limit: >= in MakeTrafficForCurrCamera");
        g_traffic_ok = 1;
    } else gl_log("zoom: traffic limit not patched (bytes differ)");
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
            if (*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA == cam || !*(BYTE **)(ULONG_PTR)VA_VIEW_CAMERA) {   /* drawn camera */
                LONG s = (LONG)(*(LONG *)(cam + CAM_UI_SCALE) * (zoom > 0 ? (double)*(int *)(cam + CAM_ZOOM) / zoom : 1.0) + 0.5);
                g_shadow_scale = s > 0 ? s : 1;
                g_shadow_set = TRUE;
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
    if (g_test) {
        g_target = g_cur = 1.0;
        if (GetEnvironmentVariableA("GTA2_TEST_ZOOM", v, sizeof v)) g_target = g_cur = atof(v);
        if (GetEnvironmentVariableA("GTA2_TEST_ASPECT", v, sizeof v)) sscanf(v, "%dx%d", &g_test_aspect_w, &g_test_aspect_h);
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
