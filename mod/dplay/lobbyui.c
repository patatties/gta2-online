/* GTA2's "Network GTA2" host lobby: start with fewer players than the map is made for.
 *
 * Every multiplayer map exists for 2..6 players and GTA2 enables Start only when exactly "Players Required"
 * players are in the lobby. Here Start stays enabled with fewer; pressing it first fills the free places with
 * open slots (players our session layer plays, see "open slots" in session.c) and then starts the game.
 * The chosen map and game type go to the session layer for other players' game lists (Steam lobby data).
 * The "Players Required: N" label would still claim N players are needed, so it shows "Max Players: N":
 * its static is subclassed, N is kept from every text GTA2 sets and the label gets our wording.
 * The dialog is subclassed when it opens (WH_CALLWNDPROCRET hook on the game's UI thread).
 * Bots (bots.c): the host page gets a "Bots" list (0..5) right of that label, in the dialog's own font: how many
 * of the places nobody plays are played by computer players. Kept as "Bots" in our settings key, read by the
 * session layer when Start is pressed. */
#include "gta2online.h"
#include <commctrl.h>
#include <string.h>
#include <stdlib.h>

enum { ID_START = 1021, ID_PLAYERS = 1024, ID_REQUIRED = 1033, ID_MAP = 1026, ID_MODE = 1036, TIMER_ID = 0x6A21,
       ID_BOTS_LABEL = 0x6B01, ID_BOTS = 0x6B02 };

static HHOOK g_hook;
static HWND g_dlg;
static WNDPROC g_old;
static WNDPROC g_old_req;                     /* the "Players Required" static */
static int g_req;                             /* N from GTA2's "Players Required: N" */
static BOOL g_pending;                        /* slots added, Start follows when the list shows them */
static WCHAR shown_map[64], shown_mode[32];   /* last map / game type passed to the session layer */

static int players_required(HWND d) { return g_req; }

/* GTA2 sets "Players Required: N" whenever the map changes; keep N, show "Max Players: N" */
static LRESULT CALLBACK required_proc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_SETTEXT && l) {
        const char *p = strrchr((const char *)l, ':');
        int n = p ? atoi(p + 1) : 0;
        if (n > 0) {
            char t[32];
            g_req = n;
            wsprintfA(t, "Max Players: %d", n);
            return CallWindowProcA(g_old_req, h, msg, w, (LPARAM)t);
        }
    }
    if (msg == WM_DESTROY) SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)g_old_req);
    return CallWindowProcA(g_old_req, h, msg, w, l);
}

static int players_now(HWND d)
{
    HWND lv = GetDlgItem(d, ID_PLAYERS);
    return lv ? (int)SendMessageA(lv, LVM_GETITEMCOUNT, 0, 0) : 0;
}

static BOOL host_page(HWND d)
{
    HWND s = GetDlgItem(d, ID_START);
    return s && IsWindowVisible(s);
}

/* ---------------------------------------------------------------- dynamic slots: maps for 6
 *
 * With dynamic player slots (slots.c) every network game runs with 6 places, so the map list offers only the
 * 6-player variant of each map ("Industrial 6Player" -> "Industrial"; the 2P..6P scripts of a map differ only in
 * the number of start positions). The item data stays GTA2's map number: its CBN_SELCHANGE handler uses
 * CB_GETITEMDATA. Maps without a 6-player variant cannot run with 6 places and are left out; if no map has one
 * the list stays as GTA2 made it. */
static BOOL g_maps_done;

/* "Industrial 6Player" -> 6 and "Industrial"; 0 when the text has no "<n>player" at the end */
static int map_players(const char *text, char *name, int cap)
{
    char t[128];
    lstrcpynA(t, text, sizeof t);
    int n = (int)strlen(t);
    while (n && t[n - 1] == ' ') t[--n] = 0;
    if (n < 8 || _stricmp(t + n - 6, "player")) return 0;
    char c = t[n - 7];
    if (c < '1' || c > '9') return 0;
    int k = n - 7;
    while (k && t[k - 1] == ' ') k--;
    t[k] = 0;
    lstrcpynA(name, t, cap);
    return c - '0';
}

