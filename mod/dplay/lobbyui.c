/* GTA2's "Network GTA2" host lobby: start with fewer players than the map is made for.
 *
 * Every multiplayer map exists for 2..6 players and GTA2 enables Start only when exactly "Players Required"
 * players are in the lobby. Here Start stays enabled with fewer; pressing it first fills the free places with
 * open slots (players our session layer plays, see "open slots" in session.c) and then starts the game.
 * The "Players Required: N" label would still claim N players are needed, so it shows "Max Players: N":
 * its static is subclassed, N is kept from every text GTA2 sets and the label gets our wording.
 * The dialog is subclassed when it opens (WH_CALLWNDPROCRET hook on the game's UI thread). */
#include "gta2online.h"
#include <commctrl.h>
#include <string.h>
#include <stdlib.h>

enum { ID_START = 1021, ID_PLAYERS = 1024, ID_REQUIRED = 1033, TIMER_ID = 0x6A21 };

static HHOOK g_hook;
static HWND g_dlg;
static WNDPROC g_old;
static WNDPROC g_old_req;                     /* the "Players Required" static */
static int g_req;                             /* N from GTA2's "Players Required: N" */
static BOOL g_pending;                        /* slots added, Start follows when the list shows them */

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

static LRESULT CALLBACK lobby_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER && w == TIMER_ID) {
        if (host_page(d)) {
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
    g_hook = SetWindowsHookExA(WH_CALLWNDPROCRET, ret_hook, NULL, GetCurrentThreadId());
    if (!g_hook) gl_log("lobby: hook failed (%lu)", GetLastError());
}
