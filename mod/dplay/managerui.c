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
 */
#include "gta2online.h"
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
    video_hide(p);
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

static LRESULT CALLBACK ret_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT *m = (const CWPRETSTRUCT *)l;
        if (m->message == WM_INITDIALOG || (m->message == WM_SHOWWINDOW && m->wParam) || m->message == WM_COMMAND) {
            char cls[16];
            if (GetClassNameA(m->hwnd, cls, sizeof cls) && !strcmp(cls, "#32770") && GetParent(m->hwnd)) tidy(m->hwnd);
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
