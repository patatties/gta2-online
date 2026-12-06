/* GTA2 Manager: only settings that matter on a modern PC.
 *
 * The pages of the property sheet are tidied when they open (WH_CALLWNDPROCRET hook on the
 * manager's UI thread): outdated or harmful controls are hidden (their values stay as they are),
 * the rest is moved together. The exe itself is not changed.
 *
 * Video:  hidden: Frame Rate Control (the limiter stays on: without it the game runs too fast),
 *         renderer/device choice (Direct3D through dgVoodoo is the only right one),
 *         "Having video problems? / Special Recognition" (a fix for 1999 video cards).
 * Audio:  hidden: 3D Sound (hardware 3D audio does not exist any more).
 * The sheet shows our version in small grey text at the bottom left.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

static HHOOK g_hook;

static HWND item(HWND page, int id) { return GetDlgItem(page, id); }

static RECT rect_of(HWND page, HWND h)
{
    RECT r = { 0, 0, 0, 0 };
    if (h) { GetWindowRect(h, &r); MapWindowPoints(NULL, page, (POINT *)&r, 2); }
    return r;
}

static void hide(HWND page, int id)
{
    HWND h = item(page, id);
    if (h && (GetWindowLongA(h, GWL_STYLE) & WS_VISIBLE)) { ShowWindow(h, SW_HIDE); EnableWindow(h, FALSE); }
}

static void move_by(HWND page, HWND h, int dx, int dy)
{
    if (!h) return;
    RECT r = rect_of(page, h);
    SetWindowPos(h, NULL, r.left + dx, r.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void move_id(HWND page, int id, int dx, int dy) { move_by(page, item(page, id), dx, dy); }

/* child with this id and text (the gamma scale labels share id 0xFFFF) */
static HWND find_text(HWND page, const char *text)
{
    for (HWND h = GetWindow(page, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT)) {
        char t[64];
        GetWindowTextA(h, t, sizeof t);
        if (GetDlgCtrlID(h) == 0xFFFF && !strcmp(t, text)) return h;
    }
    return NULL;
}

/* ---------------------------------------------------------------- pages */

enum { V_FRAME_GRP = 1372, V_LIMITER = 1312, V_LIGHT_GRP = 1313, V_NOON = 1306, V_DUSK = 1309, V_RADIO = 1359,
       V_GAMMA_GRP = 1371, V_GAMMA = 1330, V_OPT_GRP = 1383, V_EXPLODE = 1382, V_MOVIE = 1384,
       V_SCREEN_GRP = 1374, V_RENDERER = 1301, V_DEVICE = 1277, V_RES = 1303,
       V_PROBLEM_GRP = 1381, V_SPECIAL = 1380,
       A_3D_GRP = 1383, A_3D = 1386, A_SFX_GRP = 1206 };

static void video_switches(HWND p);

static void video_hide(HWND p)
{
    hide(p, V_FRAME_GRP); hide(p, V_LIMITER);
    hide(p, V_RENDERER); hide(p, V_DEVICE);
    hide(p, V_PROBLEM_GRP); hide(p, V_SPECIAL);
}

