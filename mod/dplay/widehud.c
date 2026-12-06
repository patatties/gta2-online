/* The game's HUD on wide screens (gta2.exe 9.6f). The HUD is laid out on a 640x480 screen and drawn through two
 * primitives that multiply position and size by the camera's ui scale (+0xA8 of the view camera 0x5E3CC4, screen
 * WIDTH / 640): a sprite (0x4C71B0, the mission giver's face, hearts, $ sign, wanted level, ...), a text (0x4C7280)
 * and a digit (0x44B490: score, multiplier, lives). On a screen wider than 4:3 everything got the width's scale: so big that whatever sits low on the
 * 640x480 screen landed below the picture. On 3440x1440 (scale 5.4) y 443 is pixel 2380: the briefing (face at
 * 32,443 and its text above y 480) was never seen (the user: no briefing text and head at a mission phone).
 *
 * Now, on screens wider than 4:3, the three primitives are replaced at their call sites by the same draws with:
 * - size and y at the HEIGHT's scale (height / 480), so the HUD has its original size relative to the screen
 *   height and the bottom of the 640x480 layout is the bottom of the screen;
 * - x anchored to the side the element belongs to: the left third of the layout to the left edge, the right
 *   third to the right edge (score, hearts in the corner), the middle third to the centre. A text is anchored by
 *   its own centre (width from the game's 0x4CB0C0), so centred texts stay centred.
 * 4:3 (and narrower) screens keep the original. Drawing only: nothing of the simulation changes. The player
 * names above peds (0x4C78A0) are placed at their ped with the view camera and drawn at the HUD's scale (name_text).
 * GTA2_WIDEHUD=0 (or GTA2_HUDSCALE=0) turns it off (A/B tests).
 */
#include "gta2online.h"
#include <string.h>

#define VA_FIGURE      0x4C71B0   /* stdcall (type, id, x, y, rot, a6..a9): Fix16 640x480 position */
#define VA_TEXT        0x4C7280   /* stdcall (str, x, y, font, a5..a8) */
#define VA_DRAW_SPRITE 0x4CBA50   /* stdcall (type, id, x, y, rot, scale, a6..a9, 0): screen pixels, Fix16 */
#define VA_DRAW_TEXT   0x4CC100   /* stdcall (str, x, y, font, scale, a5..a8) */
#define VA_DIGIT       0x44B490   /* stdcall (a1, x, y, a4, a5, a6, a7, a8) */
#define VA_DRAW_DIGIT  0x4CBDB0   /* stdcall (a1, x, y, a4, a5, a6, scale, a7, a8) */
#define VA_TEXT_WIDTH  0x4CB0C0   /* stdcall (str, font) -> width in 640x480 units */
#define VA_NAMES_BEGIN 0x4C78A0   /* player names above peds: own placement (name_text) */
#define VA_NAMES_END   0x4C7A30
#define VA_VIEW_CAMERA 0x5E3CC4
#define CAM_WIDTH      0x68
#define CAM_HEIGHT     0x6C
#define CAM_UI_SCALE   0xA8
#define ONE            (1 << 14)  /* Fix16 */

