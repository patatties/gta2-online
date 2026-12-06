/* HUD target arrows drawn where the world is drawn (gta2.exe 9.6f). The arrows (mission markers above a target,
 * or on the screen edge towards it) get their screen position once per game tick, from the player's GAME camera
 * (Hud_Arrow position 0x4C7FC0: camera from Player 0x434900, world to screen 0x4B90E0). The world is drawn with
 * the VIEW camera, which zoom.c zooms out (and makes Hor+) and fps.c blends between ticks: so a marker above a
 * car sat off it, most when the camera trails a fast car or catches up after a stop (the user: "they seem to
 * follow the old car position").
 *
 * Now, in every drawn frame, right before the arrows are drawn (the call of the arrow manager's draw 0x4C84C0 in
 * Hud::DrawGui at 0x4CA4D8), each shown arrow's position is computed again by the game's own 0x4C7FC0, with its
 * camera call (0x4C813C) answered by the view camera the frame is drawn with. Only the screen position and
 * direction (+0, +4, +8) are kept; everything else the function touches in the arrow (its own easing state) is
 * put back, so arrows animate as before. Local drawing only: nothing of the simulation changes.
 *
 * Size: the arrow sprite is drawn (0x4C82C0) at the camera's ui scale (+0xA8, screen width / 640), so on a wide,
 * high resolution screen with the zoom-out it was far bigger than the world around it (the user: "gigantic at a
 * higher resolution"). Its two camera calls (0x4C8327, 0x4C838F, which only read +0xA8) now get a camera whose
 * scale is the drawn world's (zoom.c: ui scale x zoom-out x Hor+), so markers keep their original size relative
 * to cars and peds. The placement's screen offsets (64 x the scale) get the world's scale too while it runs.
 */
#include "gta2online.h"
#include <string.h>

#define VA_ARROWS_DRAW_CALL 0x4CA4D8   /* Hud::DrawGui: call ArrowManager draw (ecx = Hud + 0x1F18) */
#define VA_ARROWS_DRAW      0x4C84C0
#define VA_ARROW_POS        0x4C7FC0   /* thiscall(arrow): screen position from the camera */
#define VA_POS_CAM_CALL     0x4C813C   /* in it: call Player camera 0x434900 (thiscall, ecx = Player) */
#define VA_PLAYER_CAM       0x434900
#define VA_ARROW_HIDDEN     0x4C6F80   /* thiscall(arrow) -> al: not in use */
#define VA_VIEW_CAMERA      0x5E3CC4   /* camera the world is drawn with (this frame) */
#define VA_SIZE_CAM_CALL1   0x4C8327   /* arrow sprite draw 0x4C82C0: call Player camera, then reads only +0xA8 */
#define VA_SIZE_CAM_CALL2   0x4C838F
#define CAM_UI_SCALE        0xA8
#define ARROWS              17
#define ARROW_SIZE          0x7C
#define ARROW_SHOWN         0x2D       /* set by the tick update: on screen / in range */
#define ARROW_KEEP          0x0C       /* x, y, direction */

typedef void (__fastcall *ThisNoArgs)(void *, void *);
typedef BYTE (__fastcall *ThisBool)(void *, void *);
typedef void *(__fastcall *ThisPtr)(void *, void *);

static BOOL g_in_draw;

static void *__fastcall pos_camera(void *player, void *edx)
{
    void *view = *(void **)VA_VIEW_CAMERA;
    if (g_in_draw && view) return view;
    return ((ThisPtr)VA_PLAYER_CAM)(player, edx);
}

/* the camera for the arrow sprite size: a copy of the scale field only, the world's scale */
static void *__fastcall size_camera(void *player, void *edx)
{
    static BYTE fake[CAM_UI_SCALE + 4];
    BYTE *cam = ((ThisPtr)VA_PLAYER_CAM)(player, edx);
    LONG s = zoom_world_scale();
    if (!cam || s <= 0) return cam;
    *(LONG *)(fake + CAM_UI_SCALE) = s;
    static LONG logged_s;
    if (s != logged_s && (!logged_s || s * 10 < logged_s * 9 || s * 9 > logged_s * 10)) {   /* changes of 10% or more */
        logged_s = s;
        gl_log("arrows: marker size x%.2f (screen width / 640: x%.2f)", s / 16384.0, *(LONG *)(cam + CAM_UI_SCALE) / 16384.0);
    }
    return fake;
}

static void __fastcall arrows_draw(BYTE *mgr, void *edx)
{
    BYTE *view = *(BYTE **)VA_VIEW_CAMERA;
    if (view) {
        LONG s = zoom_world_scale(), ui = *(LONG *)(view + CAM_UI_SCALE);   /* the placement's offsets: world scale too */
        if (s > 0) *(LONG *)(view + CAM_UI_SCALE) = s;
        g_in_draw = TRUE;
        for (int i = 0; i < ARROWS; i++) {
            BYTE *a = mgr + i * ARROW_SIZE, save[ARROW_SIZE];
            if (((ThisBool)VA_ARROW_HIDDEN)(a, NULL) || !a[ARROW_SHOWN] || !*(void **)(a + 0x78)) continue;
            memcpy(save, a, ARROW_SIZE);
            ((ThisNoArgs)VA_ARROW_POS)(a, NULL);
            memcpy(a + ARROW_KEEP, save + ARROW_KEEP, ARROW_SIZE - ARROW_KEEP);
            static int logged;
            if (logged < 3 && (*(LONG *)a != *(LONG *)save || *(LONG *)(a + 4) != *(LONG *)(save + 4))) {
                logged++;
                gl_log("arrows: arrow %d moved from %ld,%ld to %ld,%ld (screen, Fix16)", i,
                       *(LONG *)save, *(LONG *)(save + 4), *(LONG *)a, *(LONG *)(a + 4));
            }
        }
        g_in_draw = FALSE;
        *(LONG *)(view + CAM_UI_SCALE) = ui;
    }
    ((ThisNoArgs)VA_ARROWS_DRAW)(mgr, edx);
}

static BOOL call_is(DWORD at, DWORD target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    return p[0] == 0xE8 && at + 5 + *(LONG *)(p + 1) == target;
}

static void set_call(DWORD at, void *target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    LONG rel = (LONG)((DWORD)(ULONG_PTR)target - (at + 5));
    DWORD old;
    VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
}

void arrows_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_ARROWFIX", v, sizeof v) && v[0] == '0') { gl_log("arrows: off (GTA2_ARROWFIX=0)"); return; }
    if (!call_is(VA_ARROWS_DRAW_CALL, VA_ARROWS_DRAW) || !call_is(VA_POS_CAM_CALL, VA_PLAYER_CAM)) {
        gl_log("arrows: unknown gta2.exe, markers stay per tick");
        return;
    }
    set_call(VA_POS_CAM_CALL, (void *)pos_camera);
    set_call(VA_ARROWS_DRAW_CALL, (void *)arrows_draw);
    if (call_is(VA_SIZE_CAM_CALL1, VA_PLAYER_CAM) && call_is(VA_SIZE_CAM_CALL2, VA_PLAYER_CAM)) {
        set_call(VA_SIZE_CAM_CALL1, (void *)size_camera);
        set_call(VA_SIZE_CAM_CALL2, (void *)size_camera);
    }
    gl_log("arrows: placed with the drawn camera every frame");
}
