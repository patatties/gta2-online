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
static int st_dropin(char *o, size_t c) { return st_set(o, c, ses_dropin_on() ? "On" : "Off (GTA2_DROPIN=0)"); }
static int st_version(char *o, size_t c) { return st_set(o, c, GTA2_VERSION); }
static int st_update(char *o, size_t c) { update_status(o, c); return 0; }

static const Row g_rows[] = {
    { NULL, "Runs on Windows 10 and 11" },
    { "dgVoodoo2 renderer", "GTA2's old Direct3D drawing goes through dgVoodoo2, so it works on today's graphics cards and Windows.", st_dgvoodoo },
    { "Widescreen resolutions", "The Video tab also lists 16:9 and 21:9 modes, not only 4:3 ones.", st_widescreen },
    { "Window mode on a 32-bit desktop", "GTA2 allowed a window only on a 16-bit desktop and otherwise went fullscreen.", NULL },
    { "Intro movie fix", "The intro movie no longer crashes the game when the screen resolution differs from the desktop.", NULL },
    { "Steady 30 ticks per second", "A 1 ms Windows timer: with the default 15.6 ms the game ran at only about 21-24 frames per second.", NULL },
    { "Attract mode fix", "The demo after idling in the menu no longer stops the game (a demo file was missing in Rockstar's release).", NULL },

    { NULL, "Portable" },
    { "No installation, no registry", "All settings are in gta2-settings.ini; nothing is written to the Windows registry or outside the game's own folders.", NULL },
    { "Settings, saves and log", g_saves_line, NULL },
    { "Whole game in one GTA2.exe", "GTA2.exe holds the whole game. It runs the programs from a temporary folder that is removed when the game exits.", st_single },
    { "DirectPlay built in", "Network play does not need Windows' DirectPlay feature.", NULL },

    { NULL, "Smoother play" },
    { "60 fps drawing", "Extra frames are drawn between the game's ticks (30 per second in single player, 20-30 in network games), with blended positions, also while waiting for the other players. The game itself runs as before. Switch: Video tab > gta2-online > 60 fps drawing.", st_fps },
    { "Smoother textures", "Tiles, cars, people and the HUD are scaled up 4x with a pixel-art scaler (Scale2x) as the game loads them: sharper and without staircase edges, in the original colours and style. Switch: Video tab > gta2-online > Smoother textures.", st_textures },
    { "Zoom out: mouse wheel, PageUp/PageDown", "See more of the city: starts a little further out, up to twice the original view. Only the picture changes, not the game.", NULL },
    { "Widescreen view (Hor+)", "On wide screens you see more to the sides instead of less at the top and bottom.", NULL },

    { NULL, "Single player" },
    { "All levels and bonus stages open", "Every player slot has all three districts and their bonus stages open. Names and scores stay.", NULL },

    { NULL, "Multiplayer" },
    { "LAN games in the game's own screens", "Games on the local network are found automatically. IPX, modem and serial connections are gone.", NULL },
    { "Steam games and game browser", "Host or join over Steam, no port forwarding. The game list shows public games of everyone with this mod version and your friends' games. Host with \"Steam (everyone)\" (public) or \"Steam (friends only)\". Needs the Steam client running.", st_steam },
    { "Lower network delay", "Network messages are sent at once and checked every millisecond.", NULL },
    { "Start with fewer players", "Start works with fewer players than the map is made for; the free places become open slots.", NULL },
    { "Join a running game (drop-in)", "A new player takes over an open slot in a running game; the game catches up and goes on. GTA2_DROPIN=0 turns it off.", st_dropin },
    { "Game password", "Network GTA2 has a Password field under Name: Create with a password and only players who know it can join (also a running game). Password games are marked (password) in the game list; joining one asks for it. The password itself is never stored, logged or put in the Steam lobby data.", NULL },
    { "Same mod version check", "Everyone in a network game needs the same gta2-online version. Games of another version are marked with it in the game list (e.g. \"(version 0.3.0)\"), and joining one shows which version each side has instead of starting a game that would go out of sync.", NULL },
    { "Joining players' names shown", "The name of a player who joined replaces \"Open slot\" for everyone.", st_dropin },
    { "Legendary criminal player names", "The default player name is a famous criminal instead of the computer's name.", NULL },

    { NULL, "GTA2 Manager" },
    { "Tidied settings", "Settings that no longer matter (frame rate limiter, renderer choice, 3D sound) are hidden; their values stay.", NULL },
    { "gta2-online version", "The version of this mod.", st_version },
    { "Updates itself", "At start GTA2 Manager looks for a newer gta2-online release on GitHub, checks it and installs it for the next start. A file named no-update in the game folder (or GTA2_NOUPDATE=1) turns it off. GTA2.exe (one file) never updates itself.", st_update },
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

static int g_line = 13;                 /* text line height of the sheet's font */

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
    h[0] = CreateWindowExA(0, "STATIC", "What this mod adds to GTA2, and what is on now. Select a line for details.",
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
        if (n->code == PSN_SETACTIVE) { fit_page(d); return FALSE; }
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
