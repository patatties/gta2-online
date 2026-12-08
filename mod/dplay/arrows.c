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
 * Smooth: the camera of a 60 fps frame is blended between two ticks (fps.c), but the target's position (the
 * arrow's trace, +0x78: x, y, z at +0x14) and the player's ped (+0x1AC..+0x1B4) were still those of the last
 * tick, so markers jittered against the moving picture (the user). Both are recorded after every tick and, while
 * the placement runs in a blended frame, set to the same blend as the sprites (fps_draw_alpha), then put back.
 *
 * Size: the arrow sprite is drawn (0x4C82C0) at the camera's ui scale (+0xA8, screen width / 640), so on a wide,
 * high resolution screen with the zoom-out it was far bigger than the world around it (the user: "gigantic at a
 * higher resolution"). Its two camera calls (0x4C8327, 0x4C838F, which only read +0xA8) now get a camera whose
 * scale is the drawn world's (zoom.c: ui scale x zoom-out x Hor+), so markers keep their original size relative
 * to cars and peds. The placement's screen offsets (64 x the scale) get the world's scale too while it runs.
 * 0.4.65: that made the target arrows tiny with the zoom-out (the user on 1920x1080: "the marker is very small,
 * pointing to the other player; it should just scale along"). Target arrows are HUD: they now get the HUD's scale
 * (widehud.c: screen height / 480 on screens wider than 4:3, width / 640 else), for the sprite and the placement
 * offsets, so they have the same size on the screen at every resolution and zoom (at the original zoom that is
 * the world's scale, as before). The roof arrow points at the player's own ped and keeps the world's scale.
 *
 * The arrow that shows the player under a roof (Hud + 0x2844: x, y, direction, shown +0xA; placed per tick by
 * 0x4C73A0, drawn by 0x4C74A0 from DrawGui at 0x4CA466) gets the same: placed again every frame with the view
 * camera (its camera call 0x4C7476) and the blended ped, and drawn at the world's scale (camera call 0x4C74C9).
 */
#include "gta2online.h"
#include <string.h>
#include <stdlib.h>

#define VA_ARROWS_DRAW_CALL 0x4CA4D8   /* Hud::DrawGui: call ArrowManager draw (ecx = Hud + 0x1F18) */
#define VA_ARROWS_DRAW      0x4C84C0
#define VA_ARROW_POS        0x4C7FC0   /* thiscall(arrow): screen position from the camera */
#define VA_POS_CAM_CALL     0x4C813C   /* in it: call Player camera 0x434900 (thiscall, ecx = Player) */
#define VA_PLAYER_CAM       0x434900
#define VA_ARROW_HIDDEN     0x4C6F80   /* thiscall(arrow) -> al: not in use */
#define VA_VIEW_CAMERA      0x5E3CC4   /* camera the world is drawn with (this frame) */
#define VA_SIZE_CAM_CALL1   0x4C8327   /* arrow sprite draw 0x4C82C0: call Player camera, then reads only +0xA8 */
#define VA_SIZE_CAM_CALL2   0x4C838F
#define VA_ROOF_DRAW_CALL   0x4CA466   /* Hud::DrawGui: call roof arrow draw (ecx = Hud + 0x2844) */
#define VA_ROOF_DRAW        0x4C74A0
#define VA_ROOF_POS         0x4C73A0   /* thiscall(roof arrow): per tick placement */
#define VA_ROOF_POS_CAM     0x4C7476   /* in it: call Player camera before world to screen */
#define VA_ROOF_SIZE_CAM    0x4C74C9   /* in the draw: call Player camera, then reads only +0xA8 */
#define VA_PLAYER_PED       0x4A5130   /* thiscall(Player) -> Ped * */
#define G_GAME              (*(BYTE *volatile *)0x5EB4FC)
#define G_HUD               (*(BYTE *volatile *)0x672F40)   /* Hud: deleted at a game's end, made anew for the next */
#define HUD_ARROWS          0x1F18     /* the arrow manager in the Hud */
#define GAME_PLAYER         0x38
#define PED_POS             0x1AC      /* Fix16 x, y, z */
#define TRACE_POS           0x14
#define CAM_UI_SCALE        0xA8
#define CAM_WIDTH           0x68
#define CAM_HEIGHT          0x6C
#define ARROWS              17
#define ARROW_SIZE          0x7C
#define ARROW_SHOWN         0x2D       /* set by the tick update: on screen / in range */
#define ARROW_TRACE         0x78
#define ARROW_KEEP          0x0C       /* x, y, direction */
#define ROOF_SHOWN          0x0A
#define SNAP                (2 << 14)  /* more than 2 blocks in one tick: a jump, as fps.c */

typedef void (__fastcall *ThisNoArgs)(void *, void *);
typedef BYTE (__fastcall *ThisBool)(void *, void *);
typedef void *(__fastcall *ThisPtr)(void *, void *);

static BOOL g_in_draw;

/* positions after the last two ticks, of the arrows' targets and of the player's ped */
typedef struct { BYTE *p; LONG prev[3], cur[3]; int n; } Track;
static Track g_trace[ARROWS], g_ped;

static void track(Track *t, BYTE *p, int ofs)
{
    if (!p) { t->p = NULL; t->n = 0; return; }
    if (p != t->p) { t->p = p; t->n = 0; }
    memcpy(t->prev, t->cur, sizeof t->prev);
    memcpy(t->cur, p + ofs, sizeof t->cur);
    if (t->n < 2) t->n++;
}

static BYTE *player_ped(void)
{
    BYTE *game = G_GAME, *pl = game ? *(BYTE **)(game + GAME_PLAYER) : NULL;
    return pl ? ((ThisPtr)VA_PLAYER_PED)(pl, NULL) : NULL;
}

/* The arrow manager is read from the live Hud pointer at every tick, never kept. gta2.exe deletes the Hud when a
 * game ends and makes a new one for the next game in the same process (replay previous area, next area, a new
 * start from the frontend). Up to 0.4.70 the manager the first draw passed in was kept, so the first tick of the
 * next game read the arrows' target pointers out of the freed Hud and crashed (DPLAYX.dll+1CA4; the user:
 * "replay previous area" crashed to the desktop). */
static BYTE *g_hud;

static void after_tick(void)
{
    BYTE *hud = G_HUD;
    if (hud != g_hud) {                /* another game: nothing of the last one's positions is blended */
        g_hud = hud;
        memset(g_trace, 0, sizeof g_trace);
        memset(&g_ped, 0, sizeof g_ped);
    }
    track(&g_ped, player_ped(), PED_POS);
    for (int i = 0; i < ARROWS; i++) {
        BYTE *a = hud ? hud + HUD_ARROWS + i * ARROW_SIZE : NULL;
        track(&g_trace[i], a ? *(BYTE **)(a + ARROW_TRACE) : NULL, TRACE_POS);
    }
}

/* sets the blended position (if the tracked thing is still where the last tick left it); returns TRUE if set */
static BOOL blend_in(Track *t, BYTE *p, int ofs, int alpha, LONG save[3])
{
    LONG *pos = (LONG *)(p + ofs);
    if (alpha < 0 || !p || p != t->p || t->n < 2 || memcmp(pos, t->cur, sizeof t->cur)) return FALSE;
    for (int i = 0; i < 3; i++) if (labs(t->cur[i] - t->prev[i]) > SNAP) return FALSE;
    memcpy(save, pos, 3 * sizeof(LONG));
    for (int i = 0; i < 3; i++) pos[i] = t->prev[i] + (LONG)(((long long)(t->cur[i] - t->prev[i]) * alpha) >> 8);
    return TRUE;
}

static void *__fastcall pos_camera(void *player, void *edx)
{
    void *view = *(void **)VA_VIEW_CAMERA;
    if (g_in_draw && view) return view;
    return ((ThisPtr)VA_PLAYER_CAM)(player, edx);
}

/* the HUD's scale (as widehud.c): screen height / 480 on screens wider than 4:3, else the game's width / 640 */
static LONG hud_scale(void)
{
    BYTE *cam = *(BYTE **)VA_VIEW_CAMERA;
    if (!cam) return 0;
    int cw = *(int *)(cam + CAM_WIDTH), ch = *(int *)(cam + CAM_HEIGHT);
    if (cw > 0 && ch > 0 && cw * 3 > ch * 4) return (LONG)((long long)ch * (1 << 14) / 480);
    return *(LONG *)(cam + CAM_UI_SCALE);
}

/* a camera for an arrow sprite size: a copy of the scale field only, set to s */
static void *size_cam(void *player, void *edx, LONG s, LONG *logged_s, const char *what)
{
    static BYTE fake[CAM_UI_SCALE + 4];
    BYTE *cam = ((ThisPtr)VA_PLAYER_CAM)(player, edx);
    if (!cam || s <= 0) return cam;
    *(LONG *)(fake + CAM_UI_SCALE) = s;
    if (s != *logged_s && (!*logged_s || s * 10 < *logged_s * 9 || s * 9 > *logged_s * 10)) {   /* changes of 10% or more */
        *logged_s = s;
        gl_log("arrows: %s size x%.2f (screen width / 640: x%.2f, world x%.2f)", what, s / 16384.0,
               *(LONG *)(cam + CAM_UI_SCALE) / 16384.0, zoom_world_scale() / 16384.0);
    }
    return fake;
}

/* target arrows: the HUD's scale; the roof arrow: the drawn world's scale */
static LONG g_logged_marker, g_logged_roof;
static void *__fastcall size_camera_hud(void *player, void *edx) { return size_cam(player, edx, hud_scale(), &g_logged_marker, "marker"); }
static void *__fastcall size_camera(void *player, void *edx) { return size_cam(player, edx, zoom_world_scale(), &g_logged_roof, "roof arrow"); }

/* runs fn with the view camera, the world's scale and the blended ped (and trace) in place; puts them back */
typedef struct { BYTE *view; LONG ui; BYTE *ped; LONG ped_save[3]; BOOL ped_set; int alpha; } Frame;

static BOOL frame_begin(Frame *f, LONG s)
{
    f->view = *(BYTE **)VA_VIEW_CAMERA;
    if (!f->view) return FALSE;
    f->alpha = fps_draw_alpha();
    f->ui = *(LONG *)(f->view + CAM_UI_SCALE);   /* the placement's offsets: the sprite's scale too */
    if (s > 0) *(LONG *)(f->view + CAM_UI_SCALE) = s;
    f->ped = player_ped();
    f->ped_set = blend_in(&g_ped, f->ped, PED_POS, f->alpha, f->ped_save);
    g_in_draw = TRUE;
    return TRUE;
}

static void frame_end(Frame *f)
{
    g_in_draw = FALSE;
    if (f->ped_set) memcpy(f->ped + PED_POS, f->ped_save, sizeof f->ped_save);
    *(LONG *)(f->view + CAM_UI_SCALE) = f->ui;
}

static void __fastcall arrows_draw(BYTE *mgr, void *edx)
{
    Frame f;
    if (frame_begin(&f, hud_scale())) {
        for (int i = 0; i < ARROWS; i++) {
            BYTE *a = mgr + i * ARROW_SIZE, save[ARROW_SIZE];
            BYTE *trace = *(BYTE **)(a + ARROW_TRACE);
            if (((ThisBool)VA_ARROW_HIDDEN)(a, NULL) || !a[ARROW_SHOWN] || !trace) continue;
            LONG tsave[3];
            BOOL tset = trace != f.ped && blend_in(&g_trace[i], trace, TRACE_POS, f.alpha, tsave);
            memcpy(save, a, ARROW_SIZE);
            ((ThisNoArgs)VA_ARROW_POS)(a, NULL);
            memcpy(a + ARROW_KEEP, save + ARROW_KEEP, ARROW_SIZE - ARROW_KEEP);
            if (tset) memcpy(trace + TRACE_POS, tsave, sizeof tsave);
            static int logged;
            if (logged < 3 && (*(LONG *)a != *(LONG *)save || *(LONG *)(a + 4) != *(LONG *)(save + 4))) {
                logged++;
                gl_log("arrows: arrow %d moved from %ld,%ld to %ld,%ld (screen, Fix16)", i,
                       *(LONG *)save, *(LONG *)(save + 4), *(LONG *)a, *(LONG *)(a + 4));
            }
        }
        frame_end(&f);
    }
    ((ThisNoArgs)VA_ARROWS_DRAW)(mgr, edx);
}

static void __fastcall roof_draw(BYTE *roof, void *edx)
{
    Frame f;
    if (roof[ROOF_SHOWN] && frame_begin(&f, zoom_world_scale())) {
        BYTE save[0x0C];
        memcpy(save, roof, sizeof save);
        ((ThisNoArgs)VA_ROOF_POS)(roof, NULL);
        if (!roof[ROOF_SHOWN]) memcpy(roof, save, sizeof save);   /* hidden at the blended spot: keep the tick's */
        roof[ROOF_SHOWN] = save[ROOF_SHOWN];
        frame_end(&f);
    }
    ((ThisNoArgs)VA_ROOF_DRAW)(roof, edx);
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
        set_call(VA_SIZE_CAM_CALL1, (void *)size_camera_hud);
        set_call(VA_SIZE_CAM_CALL2, (void *)size_camera_hud);
    }
    if (call_is(VA_ROOF_DRAW_CALL, VA_ROOF_DRAW) && call_is(VA_ROOF_POS_CAM, VA_PLAYER_CAM) && call_is(VA_ROOF_SIZE_CAM, VA_PLAYER_CAM)) {
        set_call(VA_ROOF_POS_CAM, (void *)pos_camera);
        set_call(VA_ROOF_SIZE_CAM, (void *)size_camera);
        set_call(VA_ROOF_DRAW_CALL, (void *)roof_draw);
    }
    tick_add(NULL, after_tick);
    gl_log("arrows: placed with the drawn camera every frame, blended between ticks");
}
