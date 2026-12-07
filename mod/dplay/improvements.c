/* GTA2 Manager: an "Improvements" tab, the last page of the property sheet. It lists what this mod adds to
 * the original GTA2 and whether each part is on right now; selecting a line shows a short explanation.
 *
 * The page is added at runtime (CreatePropertySheetPage with an in-memory dialog template, PSM_ADDPAGE) when
 * the sheet opens (managerui.c). It only reads settings: nothing on it changes the game. The status is what
 * gta2.exe will do when GTA2 Manager starts it (same environment variables, same files).
 */
#include "gta2online.h"
#include <commctrl.h>
#include <stdio.h>
#include <string.h>

enum { ID_INTRO = 0x7A50, ID_LIST, ID_DETAIL };
#define STATUS_W 125                    /* pixels */

typedef struct {
    const char *name;           /* NULL: group heading (text in detail) */
    const char *detail;
    int (*status)(char *out, size_t cap);   /* NULL: "On" */
} Row;

static char g_saves_line[MAX_PATH + 64];

static int st_set(char *out, size_t cap, const char *s) { lstrcpynA(out, s, (int)cap); return 0; }

static int st_dgvoodoo(char *o, size_t c)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\DDraw.dll", g_game_dir);
    return st_set(o, c, GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES ? "On" : "Not available");
}
static int st_textures(char *o, size_t c) { return st_set(o, c, texup_wanted() ? "On" : "Off (original)"); }
static int st_gameplay(char *o, size_t c) { return st_set(o, c, gameplay_wanted() ? "On" : "Off (original)"); }
static int st_widescreen(char *o, size_t c) { return st_set(o, c, patches_widescreen() ? "On" : "Off"); }
static int st_single(char *o, size_t c) { return st_set(o, c, vfs_saves_dir() ? "On" : "Off (folder)"); }
static int st_fps(char *o, size_t c)
{
    int t = fps_target();
    if (t) snprintf(o, c, "On (%d fps)", t);
    else st_set(o, c, "Off (original 30 fps)");
    return 0;
}
static int st_steam(char *o, size_t c) { return st_set(o, c, steam_present() ? "On" : "Steam not running"); }
static int st_rollback(char *o, size_t c) { int m = rb_setting(); return st_set(o, c, m == 1 ? "On" : m == 2 ? "On (clients only, test)" : m == 3 ? "On (host only, test)" : "Off (classic netcode)"); }
static int st_dropin(char *o, size_t c) { return st_set(o, c, ses_dropin_on() ? "On" : "Off (GTA2_DROPIN=0)"); }
static int st_debuglog(char *o, size_t c) { return st_set(o, c, portreg_get_own("DebugLog", 0) ? "On" : "Off"); }
static int st_version(char *o, size_t c) { return st_set(o, c, GTA2_VERSION); }
static int st_update(char *o, size_t c) { update_status(o, c); return 0; }

