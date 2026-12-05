/* GTA2 Manager: only settings that matter on a modern PC.
 *
 * The pages of the property sheet are tidied when they open (WH_CALLWNDPROCRET hook on the
 * manager's UI thread): outdated or harmful controls are hidden (their values stay as they are),
 * the rest is moved together. The exe itself is not changed.
 *
 * Video:  hidden: Frame Rate Control (the limiter stays on: without it the game runs too fast),
 *         renderer/device choice (Direct3D through dgVoodoo is the only right one),
 *         "Having video problems? / Special Recognition" (a fix for 1999 video cards).
 *         added: "RTX path tracing (NVIDIA RTX)" and "RTX voices" (rtx.c), at the bottom.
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
       V_PROBLEM_GRP = 1381, V_SPECIAL = 1380, V_MODE_GRP = 1311, V_WINDOW = 1304, V_FULL = 1305, V_BANNER = 1376,
       A_3D_GRP = 1383, A_3D = 1386, A_SFX_GRP = 1206 };

static void rtx_ui_create(HWND p, int top);
static void rtx_command(HWND p, int id, int code);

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

    /* right column: Display Mode level with Display Options, the resolution list fills the box above it */
    opt = rect_of(p, item(p, V_OPT_GRP));
    RECT mode = rect_of(p, item(p, V_MODE_GRP));
    dy = opt.top - mode.top;
    move_id(p, V_MODE_GRP, 0, dy); move_id(p, V_WINDOW, 0, dy); move_id(p, V_FULL, 0, dy);
    mode = rect_of(p, item(p, V_MODE_GRP));
    HWND grp = item(p, V_SCREEN_GRP), res = item(p, V_RES);
    if (grp && res) {
        RECT g = rect_of(p, grp), r = rect_of(p, res);
        if (mode.top > g.top + 60) {
            g.bottom = mode.top - gap;
            SetWindowPos(grp, NULL, 0, 0, g.right - g.left, g.bottom - g.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        int top = g.top + 20;
        SetWindowPos(res, NULL, r.left, top, r.right - r.left, g.bottom - 10 - top, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowTextA(grp, "Resolution");
    }
    rtx_ui_create(p, opt.bottom > mode.bottom ? opt.bottom : mode.bottom);
    video_hide(p);
}

/* ---------------------------------------------------------------- RTX path tracing (rtx.c)
 * Two check boxes: the RTX renderer and the mod's voice pack, greyed out without an NVIDIA RTX card and in
 * the folder build. The first time RTX is switched on, the files are downloaded (~780 MB) in the background;
 * the line below the boxes shows the progress. Settings are written at once (our own key, portreg.c). */
enum { ID_RTX_GRP = 0x7A30, ID_RTX, ID_RTX_VOICES, ID_RTX_STATUS, ID_RTX_DONE };
static volatile LONG g_rtx_busy;
static BOOL g_rtx_busy_voices, g_test_ui;
static char g_rtx_err[512];

static void rtx_ui_refresh(HWND p)
{
    HWND on = item(p, ID_RTX), vo = item(p, ID_RTX_VOICES), st = item(p, ID_RTX_STATUS);
    if (!on || !vo || !st) return;
    char gpu[128], s[512];
    const char *dir = rtx_dir();
    BOOL have = rtx_gpu(gpu, sizeof gpu), installed = rtx_installed(), busy = g_rtx_busy != 0;
    BOOL rtx = portreg_own_dword("RTX", 0) && installed, voices = portreg_own_dword("RTXVoices", 1) != 0;
    SendMessageA(on, BM_SETCHECK, rtx || (busy && !g_rtx_busy_voices) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(vo, BM_SETCHECK, voices ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(on, dir && have && !busy);
    EnableWindow(vo, dir && have && !busy);
    if (busy) return;                            /* the download thread writes the status line */
    if (!dir) snprintf(s, sizeof s, "Only in the single-file GTA2.exe.");
    else if (!have) snprintf(s, sizeof s, "Needs an NVIDIA RTX graphics card (found: %s).", gpu[0] ? gpu : "none");
    else if (rtx) snprintf(s, sizeof s, "On: NVIDIA RTX Remix draws the game. F4 in the game: the RTX mod's settings.");
    else if (installed) snprintf(s, sizeof s, "Off. The RTX files stay in %s.", dir);
    else snprintf(s, sizeof s, "Downloads about 780 MB once from GitHub (NVIDIA RTX Remix + GTA2 RTX Remix mod).");
    SetWindowTextA(st, s);
}

static void rtx_progress(void *ctx, const char *status) { SetWindowTextA(item((HWND)ctx, ID_RTX_STATUS), status); }

static DWORD WINAPI rtx_thread(LPVOID page)
{
    BOOL ok = rtx_install(portreg_own_dword("RTXVoices", 1) != 0, rtx_progress, page, g_rtx_err, sizeof g_rtx_err);
    SendMessageA((HWND)page, WM_COMMAND, MAKEWPARAM(ID_RTX_DONE, ok), 0);
    return 0;
}

static BOOL rtx_confirm(HWND p, const char *text)
{
    if (g_test_ui) { gl_log("manager: RTX download confirmed (test mode)"); return TRUE; }
    return MessageBoxA(GetParent(p), text, "GTA2 - RTX path tracing", MB_YESNO | MB_ICONQUESTION) == IDYES;
}

static void rtx_start(HWND p, BOOL voices_only)
{
    InterlockedExchange(&g_rtx_busy, 1);
    g_rtx_busy_voices = voices_only;
    rtx_ui_refresh(p);
    HANDLE t = CreateThread(NULL, 0, rtx_thread, p, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&g_rtx_busy, 0); rtx_ui_refresh(p); }
}

static void rtx_command(HWND p, int id, int code)
{
    char q[1024];
    const char *dir = rtx_dir();
    if (id == ID_RTX_DONE) {
        InterlockedExchange(&g_rtx_busy, 0);
        if (code && !g_rtx_busy_voices) portreg_set_own_dword("RTX", 1);
        if (!code) gl_log("manager: RTX install failed: %s", g_rtx_err);
        rtx_ui_refresh(p);
        if (!code) {
            SetWindowTextA(item(p, ID_RTX_STATUS), g_rtx_err);
            if (!g_test_ui) MessageBoxA(GetParent(p), g_rtx_err, "GTA2 - RTX path tracing", MB_OK | MB_ICONWARNING);
        }
        return;
    }
    if (g_rtx_busy || !dir || (id != ID_RTX && id != ID_RTX_VOICES)) return;
    BOOL checked = SendMessageA(item(p, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
    gl_log("manager: %s %s", id == ID_RTX ? "RTX path tracing" : "RTX voices", checked ? "on" : "off");
    if (id == ID_RTX) {
        if (!checked) portreg_set_own_dword("RTX", 0);
        else if (rtx_installed()) portreg_set_own_dword("RTX", 1);
        else {
            snprintf(q, sizeof q, "RTX path tracing uses NVIDIA RTX Remix (Remix Plus 1.5.1) and the GTA2 RTX Remix Upgraded mod 1.3 "
                     "(MIT license, by kirmm3la, based on gebdag's gta2-rtx-remix).\n\n"
                     "They are downloaded once from their GitHub releases: about 780 MB, unpacked to about 1.5 GB in\n%s\n\n"
                     "Their own licenses apply. Download now?", dir);
            if (rtx_confirm(p, q)) rtx_start(p, FALSE);
        }
    } else {
        portreg_set_own_dword("RTXVoices", checked);
        if (checked && rtx_installed() && !rtx_voices_installed()) {
            snprintf(q, sizeof q, "The RTX voices come with the GTA2 RTX mod's download (about 490 MB from GitHub). Download it again for the voices?");
            if (rtx_confirm(p, q)) rtx_start(p, TRUE);
        }
    }
    rtx_ui_refresh(p);
}

static void rtx_ui_create(HWND p, int top)
{
    HWND light = item(p, V_LIGHT_GRP), screen = item(p, V_SCREEN_GRP), banner = item(p, V_BANNER);
    if (!light || !screen || item(p, ID_RTX_GRP)) return;
    char v[8];
    g_test_ui = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    RECT l = rect_of(p, light), s = rect_of(p, screen), b = rect_of(p, banner);
    top += 7;
    int bottom = banner ? b.top - 5 : top + 68, left = l.left, right = s.right;
    HFONT font = (HFONT)SendMessageA(p, WM_GETFONT, 0, 0);
    HWND h[4];
    h[0] = CreateWindowExA(0, "BUTTON", "RTX", WS_CHILD | WS_VISIBLE | BS_GROUPBOX, left, top, right - left, bottom - top, p, (HMENU)ID_RTX_GRP, NULL, NULL);
    h[1] = CreateWindowExA(0, "BUTTON", "RTX path tracing (NVIDIA RTX)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                           left + 12, top + 17, s.left - left - 16, 16, p, (HMENU)ID_RTX, NULL, NULL);
    h[2] = CreateWindowExA(0, "BUTTON", "RTX voices", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                           s.left + 12, top + 17, s.right - s.left - 24, 16, p, (HMENU)ID_RTX_VOICES, NULL, NULL);
    h[3] = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, left + 12, top + 37, right - left - 24, bottom - top - 40,
                           p, (HMENU)ID_RTX_STATUS, NULL, NULL);
    for (int i = 0; i < 4; i++) if (h[i]) SendMessageA(h[i], WM_SETFONT, (WPARAM)font, FALSE);
    char gpu[128];
    gl_log("manager: RTX option %s (graphics card: %s)", rtx_gpu(gpu, sizeof gpu) ? "available" : "greyed out", gpu[0] ? gpu : "none");
    rtx_ui_refresh(p);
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
static void version_label(HWND sheet)
{
    HWND play = GetDlgItem(sheet, IDOK), tabs = GetDlgItem(sheet, 12320);
    if (!play || !tabs || GetDlgItem(sheet, ID_VERSION)) return;
    improvements_add(sheet);                     /* once per sheet: the "Improvements" tab (improvements.c) */
    RECT b = rect_of(sheet, play), t = rect_of(sheet, tabs);
    HWND h = CreateWindowExA(0, "STATIC", "gta2-online " GTA2_VERSION, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                             t.left + 2, b.top, b.left - t.left - 10, b.bottom - b.top, sheet, (HMENU)ID_VERSION, NULL, NULL);
    if (!h) return;
    SendMessageA(h, WM_SETFONT, SendMessageA(sheet, WM_GETFONT, 0, 0), FALSE);
    EnableWindow(h, FALSE);                      /* drawn in grey: subtle */
}

static LRESULT CALLBACK ret_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT *m = (const CWPRETSTRUCT *)l;
        if (m->message == WM_INITDIALOG || (m->message == WM_SHOWWINDOW && m->wParam) || m->message == WM_COMMAND) {
            char cls[16];
            if (GetClassNameA(m->hwnd, cls, sizeof cls) && !strcmp(cls, "#32770")) {
                int id = LOWORD(m->wParam);
                if (m->message == WM_COMMAND && id >= ID_RTX && id <= ID_RTX_DONE && item(m->hwnd, ID_RTX_GRP)) {
                    if (id == ID_RTX_DONE || HIWORD(m->wParam) == BN_CLICKED) rtx_command(m->hwnd, id, HIWORD(m->wParam));
                }
                else if (GetParent(m->hwnd)) tidy(m->hwnd);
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