static void maps_six(HWND d)
{
    HWND cb = GetDlgItem(d, ID_MAP);
    int n = cb ? (int)SendMessageA(cb, CB_GETCOUNT, 0, 0) : 0;
    if (n <= 0) return;
    g_maps_done = TRUE;
    if (!slots_on()) return;
    enum { MAXM = 128 };
    static char names[MAXM][128];
    static LPARAM data[MAXM];
    char cur[128] = "", text[128], name[128];
    int sel = (int)SendMessageA(cb, CB_GETCURSEL, 0, 0), keep = 0;
    if (sel >= 0 && SendMessageA(cb, CB_GETLBTEXTLEN, sel, 0) < 127) {
        SendMessageA(cb, CB_GETLBTEXT, sel, (LPARAM)text);
        if (!map_players(text, cur, sizeof cur)) lstrcpynA(cur, text, sizeof cur);
    }
    for (int i = 0; i < n && keep < MAXM; i++) {
        if (SendMessageA(cb, CB_GETLBTEXTLEN, i, 0) >= 127) continue;
        SendMessageA(cb, CB_GETLBTEXT, i, (LPARAM)text);
        if (map_players(text, name, sizeof name) != 6) continue;
        lstrcpynA(names[keep], name, 128);
        data[keep++] = SendMessageA(cb, CB_GETITEMDATA, i, 0);
    }
    if (!keep) { gl_log("lobby: no 6-player maps, map list unchanged"); return; }
    SendMessageA(cb, CB_RESETCONTENT, 0, 0);
    int pick = 0;
    for (int i = 0; i < keep; i++) {
        int at = (int)SendMessageA(cb, CB_ADDSTRING, 0, (LPARAM)names[i]);
        SendMessageA(cb, CB_SETITEMDATA, at, data[i]);
    }
    for (int i = 0; i < keep; i++) {
        int at = (int)SendMessageA(cb, CB_FINDSTRINGEXACT, -1, (LPARAM)names[i]);
        if (!_stricmp(names[i], cur) && at >= 0) pick = at;
    }
    SendMessageA(cb, CB_SETCURSEL, pick, 0);
    SendMessageA(d, WM_COMMAND, MAKEWPARAM(ID_MAP, CBN_SELCHANGE), (LPARAM)cb);   /* GTA2 takes the 6-player map */
    gl_log("lobby: %d maps, each as its 6-player variant (dynamic player slots)", keep);
}

/* the host's "Bots" list: made once per dialog, shown on the host page only */
static void bots_ui(HWND d)
{
    HWND cb = GetDlgItem(d, ID_BOTS), req = GetDlgItem(d, ID_REQUIRED);
    BOOL show = host_page(d) && slots_on() && req && IsWindowVisible(req);
    if (!cb && show) {
        RECT r;
        GetWindowRect(req, &r); MapWindowPoints(NULL, d, (POINT *)&r, 2);
        HFONT font = (HFONT)SendMessageA(req, WM_GETFONT, 0, 0);
        SIZE max = { 80, 13 }, lab = { 26, 13 };
        HDC dc = GetDC(req);
        HGDIOBJ old = font ? SelectObject(dc, font) : NULL;
        GetTextExtentPoint32A(dc, "Max Players: 6", 14, &max);
        GetTextExtentPoint32A(dc, "Bots:", 5, &lab);
        if (old) SelectObject(dc, old);
        ReleaseDC(req, dc);
        int h = r.bottom - r.top, x = r.left + max.cx + 16, cw = lab.cy * 3 + 8;
        SetWindowPos(req, NULL, 0, 0, max.cx + 8, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);   /* room beside it */
        HWND st = CreateWindowExA(0, "STATIC", "Bots:", WS_CHILD | SS_LEFT, x, r.top, lab.cx + 4, h, d, (HMENU)ID_BOTS_LABEL, NULL, NULL);
        cb = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                             x + lab.cx + 8, r.top - 4, cw, 160, d, (HMENU)ID_BOTS, NULL, NULL);
        if (!st || !cb) return;
        SendMessageA(st, WM_SETFONT, (WPARAM)font, TRUE); SendMessageA(cb, WM_SETFONT, (WPARAM)font, TRUE);
        for (int i = 0; i <= 5; i++) { char t[4]; wsprintfA(t, "%d", i); SendMessageA(cb, CB_ADDSTRING, 0, (LPARAM)t); }
        SendMessageA(cb, CB_SETCURSEL, bots_wanted(), 0);
        gl_log("lobby: Bots list added (now %d)", bots_wanted());
    }
    if (!cb) return;
    HWND st = GetDlgItem(d, ID_BOTS_LABEL);
    if (IsWindowVisible(cb) != show) { ShowWindow(cb, show ? SW_SHOWNA : SW_HIDE); if (st) ShowWindow(st, show ? SW_SHOWNA : SW_HIDE); }
}