static const Row g_rows[] = {
    { NULL, "Looks and plays better" },
    { "60 fps", "Twice the original frame rate: the whole city glides past, smooth on every screen (also with vertical sync), in single player and online. FPS counter: Video tab. Switch: Video tab.", st_fps },
    { "Sharper textures", "Cars, people, streets and the HUD upscaled 4x: crisp edges, same classic look. Switch: Video tab.", st_textures },
    { "Smooth explosions", "Brand-new high-res fireballs that roll out fluidly at 60 fps, and every fire lights up the street around it: explosions, burning cars, molotovs and flamethrowers. Just as big and bright as you know them. Switch: Video tab (Smoother textures).", st_textures },
    { "Widescreen up to 21:9", "16:9 and 21:9 resolutions, and you see more of the city to the sides instead of a stretched picture. People and cars appear outside the picture, not at its edges.", st_widescreen },
    { "Zoom out", "Mouse wheel or PageUp/PageDown: see up to twice as much of the city around you.", NULL },
    { "A city that stays", "Traffic, people and bodies stay where you left them, also when you drive away and come back. Wrecks and empty cars are cleared only far out of sight, never before your eyes.", NULL },
    { "Police from afar", "Cops, SWAT, tanks, roadblocks, ambulances, fire engines and buses drive in from out of sight instead of popping up next to you.", NULL },
    { "2027 gameplay", "GTA2 the way you remember it: cars that slide and drift, faster guns (aim help in single player), busier streets, cops that cut you off, and stars that fade after 30 s of calm per star (5 stars: 150 s). Always on online. Switch: Video tab.", st_gameplay },
    { "Xbox controller", "Plug in a controller and play: walk where you push the stick, drive with the triggers, steer smoothly, feel every crash. Works in the menus too.", NULL },
    { "Runs on Windows 10 and 11", "Works on today's PCs and graphics cards, fullscreen or in a window.", st_dgvoodoo },

    { NULL, "Online multiplayer" },
    { "Steam multiplayer", "Play over the internet with Steam: no port forwarding, no IP addresses. Needs the Steam client running.", st_steam },
    { "Lobby browser", "See every public game and your friends' games in one list, and join with a click.", st_steam },
    { "Join games in progress", "Jump into a game that already started: you take over a free slot and play on.", st_dropin },
    { "In-game chat", "Talk to the other players while you play: press T, type, Enter. With a controller: click the left stick for quick messages.", NULL },
    { "Password-protected games", "Set a password and only your friends get in.", NULL },
    { "LAN parties", "Games on the local network show up by themselves.", NULL },
    { "Start with any number of players", "No waiting for a full map: start with whoever is there.", NULL },
    { "Less lag", "Faster network code: your keys reach the game a whole tick sooner than in the original, for the host and for every other player.", NULL },
    { "Instant controls", "Your character and car react the moment you press a key, even far from the host: your PC plays a few ticks ahead and quietly corrects itself when the other players' moves arrive (rollback netcode). Always on in network games.", st_rollback },

    { NULL, "Single player" },
    { "All levels unlocked", "All three districts and their bonus stages are open from the start.", NULL },

    { NULL, "Easy" },
    { "One file, no install", "The whole game in one GTA2.exe. Nothing to install, nothing in the registry: take it to a LAN party on a USB stick.", st_single },
    { "Your saves and settings", g_saves_line, NULL },
    { "Updates itself", "Always the latest version: a new release is downloaded when you start the game, and GTA2.exe updates itself in place. The button at the bottom left of GTA2 Manager says \"Up to date\", or downloads a new version with a progress bar and restarts with it. Everyone in a game needs the same version.", st_update },
    { "Debug log", "When something goes wrong: switch on \"Debug log (crash reports)\" on the Welcome tab (Log file). A crash or a freeze then leaves a report and a minidump in the crashes folder next to gta2-online.log. Send those files with your bug report.", st_debuglog },
    { "gta2-online version", "The version of this mod.", st_version },
};
#define ROW_COUNT (int)(sizeof g_rows / sizeof *g_rows)

static HFONT g_bold;

