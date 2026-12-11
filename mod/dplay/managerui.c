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
 * The sheet shows our version in small grey text at the bottom left, right of the update button
 * (update.c: "Check for updates" / "Up to date" / "Install update <version>").
 */
#define COBJMACROS
#include "gta2online.h"
#include <shobjidl.h>
#include <commctrl.h>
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
       V_PROBLEM_GRP = 1381, V_SPECIAL = 1380, V_MODE_GRP = 1311, BANNER = 1376,
       A_3D_GRP = 1383, A_3D = 1386, A_SFX_GRP = 1206 };

static void video_switches(HWND p);

static void video_hide(HWND p)
{
    hide(p, V_FRAME_GRP); hide(p, V_LIMITER);
    hide(p, V_RENDERER); hide(p, V_DEVICE);
    hide(p, V_PROBLEM_GRP); hide(p, V_SPECIAL);
    hide(p, BANNER);                 /* the GTA2 picture at the bottom: our boxes need the room */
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

/* Control tab: a "gta2-online" box under Default Controls with keys2.c's switches (used by the next game start) */
enum { C_DEFAULT_GRP = 1378, C_DEFAULT_KBD = 1317, C_PAD = 1355 };
#define ID_SW_KEYS_GRP 0x7A3E
#define ID_SW_WASD 0x7A3F
#define ID_SW_MOUSE 0x7A40
#define ID_SW_KEYS_TEXT 0x7A41
static const struct { int id; const char *text, *setting; int def; } g_ctl_switches[] = {
    { ID_SW_WASD, "W A S D keys too", "WasdKeys", 1 },
    { ID_SW_MOUSE, "Mouse aims, shoots", "MouseControls", 1 },
};

/* Log folder: where gta2-online.log goes (setting LogFolder in our key; empty = next to the settings).
 * Saved at once, like the switches; the manager itself and the next game start log there (main.c). */
#define ID_LOG_GRP 0x7A37
#define ID_LOG_TEXT 0x7A38
#define ID_LOG_PICK 0x7A39
#define ID_LOG_DEFAULT 0x7A3A
#define ID_LOG_DEBUG 0x7A3B     /* "Debug log (crash reports)": setting DebugLog, used from the next start (debuglog.c) */

static void log_text_update(HWND p)
{
    char dir[MAX_PATH], text[MAX_PATH + 32];
    portreg_get_own_str("LogFolder", dir, sizeof dir);
    if (dir[0]) lstrcpynA(text, dir, sizeof text);
    else snprintf(text, sizeof text, "Default: %s", gl_log_default_dir());
    SetDlgItemTextA(p, ID_LOG_TEXT, text);
    EnableWindow(item(p, ID_LOG_DEFAULT), dir[0] != 0);
}

/* a "Log file" box at left, top .. right (Welcome tab, next to Text Speed) */
static void log_box(HWND p, HFONT font, int left, int top, int right)
{
    if (right <= left || item(p, ID_LOG_GRP)) return;
    int x = left + 12, w = right - 10 - x;
    HWND g = CreateWindowExA(0, "BUTTON", "Log file", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                             left, top, right - left, 92, p, (HMENU)ID_LOG_GRP, NULL, NULL);
    HWND t = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX,
                             x, top + 19, w, 14, p, (HMENU)ID_LOG_TEXT, NULL, NULL);
    int bw = (w - 6) / 2;
    HWND b1 = CreateWindowExA(0, "BUTTON", "Change...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                              x, top + 38, bw, 23, p, (HMENU)ID_LOG_PICK, NULL, NULL);
    HWND b2 = CreateWindowExA(0, "BUTTON", "Default", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                              x + bw + 6, top + 38, bw, 23, p, (HMENU)ID_LOG_DEFAULT, NULL, NULL);
    HWND d = CreateWindowExA(0, "BUTTON", "Debug log (crash reports)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, top + 66, w, 18, p, (HMENU)ID_LOG_DEBUG, NULL, NULL);
    SendMessageA(d, BM_SETCHECK, portreg_get_own("DebugLog", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    HWND all[] = { g, t, b1, b2, d };
    for (int i = 0; i < 5; i++) SendMessageA(all[i], WM_SETFONT, (WPARAM)font, FALSE);
    log_text_update(p);
}
/* the Windows folder picker (IFileOpenDialog, FOS_PICKFOLDERS) */
static BOOL pick_folder(HWND owner, const char *start, char *out, size_t cap)
{
    BOOL ok = FALSE;
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IFileOpenDialog *d = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) {
        FILEOPENDIALOGOPTIONS o = 0;
        IFileOpenDialog_GetOptions(d, &o);
        IFileOpenDialog_SetOptions(d, o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        IFileOpenDialog_SetTitle(d, L"Folder for gta2-online.log");
        WCHAR ws[MAX_PATH];
        IShellItem *si = NULL;
        HRESULT (WINAPI *mk)(PCWSTR, IBindCtx *, REFIID, void **) =      /* shell32 is not linked */
            (void *)GetProcAddress(LoadLibraryA("shell32.dll"), "SHCreateItemFromParsingName");
        if (start && start[0] && MultiByteToWideChar(CP_ACP, 0, start, -1, ws, MAX_PATH) &&
            mk && SUCCEEDED(mk(ws, NULL, &IID_IShellItem, (void **)&si))) {
            IFileOpenDialog_SetFolder(d, si);
            IShellItem_Release(si);
            si = NULL;
        }
        if (SUCCEEDED(IFileOpenDialog_Show(d, owner)) && SUCCEEDED(IFileOpenDialog_GetResult(d, &si))) {
            WCHAR *path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(si, SIGDN_FILESYSPATH, &path)) && path) {
                BOOL lost = FALSE;            /* the settings file and the log use ANSI paths */
                ok = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, out, (int)cap, NULL, &lost) > 0 && !lost;
                if (!ok) MessageBoxA(owner, "This folder name has characters GTA2 cannot use. Please pick another folder.",
                                     "GTA2 Manager", MB_OK | MB_ICONWARNING);
                CoTaskMemFree(path);
            }
            IShellItem_Release(si);
        }
        IFileOpenDialog_Release(d);
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}

static void log_clicked(HWND p, int id)
{
    if (id == ID_LOG_PICK) {
        char cur[MAX_PATH], dir[MAX_PATH];
        portreg_get_own_str("LogFolder", cur, sizeof cur);
        if (!pick_folder(GetAncestor(p, GA_ROOT), cur[0] ? cur : gl_log_default_dir(), dir, sizeof dir)) return;
        portreg_set_own_str("LogFolder", dir);
        gl_log("manager: log folder %s", dir);
    } else if (id == ID_LOG_DEFAULT) {
        portreg_set_own_str("LogFolder", NULL);
        gl_log("manager: log folder back to the default");
    } else if (id == ID_LOG_DEBUG) {
        DWORD on = SendMessageA(item(p, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
        portreg_set_own("DebugLog", on);
        gl_log("manager: debug log %s (from the next start)", on ? "on" : "off");
        return;
    } else return;
    gl_log_folder_apply();
    log_text_update(p);
}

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
                                 ex.left, top + 18 + i * row, opt.right - 8 - ex.left, ex.bottom - ex.top, p,   /* inside the box's border */
                                 (HMENU)(INT_PTR)g_switches[i].id, NULL, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)font, FALSE);
        SendMessageA(c, BM_SETCHECK, portreg_get_own(g_switches[i].setting, g_switches[i].def) ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

/* Welcome tab: the Language box shrinks to its flags (it was mostly empty), Text Speed moves up under it and the
 * "Log file" box goes beside Text Speed, above the GTA2 picture */
enum { W_LANG_GRP = 1375, W_SPEED_GRP = 1327, W_SPEED = 1326 };
static const int g_flags[] = { 1124, 1125, 1126, 1127, 1128, 1129, 1130 };

/* Welcome tab, under Text Speed / Log file: where to send bugs, before people start playing (the user). The button
 * opens the same "Send feedback" window as the Improvements tab (feedback.c), from a timer so the click returns first. */
#define ID_FB_TEXT_W 0x7A3C
#define ID_FB_BTN_W 0x7A3D
static HWND g_fb_owner;
static void CALLBACK feedback_timer(HWND w, UINT m, UINT_PTR id, DWORD t) { KillTimer(NULL, id); feedback_open(g_fb_owner); }

static void feedback_row(HWND p, HFONT font, int left, int top, int right)
{
    if (right <= left || item(p, ID_FB_BTN_W)) return;
    const int bw = 110, bh = 23;
    HWND t = CreateWindowExA(0, "STATIC", "Let Patatties know something went wrong.",
                             WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, left, top, right - left - bw - 8, bh, p,
                             (HMENU)ID_FB_TEXT_W, NULL, NULL);
    HWND b = CreateWindowExA(0, "BUTTON", "Send feedback...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                             right - bw, top, bw, bh, p, (HMENU)ID_FB_BTN_W, NULL, NULL);
    if (t) SendMessageA(t, WM_SETFONT, (WPARAM)font, FALSE);
    if (b) SendMessageA(b, WM_SETFONT, (WPARAM)font, FALSE);
}

static void welcome_layout(HWND p)
{
    RECT lang = rect_of(p, item(p, W_LANG_GRP)), speed = rect_of(p, item(p, W_SPEED_GRP));
    if (lang.right <= lang.left || speed.right <= speed.left) return;
    int flags_bottom = 0;                /* every flag button, also the hidden ones of other language versions */
    for (size_t i = 0; i < sizeof g_flags / sizeof *g_flags; i++) {
        HWND f = item(p, g_flags[i]);
        if (f) { RECT r = rect_of(p, f); if (r.bottom > flags_bottom) flags_bottom = r.bottom; }
    }
    if (flags_bottom && flags_bottom + 12 < lang.bottom) {
        lang.bottom = flags_bottom + 12;
        SetWindowPos(item(p, W_LANG_GRP), NULL, 0, 0, lang.right - lang.left, lang.bottom - lang.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    int dy = lang.bottom + 10 - speed.top;
    move_id(p, W_SPEED_GRP, 0, dy); move_id(p, W_SPEED, 0, dy);
    InvalidateRect(p, NULL, TRUE);
    log_box(p, (HFONT)SendMessageA(p, WM_GETFONT, 0, 0), speed.right + 10, speed.top + dy, lang.right);
    feedback_row(p, (HFONT)SendMessageA(p, WM_GETFONT, 0, 0), lang.left, speed.top + dy + 92 + 10, lang.right);
}

static void switch_clicked(HWND page, int id)
{
    if (id == ID_FB_BTN_W) { g_fb_owner = page; SetTimer(NULL, 0, 0, feedback_timer); return; }
    log_clicked(page, id);
    for (size_t i = 0; i < sizeof g_switches / sizeof *g_switches; i++)
        if (g_switches[i].id == id) {
            DWORD on = SendMessageA(item(page, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
            portreg_set_own(g_switches[i].setting, on);
            gl_log("manager: %s %s", g_switches[i].text, on ? "on" : "off");
        }
    for (size_t i = 0; i < sizeof g_ctl_switches / sizeof *g_ctl_switches; i++)
        if (g_ctl_switches[i].id == id) {
            DWORD on = SendMessageA(item(page, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
            portreg_set_own(g_ctl_switches[i].setting, on);
            gl_log("manager: %s %s", g_ctl_switches[i].text, on ? "on" : "off");
        }
}

static void audio_hide(HWND p) { hide(p, A_3D_GRP); hide(p, A_3D); }

/* Control tab: the gta2-online box (g_ctl_switches) */
static void control_switches(HWND p)
{
    if (item(p, ID_SW_KEYS_GRP)) return;
    RECT d = rect_of(p, item(p, C_DEFAULT_GRP));
    if (d.right <= d.left) return;
    HFONT font = (HFONT)SendMessageA(p, WM_GETFONT, 0, 0);
    int top = d.bottom + 10, x = d.left + 10, w = d.right - 8 - x;
    HWND g = CreateWindowExA(0, "BUTTON", "gta2-online", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                             d.left, top, d.right - d.left, 172, p, (HMENU)ID_SW_KEYS_GRP, NULL, NULL);
    SendMessageA(g, WM_SETFONT, (WPARAM)font, FALSE);
    for (int i = 0; i < 2; i++) {
        HWND c = CreateWindowExA(0, "BUTTON", g_ctl_switches[i].text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 x, top + 18 + i * 20, w, 18, p, (HMENU)(INT_PTR)g_ctl_switches[i].id, NULL, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)font, FALSE);
        SendMessageA(c, BM_SETCHECK, portreg_get_own(g_ctl_switches[i].setting, g_ctl_switches[i].def) ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    HWND t = CreateWindowExA(0, "STATIC", "Next to the keys on the left: W A S D move, F gets in and out. "
                             "The mouse turns you on foot, left button shoots, right / middle button: next / previous weapon.",
                             WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, x, top + 62, w, 104, p, (HMENU)ID_SW_KEYS_TEXT, NULL, NULL);
    SendMessageA(t, WM_SETFONT, (WPARAM)font, FALSE);
}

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
    } else if (item(page, W_LANG_GRP) && item(page, W_SPEED_GRP)) {
        if (first_time(page)) welcome_layout(page);
    } else if (item(page, C_DEFAULT_KBD) && item(page, C_PAD)) {
        control_switches(page);
    }
}

/* bottom left of the property sheet, level with GTA2 / Quit: the update button (update.c), then our version in
 * small grey text. While the button downloads, a progress bar (0-100%) takes its place. */
#define ID_VERSION 0x7A21
#define ID_UPDATE_BTN 0x7A22
#define ID_UPDATE_BAR 0x7A23
#define UPDATE_BTN_W 120
static HWND g_version, g_update_btn, g_update_bar, g_sheet;

/* the button's text from update.c; any thread (a message with a timeout) */
static void update_button_refresh(void)
{
    if (!g_update_btn || !IsWindow(g_update_btn)) return;
    char text[64];
    update_button_text(text, sizeof text);
    SendMessageTimeoutA(g_update_btn, WM_SETTEXT, 0, (LPARAM)text, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, NULL);
}

static void version_label(HWND sheet)
{
    HWND play = GetDlgItem(sheet, IDOK), tabs = GetDlgItem(sheet, 12320);
    if (!play || !tabs || GetDlgItem(sheet, ID_VERSION)) return;
    onlineui_add(sheet);                         /* once per sheet: the "Online" tab (onlineui.c) */
    improvements_add(sheet);                     /* and the "Improvements" tab (improvements.c) */
    g_sheet = sheet;
    RECT b = rect_of(sheet, play), t = rect_of(sheet, tabs);
    HFONT font = (HFONT)SendMessageA(sheet, WM_GETFONT, 0, 0);
    char text[64];
    update_button_text(text, sizeof text);
    HWND u = CreateWindowExA(0, "BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                             t.left, b.top, UPDATE_BTN_W, b.bottom - b.top, sheet, (HMENU)ID_UPDATE_BTN, NULL, NULL);
    int x = t.left + 2;
    if (u) {
        SendMessageA(u, WM_SETFONT, (WPARAM)font, FALSE); g_update_btn = u; x = t.left + UPDATE_BTN_W + 8;
        /* comctl32 as GTA2 Manager loaded it (no import of our own: improvements.c does the same) */
        HMODULE cc = GetModuleHandleA("comctl32.dll");
        BOOL (WINAPI *init)(const INITCOMMONCONTROLSEX *) = cc ? (void *)GetProcAddress(cc, "InitCommonControlsEx") : NULL;
        INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS };
        if (init) init(&icc);
        g_update_bar = CreateWindowExA(0, PROGRESS_CLASSA, "", WS_CHILD | PBS_SMOOTH,
                                       t.left, b.top, UPDATE_BTN_W, b.bottom - b.top, sheet, (HMENU)ID_UPDATE_BAR, NULL, NULL);
        if (g_update_bar) SendMessageA(g_update_bar, PBM_SETRANGE32, 0, 100);
    }
    HWND h = CreateWindowExA(0, "STATIC", "gta2-online " GTA2_VERSION, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                             x, b.top, b.left - x - 10, b.bottom - b.top, sheet, (HMENU)ID_VERSION, NULL, NULL);
    if (!h) return;
    SendMessageA(h, WM_SETFONT, (WPARAM)font, FALSE);
    EnableWindow(h, FALSE);                      /* drawn in grey: subtle */
    g_version = h;
}

/* update.c: its state changed (a check started or ended, a version is ready); any thread */
void managerui_update_notice(void)
{
    if (g_update_bar && IsWindow(g_update_bar) && IsWindowVisible(g_update_bar)) {   /* the download ended */
        ShowWindowAsync(g_update_bar, SW_HIDE);
        if (g_update_btn) ShowWindowAsync(g_update_btn, SW_SHOWNA);
    }
    update_button_refresh();
    if (g_version && IsWindow(g_version))
        SendMessageTimeoutA(g_version, WM_SETTEXT, 0, (LPARAM)"gta2-online " GTA2_VERSION, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, NULL);
}

/* update.c: the download's progress, 0-100; any thread */
void managerui_update_progress(int pct)
{
    if (g_update_bar && IsWindow(g_update_bar)) {
        PostMessageA(g_update_bar, PBM_SETPOS, pct, 0);
        if (!IsWindowVisible(g_update_bar)) {
            ShowWindowAsync(g_update_bar, SW_SHOWNA);
            if (g_update_btn) ShowWindowAsync(g_update_btn, SW_HIDE);
        }
    } else update_button_refresh();              /* no bar: "Downloading 45%" on the button */
    char text[64];
    snprintf(text, sizeof text, "Downloading %d%%", pct);
    if (g_version && IsWindow(g_version))
        SendMessageTimeoutA(g_version, WM_SETTEXT, 0, (LPARAM)text, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, NULL);
}

/* update.c: the new version starts; GTA2 Manager closes ("Quit") */
void managerui_update_close(void)
{
    if (!g_sheet || !IsWindow(g_sheet)) return;
    if (g_version && IsWindow(g_version))
        SendMessageTimeoutA(g_version, WM_SETTEXT, 0, (LPARAM)"Starting update...", SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, NULL);
    HWND quit = GetDlgItem(g_sheet, IDCANCEL);
    if (quit) PostMessageA(g_sheet, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), (LPARAM)quit);
    else PostMessageA(g_sheet, WM_CLOSE, 0, 0);
}

static void update_clicked(HWND sheet)
{
    (void)sheet;
    update_button_pressed();                     /* its thread downloads, then closes GTA2 Manager */
    update_button_refresh();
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
                else if (m->message == WM_COMMAND && LOWORD(m->wParam) == ID_UPDATE_BTN && HIWORD(m->wParam) == BN_CLICKED) update_clicked(m->hwnd);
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