typedef void (__stdcall *Figure_t)(DWORD, DWORD, LONG, LONG, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef void (__stdcall *Text_t)(DWORD, LONG, LONG, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef void (__stdcall *Sprite_t)(DWORD, DWORD, LONG, LONG, DWORD, LONG, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef void (__stdcall *DrawText_t)(DWORD, LONG, LONG, DWORD, LONG, DWORD, DWORD, DWORD, DWORD);
typedef void (__stdcall *Digit_t)(DWORD, LONG, LONG, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef void (__stdcall *DrawDigit_t)(DWORD, LONG, LONG, DWORD, DWORD, DWORD, LONG, DWORD, DWORD);
typedef int (__stdcall *Width_t)(DWORD, DWORD);

static BOOL g_on;   /* installed (gta2.exe known, not GTA2_WIDEHUD=0) */
static LONG mul(LONG a, LONG b) { return (LONG)(((long long)a * b) >> 14); }

/* the scales for this frame: sx = width / 640 (the game's), sy = height / 480; FALSE: not wider than 4:3 */
static BOOL scales(LONG *sx, LONG *sy, LONG *w)
{
    BYTE *cam = *(BYTE **)VA_VIEW_CAMERA;
    if (!cam) return FALSE;
    int cw = *(int *)(cam + CAM_WIDTH), ch = *(int *)(cam + CAM_HEIGHT);
    if (cw <= 0 || ch <= 0) return FALSE;
    static int logged_w, logged_h;   /* one log line per screen size */
    if (cw != logged_w || ch != logged_h) {
        logged_w = cw; logged_h = ch;
        if (cw * 3 <= ch * 4) gl_log("wide hud: %dx%d is not wider than 4:3, HUD as the original (width / 640)", cw, ch);
        else gl_log("wide hud: %dx%d, HUD scale %d/1000 (height / 480; the game's width / 640 = %d/1000)", cw, ch, ch * 1000 / 480, cw * 1000 / 640);
    }
    if (cw * 3 <= ch * 4) return FALSE;
    *sx = *(LONG *)(cam + CAM_UI_SCALE);
    *sy = (LONG)((long long)ch * ONE / 480);
    *w = cw * ONE;
    return *sx > 0 && *sy > 0;
}

/* x (Fix16, 640 units) to screen, anchored by where `centre` (640 units) lies */
static LONG map_x(LONG x, int centre, LONG sy, LONG w)
{
    if (centre < 640 / 3) return mul(x, sy);
    if (centre > 640 * 2 / 3) return w - mul(640 * ONE - x, sy);
    return w / 2 + mul(x - 320 * ONE, sy);
}

/* HUD panels made of several sprites around the screen's centre (x = 320 +- half the width): every piece is
 * anchored to the centre, else a wide panel's ends went to the screen edges and it fell apart in three.
 * 0x4C9890: the area name sign ("JESUS SAVES", pieces at x 155..485); 0x4C94F0: the centred message box
 * (ends + middle, width follows the text). Their texts are centred too. */
static BOOL centred_group(DWORD ra)
{
    return (ra >= 0x4C9890 && ra < 0x4C9A3C) || (ra >= 0x4C94F0 && ra < 0x4C9680);
}

static void __stdcall figure(DWORD type, DWORD id, LONG x, LONG y, DWORD rot, DWORD a6, DWORD a7, DWORD a8, DWORD a9)
{
    LONG sx, sy, w;
    if (!scales(&sx, &sy, &w)) { ((Figure_t)VA_FIGURE)(type, id, x, y, rot, a6, a7, a8, a9); return; }
    int anchor = centred_group((DWORD)(ULONG_PTR)__builtin_return_address(0)) ? 320 : x >> 14;
    ((Sprite_t)VA_DRAW_SPRITE)(type, id, map_x(x, anchor, sy, w), mul(y, sy), rot, sy, a6, a7, a8, a9, 0);
}

void __stdcall widehud_text(DWORD str, LONG x, LONG y, DWORD font, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    LONG sx, sy, w;
    if (!g_on || !str || !scales(&sx, &sy, &w)) { ((Text_t)VA_TEXT)(str, x, y, font, a5, a6, a7, a8); return; }
    int width = ((Width_t)VA_TEXT_WIDTH)(str, font), left = x >> 14, anchor;
    if (width < 0 || width > 4 * 640) width = 0;
    int centre = left + width / 2;
    if ((centre >= 320 - 16 && centre <= 320 + 16)                        /* centred text */
        || centred_group((DWORD)(ULONG_PTR)__builtin_return_address(0))) anchor = 320;
    else if (left < 640 / 3) anchor = 0;                                   /* starts on the left: the briefing at 64 */
    else if (left > 640 * 2 / 3) anchor = 640;
    else anchor = centre < 320 ? 0 : 640;
    ((DrawText_t)VA_DRAW_TEXT)(str, map_x(x, anchor, sy, w), mul(y, sy), font, sy, a5, a6, a7, a8);
}

static void __stdcall digit(DWORD a1, LONG x, LONG y, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    LONG sx, sy, w;
    if (!scales(&sx, &sy, &w)) { ((Digit_t)VA_DIGIT)(a1, x, y, a4, a5, a6, a7, a8); return; }
    ((DrawDigit_t)VA_DRAW_DIGIT)(a1, map_x(x, x >> 14, sy, w), mul(y, sy), a4, a5, a6, sy, a7, a8);
}

/* A multiplayer player's name above the ped (Hud names loop 0x4C78A0, debug setting show_player_names, on by
 * default). The game places it with the GAME camera (0x434900 at 0x4C78C7) and a fixed 640x480 projection
 * (0x40CFC0 at 0x4C7966: centre 320,240), then draws it at screen width / 640. On a wide screen that put the label
 * far below the ped (y 240 x 5.4 = 1290 on 1440 high), and with the zoom-out / Hor+ view it was off its ped too.
 * Now the loop gets the VIEW camera (the one the world is drawn with: also its on-screen check, 0x41E710) and the
 * projection the HUD arrows use (0x4B90E0, same arguments, screen pixels Fix16), and the text is drawn at those
 * pixels (its top left at the ped, as before) at the HUD's scale (height / 480 on wide screens, width / 640 else).
 * Drawing only: the loop reads, never writes, game state. */
#define VA_NAME_CALL     0x4C79AE   /* call 0x4C7280 (text) */
#define VA_NAME_CAM_CALL 0x4C78C7   /* call 0x434900 (Player's game camera) */
#define VA_NAME_PROJ     0x4C7966   /* call 0x40CFC0 (world to 640x480) */
#define VA_PLAYER_CAM    0x434900
#define VA_PROJ_640      0x40CFC0
#define VA_PROJ_PIXELS   0x4B90E0
static void *__fastcall name_camera(void *player, void *edx)
{
    void *view = *(void **)VA_VIEW_CAMERA;
    return view ? view : ((void *(__fastcall *)(void *, void *))VA_PLAYER_CAM)(player, edx);
}
static void __stdcall name_text(DWORD str, LONG x, LONG y, DWORD font, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    LONG sx, sy, w;
    BYTE *cam = *(BYTE **)VA_VIEW_CAMERA;
    if (!str || !cam) return;
    LONG s = scales(&sx, &sy, &w) ? sy : *(LONG *)(cam + CAM_UI_SCALE);
    ((DrawText_t)VA_DRAW_TEXT)(str, x, y, font, s, a5, a6, a7, a8);
}

static BOOL call_is(DWORD at, DWORD target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    return p[0] == 0xE8 && at + 5 + *(LONG *)(p + 1) == target;
}
static void set_call(DWORD at, void *target)
{
    LONG rel = (LONG)((DWORD)(ULONG_PTR)target - (at + 5));
    DWORD old;
    VirtualProtect((void *)(ULONG_PTR)(at + 1), 4, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)(ULONG_PTR)(at + 1), &rel, 4);
    VirtualProtect((void *)(ULONG_PTR)(at + 1), 4, old, &old);
}

/* every call of the primitives (E8 rel32 to them) in the HUD code, except the player names */
static int redirect(DWORD target, void *with, DWORD from, DWORD to)
{
    int n = 0;
    for (BYTE *p = (BYTE *)(ULONG_PTR)from; p < (BYTE *)(ULONG_PTR)to; p++) {
        if (p[0] != 0xE8 || (DWORD)(ULONG_PTR)p + 5 + *(LONG *)(p + 1) != target) continue;
        DWORD at = (DWORD)(ULONG_PTR)p;
        if (at >= VA_NAMES_BEGIN && at < VA_NAMES_END) continue;
        LONG rel = (LONG)((DWORD)(ULONG_PTR)with - (at + 5));
        DWORD old;
        VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old);
        memcpy(p + 1, &rel, 4);
        VirtualProtect(p + 1, 4, old, &old);
        n++;
    }
    return n;
}

/* test mode: GTA2_TEST_BRIEF=<text key> shows that briefing once, 10 s in (to see where it is drawn) */
#define VA_SET_BRIEF 0x4C6750   /* thiscall Hud_Brief (Hud 0x672F40 + 0xE4) (priority, key) */
static char g_test_brief[16];
static void brief_tick(void)
{
    static int n;
    BYTE *hud = *(BYTE **)0x672F40;
    if (++n != 300 || !hud) return;
    ((void (__fastcall *)(void *, void *, int, const char *))VA_SET_BRIEF)(hud + 0xE4, NULL, 3, g_test_brief);
    gl_log("wide hud: test briefing '%s' shown", g_test_brief);
}

void widehud_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    /* test mode: GTA2_TEST_OWNNAME=1 also labels the local player (the names loop skips it with the jne at
     * 0x4C78ED), so a name is on screen in a LAN test where the players start far apart. Drawing only. */
    static const BYTE own_jne[] = { 0x0F, 0x85, 0xC0, 0x00, 0x00, 0x00 };
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && GetEnvironmentVariableA("GTA2_TEST_OWNNAME", v, sizeof v)
        && !memcmp((void *)0x4C78ED, own_jne, sizeof own_jne)) {
        static const BYTE nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        DWORD old;
        VirtualProtect((void *)0x4C78ED, 6, PAGE_EXECUTE_READWRITE, &old);
        memcpy((void *)0x4C78ED, nops, 6);
        VirtualProtect((void *)0x4C78ED, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), NULL, 0);
        gl_log("wide hud: test: the local player's name is shown too");
    }
    if ((GetEnvironmentVariableA("GTA2_WIDEHUD", v, sizeof v) && v[0] == '0') || (GetEnvironmentVariableA("GTA2_HUDSCALE", v, sizeof v) && v[0] == '0')) {
        gl_log("wide hud: off (GTA2_WIDEHUD=0 / GTA2_HUDSCALE=0)");
        return;
    }
    static const BYTE fig_head[] = { 0x51, 0x56, 0x8B, 0x35, 0xC4, 0x3C, 0x5E, 0x00, 0x81, 0xC6, 0xA8, 0x00, 0x00, 0x00 };
    static const BYTE txt_head[] = { 0x51, 0x56, 0x8B, 0x35, 0xC4, 0x3C, 0x5E, 0x00, 0x81, 0xC6, 0xA8, 0x00, 0x00, 0x00 };
    if (memcmp((void *)VA_FIGURE, fig_head, sizeof fig_head) || memcmp((void *)VA_TEXT, txt_head, sizeof txt_head)) {
        gl_log("wide hud: unknown gta2.exe, HUD unchanged");
        return;
    }
    static const BYTE dig_head[] = { 0x51, 0x56, 0x8B, 0x35, 0xC4, 0x3C, 0x5E, 0x00, 0x81, 0xC6, 0xA8, 0x00, 0x00, 0x00 };
    g_on = TRUE;
    int nd = memcmp((void *)VA_DIGIT, dig_head, sizeof dig_head) ? 0 : redirect(VA_DIGIT, (void *)digit, 0x44B000, 0x44C000);
    int nf = redirect(VA_FIGURE, (void *)figure, 0x4C0000, 0x4CB000), nt = redirect(VA_TEXT, (void *)widehud_text, 0x4C0000, 0x4CB000);
    int nn = call_is(VA_NAME_CALL, VA_TEXT) && call_is(VA_NAME_CAM_CALL, VA_PLAYER_CAM) && call_is(VA_NAME_PROJ, VA_PROJ_640);
    if (nn) {
        set_call(VA_NAME_CAM_CALL, (void *)name_camera);
        set_call(VA_NAME_PROJ, (void *)(ULONG_PTR)VA_PROJ_PIXELS);
        set_call(VA_NAME_CALL, (void *)name_text);
    }
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    if (GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && GetEnvironmentVariableA("GTA2_TEST_BRIEF", g_test_brief, sizeof g_test_brief))
        tick_add(brief_tick, NULL);
    gl_log("wide hud: %d sprite, %d text and %d digit draws anchored to the screen edges on wide screens, player names %s", nf, nt, nd, nn ? "placed with the view camera at the HUD's scale" : "unchanged (unknown code)");
}