static void fill(HWND d)
{
    HWND lv = GetDlgItem(d, ID_LIST);
    const char *saves = vfs_saves_dir();
    if (!saves) snprintf(g_saves_line, sizeof g_saves_line, "In the game folder: %s", g_game_dir);
    else snprintf(g_saves_line, sizeof g_saves_line, "In %s (GTA2.exe itself is never changed).", saves);

    SendMessageA(lv, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
    LVCOLUMNA col = { LVCF_TEXT | LVCF_WIDTH };
    col.pszText = "Improvement"; col.cx = 200;
    SendMessageA(lv, LVM_INSERTCOLUMNA, 0, (LPARAM)&col);
    col.pszText = "Status"; col.cx = STATUS_W;
    SendMessageA(lv, LVM_INSERTCOLUMNA, 1, (LPARAM)&col);

    for (int i = 0; i < ROW_COUNT; i++) {
        const Row *row = &g_rows[i];
        char name[128], status[64] = "";
        if (row->name) {
            snprintf(name, sizeof name, "    %s", row->name);
            if (row->status) row->status(status, sizeof status); else st_set(status, sizeof status, "On");
        } else lstrcpynA(name, row->detail, sizeof name);
        LVITEMA it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i; it.pszText = name; it.lParam = i;
        int at = (int)SendMessageA(lv, LVM_INSERTITEMA, 0, (LPARAM)&it);
        if (at < 0 || !row->name) continue;
        LVITEMA sub = { 0 };
        sub.iSubItem = 1; sub.pszText = status;
        SendMessageA(lv, LVM_SETITEMTEXTA, at, (LPARAM)&sub);
    }
}

/* the statuses again, each time the page is shown: a switch on another tab may have changed */
static void refresh(HWND d)
{
    HWND lv = GetDlgItem(d, ID_LIST);
    int n = lv ? (int)SendMessageA(lv, LVM_GETITEMCOUNT, 0, 0) : 0;
    for (int at = 0; at < n; at++) {
        LVITEMA it = { LVIF_PARAM };
        it.iItem = at;
        if (!SendMessageA(lv, LVM_GETITEMA, 0, (LPARAM)&it) || it.lParam < 0 || it.lParam >= ROW_COUNT) continue;
        const Row *row = &g_rows[it.lParam];
        if (!row->name || !row->status) continue;
        char status[64] = "";
        row->status(status, sizeof status);
        LVITEMA sub = { 0 };
        sub.iSubItem = 1; sub.pszText = status;
        SendMessageA(lv, LVM_SETITEMTEXTA, at, (LPARAM)&sub);
    }
}

static int g_line = 13;                /* text line height of the sheet's font */

/* a page added after the sheet opened keeps its template size: give it the place of the first page */
static void fit_page(HWND d)
{
    HWND sheet = GetParent(d), first = (HWND)SendMessageA(sheet, PSM_INDEXTOHWND, 0, 0);
    if (!first || first == d) return;
    RECT r;
    GetWindowRect(first, &r);
    MapWindowPoints(NULL, sheet, (POINT *)&r, 2);
    SetWindowPos(d, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* control positions follow the page size */
static void place(HWND d)
{
    RECT c;
    GetClientRect(d, &c);
    int m = 7, w = c.right - 2 * m;
    int intro_h = g_line, detail_h = 3 * g_line;
    int list_top = m + intro_h + 5, list_bottom = c.bottom - m - detail_h - 5;
    HWND lv = GetDlgItem(d, ID_LIST);
    SetWindowPos(GetDlgItem(d, ID_INTRO), NULL, m, m, w, intro_h, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(lv, NULL, m, list_top, w, list_bottom - list_top, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(GetDlgItem(d, ID_DETAIL), NULL, m, c.bottom - m - detail_h, w, detail_h, SWP_NOZORDER | SWP_NOACTIVATE);
    if (lv) {
        RECT r;
        GetClientRect(lv, &r);
        int name_w = r.right - STATUS_W;
        if (!(GetWindowLongA(lv, GWL_STYLE) & WS_VSCROLL)) name_w -= GetSystemMetrics(SM_CXVSCROLL);
        SendMessageA(lv, LVM_SETCOLUMNWIDTH, 0, name_w > 60 ? name_w : 60);
    }
}

static void layout(HWND d)
{
    HFONT font = (HFONT)SendMessageA(GetParent(d), WM_GETFONT, 0, 0);
    if (!font) font = (HFONT)SendMessageA(d, WM_GETFONT, 0, 0);
    LOGFONTA lf;
    if (font && GetObjectA(font, sizeof lf, &lf)) { lf.lfWeight = FW_BOLD; g_bold = CreateFontIndirectA(&lf); }
    TEXTMETRICA tm;
    HDC dc = GetDC(d);
    HGDIOBJ old = SelectObject(dc, font ? (HGDIOBJ)font : GetStockObject(DEFAULT_GUI_FONT));
    if (GetTextMetricsA(dc, &tm)) g_line = tm.tmHeight + tm.tmExternalLeading;
    SelectObject(dc, old);
    ReleaseDC(d, dc);

    HWND h[3];
    h[0] = CreateWindowExA(0, "STATIC", "Everything GTA2 Online adds to the original game. Select a line for details.",
                           WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 10, 10, d, (HMENU)ID_INTRO, NULL, NULL);
    h[1] = CreateWindowExA(WS_EX_CLIENTEDGE, "SysListView32", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
                           LVS_NOSORTHEADER | LVS_SHOWSELALWAYS, 0, 0, 10, 10, d, (HMENU)ID_LIST, NULL, NULL);
    h[2] = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 10, 10, d, (HMENU)ID_DETAIL, NULL, NULL);
    for (int i = 0; i < 3; i++) if (h[i] && font) SendMessageA(h[i], WM_SETFONT, (WPARAM)font, FALSE);
    if (h[1]) fill(d);
    place(d);
}

static INT_PTR CALLBACK page_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_INITDIALOG:
        layout(d);
        fit_page(d);
        return TRUE;
    case WM_SIZE:
        place(d);
        return FALSE;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)l;
        if (n->code == PSN_SETACTIVE) { fit_page(d); refresh(d); return FALSE; }
        if (n->idFrom != ID_LIST) return FALSE;
        if (n->code == NM_CUSTOMDRAW) {          /* group headings in bold */
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)l;
            LRESULT r = CDRF_DODEFAULT;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) r = CDRF_NOTIFYITEMDRAW;
            else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && g_bold && cd->nmcd.lItemlParam >= 0 &&
                     cd->nmcd.lItemlParam < ROW_COUNT && !g_rows[cd->nmcd.lItemlParam].name) {
                SelectObject(cd->nmcd.hdc, g_bold);
                r = CDRF_NEWFONT;
            }
            SetWindowLongPtrA(d, DWLP_MSGRESULT, r);
            return TRUE;
        }
        if (n->code == LVN_ITEMCHANGED) {
            NMLISTVIEW *lv = (NMLISTVIEW *)l;
            if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED) && lv->lParam >= 0 && lv->lParam < ROW_COUNT) {
                const Row *row = &g_rows[lv->lParam];
                SetDlgItemTextA(d, ID_DETAIL, row->name ? row->detail : "");
            }
        }
        return FALSE;
    }
    case WM_DESTROY:
        if (g_bold) { DeleteObject(g_bold); g_bold = NULL; }
        return FALSE;
    }
    return FALSE;
}