static LRESULT CALLBACK lobby_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_COMMAND && LOWORD(w) == ID_BOTS) {
        if (HIWORD(w) == CBN_SELCHANGE) {
            int n = (int)SendMessageA((HWND)l, CB_GETCURSEL, 0, 0);
            if (n >= 0 && n <= 5) { portreg_set_own("Bots", (DWORD)n); gl_log("lobby: Bots: %d", n); }
        }
        return 0;                                  /* ours: GTA2's dialog never sees it */
    }
    if (msg == WM_TIMER && w == TIMER_ID) {
        netauto_tick(d);                           /* GTA2 Manager > Online: host or join for the player */
        if (host_page(d) && !g_maps_done) maps_six(d);
        bots_ui(d);
        if (host_page(d)) {
            /* map and game type for the game list of other players (Steam lobby data, session.c) */
            WCHAR map[64] = L"", mode[32] = L"";
            GetDlgItemTextW(d, ID_MAP, map, 64); GetDlgItemTextW(d, ID_MODE, mode, 32);
            if (wcscmp(map, shown_map) || wcscmp(mode, shown_mode)) {
                lstrcpynW(shown_map, map, 64); lstrcpynW(shown_mode, mode, 32);
                ses_set_details(map, mode);
            }
            HWND start = GetDlgItem(d, ID_START);
            int req = players_required(d), n = players_now(d);
            if (g_pending && n >= req) {
                g_pending = FALSE;
                gl_log("lobby: %d players incl. open slots, starting", n);
                PostMessageA(d, WM_COMMAND, MAKEWPARAM(ID_START, BN_CLICKED), (LPARAM)start);
            } else if (!g_pending && n > 0 && n < req && !IsWindowEnabled(start)) {
                EnableWindow(start, TRUE);         /* fewer players than the map: still allowed */
            }
        }
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(w) == ID_START && host_page(d) && !g_pending) {
        int req = players_required(d), n = players_now(d);
        if (n > 0 && n < req) {
            gl_log("lobby: Start with %d of %d players: %d open slot(s)", n, req, req - n);
            ses_fill_open_slots(req - n);
            g_pending = TRUE;
            return 0;                              /* the timer presses Start once GTA2 lists them */
        }
    }
    if (msg == WM_DESTROY) { KillTimer(d, TIMER_ID); g_dlg = NULL; }
    return CallWindowProcA(g_old, d, msg, w, l);
}

static LRESULT CALLBACK ret_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT *m = (const CWPRETSTRUCT *)l;
        if (m->message == WM_INITDIALOG && m->hwnd != g_dlg && GetDlgItem(m->hwnd, ID_START) && GetDlgItem(m->hwnd, ID_REQUIRED)) {
            g_dlg = m->hwnd;
            g_pending = FALSE;
            g_maps_done = FALSE;
            shown_map[0] = shown_mode[0] = 0;
            g_old = (WNDPROC)SetWindowLongPtrA(m->hwnd, GWLP_WNDPROC, (LONG_PTR)lobby_proc);
            HWND req = GetDlgItem(m->hwnd, ID_REQUIRED);
            char t[64] = "";
            g_req = 0;
            g_old_req = (WNDPROC)SetWindowLongPtrA(req, GWLP_WNDPROC, (LONG_PTR)required_proc);
            GetWindowTextA(req, t, sizeof t);
            SetWindowTextA(req, t);                /* the text GTA2 set before: through required_proc */
            SetTimer(m->hwnd, TIMER_ID, 250, NULL);
        }
    }
    return CallNextHookEx(g_hook, code, w, l);
}

void lobbyui_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    netauto_init();
    g_hook = SetWindowsHookExA(WH_CALLWNDPROCRET, ret_hook, NULL, GetCurrentThreadId());
    if (!g_hook) gl_log("lobby: hook failed (%lu)", GetLastError());
}