static void video_layout(HWND p)
{
    const int gap = 10;
    /* left column: Lighting, Gamma, Display Options from the top */
    RECT frame = rect_of(p, item(p, V_FRAME_GRP));
    RECT light = rect_of(p, item(p, V_LIGHT_GRP));
    int dy = frame.top - light.top;
    move_id(p, V_LIGHT_GRP, 0, dy); move_id(p, V_NOON, 0, dy); move_id(p, V_DUSK, 0, dy); move_id(p, V_RADIO, 0, dy);

    light = rect_of(p, item(p, V_LIGHT_GRP));
    RECT gamma = rect_of(p, item(p, V_GAMMA_GRP));
    dy = light.bottom + gap - gamma.top;
    move_id(p, V_GAMMA_GRP, 0, dy); move_id(p, V_GAMMA, 0, dy);
    move_by(p, find_text(p, "30"), 0, dy); move_by(p, find_text(p, "0"), 0, dy);

    gamma = rect_of(p, item(p, V_GAMMA_GRP));
    RECT opt = rect_of(p, item(p, V_OPT_GRP));
    dy = gamma.bottom + gap - opt.top;
    move_id(p, V_OPT_GRP, 0, dy); move_id(p, V_EXPLODE, 0, dy); move_id(p, V_MOVIE, 0, dy);

    /* right column: the resolution list fills the Screen Mode box */
    HWND grp = item(p, V_SCREEN_GRP), res = item(p, V_RES);
    if (grp && res) {
        RECT g = rect_of(p, grp), r = rect_of(p, res);
        int top = g.top + 20;
        SetWindowPos(res, NULL, r.left, top, r.right - r.left, g.bottom - 10 - top, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowTextA(grp, "Resolution");
    }
    video_switches(p);
    video_hide(p);
}


/* gta2-online's own switches, in a box under Display Options: saved at once in our key of the settings file
 * (portreg_set_own) and used by the next game start (fps.c, texup.c). Players who want GTA2 exactly as it was
 * switch them off. */
#define ID_SW_GRP 0x7A30
#define ID_SW_FPS 0x7A31
#define ID_SW_TEX 0x7A32
#define ID_SW_GAME 0x7A33
#define ID_SW_FPSCOUNT 0x7A34
static const struct { int id; const char *text, *setting; int def; } g_switches[] = {
    { ID_SW_FPS, "60 fps drawing", "Smooth60fps", 1 },
    { ID_SW_TEX, "Smoother textures", "SmoothTextures", 1 },
    { ID_SW_GAME, "2027 gameplay", "Gameplay2027", 1 },
    { ID_SW_FPSCOUNT, "FPS counter", "FpsCounter", 0 },
};

static void video_switches(HWND p)
{
    if (item(p, ID_SW_GRP)) return;
    RECT opt = rect_of(p, item(p, V_OPT_GRP)), ex = rect_of(p, item(p, V_EXPLODE));
    if (opt.right <= opt.left) return;
    HFONT font = (HFONT)SendMessageA(p, WM_GETFONT, 0, 0);
    int n = (int)(sizeof g_switches / sizeof *g_switches), row = ex.bottom - ex.top + 3;
    int top = opt.bottom + 10, h = 18 + n * row + 6;
    HWND g = CreateWindowExA(0, "BUTTON", "gta2-online", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                             opt.left, top, opt.right - opt.left, h, p, (HMENU)ID_SW_GRP, NULL, NULL);
    SendMessageA(g, WM_SETFONT, (WPARAM)font, FALSE);
    for (int i = 0; i < n; i++) {
        HWND c = CreateWindowExA(0, "BUTTON", g_switches[i].text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 ex.left, top + 18 + i * row, ex.right - ex.left + 20, ex.bottom - ex.top, p,
                                 (HMENU)(INT_PTR)g_switches[i].id, NULL, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)font, FALSE);
        SendMessageA(c, BM_SETCHECK, portreg_get_own(g_switches[i].setting, g_switches[i].def) ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

static void switch_clicked(HWND page, int id)
{
    for (size_t i = 0; i < sizeof g_switches / sizeof *g_switches; i++)
        if (g_switches[i].id == id) {
            DWORD on = SendMessageA(item(page, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
            portreg_set_own(g_switches[i].setting, on);
            gl_log("manager: %s %s", g_switches[i].text, on ? "on" : "off");
        }
}
static void audio_hide(HWND p) { hide(p, A_3D_GRP); hide(p, A_3D); }

/* ---------------------------------------------------------------- hook */

#define MAX_DONE 16
static HWND g_done[MAX_DONE];

static BOOL first_time(HWND page)
{
    for (int i = 0; i < MAX_DONE; i++) if (g_done[i] == page) return FALSE;
    for (int i = 0; i < MAX_DONE; i++) if (!g_done[i] || !IsWindow(g_done[i])) { g_done[i] = page; return TRUE; }
    return TRUE;
}

static void tidy(HWND page)
{
    if (item(page, V_FRAME_GRP) && item(page, V_SCREEN_GRP)) {
        if (first_time(page)) video_layout(page); else video_hide(page);
    } else if (item(page, A_3D) && item(page, A_SFX_GRP)) {
        audio_hide(page);
    }
}

/* small grey "gta2-online x.y.z" at the bottom left of the property sheet, level with GTA2 / Quit */
#define ID_VERSION 0x7A21
static HWND g_version;

static void version_text(char *out, size_t cap)
{
    const char *next = update_ready();           /* update.c installed a newer version for the next start */
    if (next) snprintf(out, cap, "gta2-online %s (next start: %s)", GTA2_VERSION, next);
    else lstrcpynA(out, "gta2-online " GTA2_VERSION, (int)cap);
}

static void version_label(HWND sheet)
{
    HWND play = GetDlgItem(sheet, IDOK), tabs = GetDlgItem(sheet, 12320);
    if (!play || !tabs || GetDlgItem(sheet, ID_VERSION)) return;
    improvements_add(sheet);                     /* once per sheet: the "Improvements" tab (improvements.c) */
    RECT b = rect_of(sheet, play), t = rect_of(sheet, tabs);
    char text[96];
    version_text(text, sizeof text);
    HWND h = CreateWindowExA(0, "STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                             t.left + 2, b.top, b.left - t.left - 10, b.bottom - b.top, sheet, (HMENU)ID_VERSION, NULL, NULL);
    if (!h) return;
    SendMessageA(h, WM_SETFONT, SendMessageA(sheet, WM_GETFONT, 0, 0), FALSE);
    EnableWindow(h, FALSE);                      /* drawn in grey: subtle */
    g_version = h;
}

/* called from the update thread: the label belongs to the UI thread, so only a message with a timeout */
void managerui_update_notice(void)
{
    char text[96];
    version_text(text, sizeof text);
    if (g_version && IsWindow(g_version))
        SendMessageTimeoutA(g_version, WM_SETTEXT, 0, (LPARAM)text, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, NULL);
}

static LRESULT CALLBACK ret_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT *m = (const CWPRETSTRUCT *)l;
        if (m->message == WM_INITDIALOG || (m->message == WM_SHOWWINDOW && m->wParam) || m->message == WM_COMMAND) {
            char cls[16];
            if (GetClassNameA(m->hwnd, cls, sizeof cls) && !strcmp(cls, "#32770")) {
                if (GetParent(m->hwnd)) {
                    if (m->message == WM_COMMAND && HIWORD(m->wParam) == BN_CLICKED) switch_clicked(m->hwnd, LOWORD(m->wParam));
                    tidy(m->hwnd);
                }
                else version_label(m->hwnd);
            }
        }
    }
    return CallNextHookEx(g_hook, code, w, l);
}

void managerui_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2 manager.exe")) return;
    g_hook = SetWindowsHookExA(WH_CALLWNDPROCRET, ret_hook, NULL, GetCurrentThreadId());
    if (!g_hook) gl_log("manager: hook failed (%lu)", GetLastError());
}