/* in-memory dialog template: no controls (they are made in WM_INITDIALOG), the sheet sizes the page */
static WORD g_tmpl[64] __attribute__((aligned(4)));

static const DLGTEMPLATE *make_template(void)
{
    DLGTEMPLATE *t = (DLGTEMPLATE *)g_tmpl;
    memset(g_tmpl, 0, sizeof g_tmpl);
    t->style = WS_CHILD | WS_DISABLED | WS_CAPTION | DS_SETFONT | DS_3DLOOK | DS_CONTROL;
    t->cdit = 0;
    t->cx = 200; t->cy = 120;                    /* smaller than the other pages: the sheet keeps its size */
    WORD *p = (WORD *)(t + 1);
    *p++ = 0; *p++ = 0; *p++ = 0;                /* no menu, default class, no title */
    *p++ = 8;                                    /* font size, as GTA2 Manager's own pages */
    MultiByteToWideChar(CP_ACP, 0, "MS Sans Serif", -1, (WCHAR *)p, 32);
    return t;
}

typedef HPROPSHEETPAGE (WINAPI *CreatePage_t)(LPCPROPSHEETPAGEA);
typedef BOOL (WINAPI *InitCC_t)(const INITCOMMONCONTROLSEX *);

void improvements_add(HWND sheet)
{
    HMODULE cc = GetModuleHandleA("comctl32.dll");   /* loaded by GTA2 Manager for its property sheet */
    CreatePage_t create = cc ? (CreatePage_t)GetProcAddress(cc, "CreatePropertySheetPageA") : NULL;
    InitCC_t init = cc ? (InitCC_t)GetProcAddress(cc, "InitCommonControlsEx") : NULL;
    if (!create) { gl_log("manager: no Improvements tab (comctl32 not found)"); return; }
    if (init) { INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES }; init(&icc); }
    PROPSHEETPAGEA psp;
    memset(&psp, 0, sizeof psp);
    psp.dwSize = PROPSHEETPAGEA_V1_SIZE;
    psp.dwFlags = PSP_DLGINDIRECT | PSP_USETITLE;
    psp.hInstance = g_self;
    psp.pResource = make_template();
    psp.pszTitle = "Improvements";
    psp.pfnDlgProc = page_proc;
    HPROPSHEETPAGE page = create(&psp);
    if (!page || !SendMessageA(sheet, PSM_ADDPAGE, 0, (LPARAM)page)) gl_log("manager: Improvements tab could not be added");
}
