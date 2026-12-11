/* GTA2 Manager > Online (onlineui.c) starts "gta2.exe -N" to host or join right away. GTA2 itself has no switch
 * for that: it always opens its "Network GTA2" dialog on the game list. This presses the buttons for the player
 * (lobbyui.c's timer calls netauto_tick every 250 ms while the dialog is open):
 *
 * - GTA2_NET_AUTO=host: the game's password (GTA2_NET_PASS, read once and wiped from the environment) goes into
 *   the Password field and Create is pressed. The host lobby opens with the map, game type, cops, time limit,
 *   game speed and bots GTA2 Manager wrote to the settings file (GTA2 reads them back as its defaults).
 * - GTA2_NET_AUTO=join, GTA2_NET_JOIN=<target> ("lan:<ip or name>" / "steam:<id>"): the game list shows only
 *   that host's games (session.c ses_target_set); the first one is joined as soon as it is listed. A password
 *   game asks for its password as usual. Not found within 20 s, or the join did not work: the list shows every
 *   game again and the player carries on by hand.
 * Without these variables nothing changes. */
#include "gta2online.h"
#include <string.h>

enum { ID_LIST = 1000, ID_JOIN = 1001, ID_CREATE = 1002, ID_PASS = 0x7A62 };
enum { A_NONE, A_HOST, A_JOIN };

static int g_mode;
static int g_step;                 /* 0 waiting, 1 pressed, 2 done */
static DWORD g_since, g_pressed;
static WCHAR g_pass[64];
static char g_join[96];            /* the target, given to session.c at the first tick (not in DllMain: DNS) */

void netauto_init(void)
{
    char v[96];
    if (!GetEnvironmentVariableA("GTA2_NET_AUTO", v, sizeof v)) return;
    SetEnvironmentVariableA("GTA2_NET_AUTO", NULL);   /* a game started from this one does not inherit it */
    if (!_stricmp(v, "host")) {
        g_mode = A_HOST;
        if (GetEnvironmentVariableW(L"GTA2_NET_PASS", g_pass, 64) >= 64) g_pass[0] = 0;
        g_pass[63] = 0;
        SetEnvironmentVariableA("GTA2_NET_PASS", NULL);
        gl_log("netauto: GTA2 Manager > Online: host a game%s", g_pass[0] ? " with a password" : "");
    } else if (!_stricmp(v, "join")) {
        char t[96] = "";
        GetEnvironmentVariableA("GTA2_NET_JOIN", t, sizeof t);
        SetEnvironmentVariableA("GTA2_NET_JOIN", NULL);
        if (!t[0]) return;                           /* nothing to look for: the plain game list */
        g_mode = A_JOIN;
        lstrcpynA(g_join, t, sizeof g_join);
        gl_log("netauto: GTA2 Manager > Online: join %s", t);
    }
}

static BOOL usable(HWND d, int id)
{
    HWND h = GetDlgItem(d, id);
    return h && IsWindowVisible(h) && IsWindowEnabled(h);
}

static void press(HWND d, int id)
{
    PostMessageA(d, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)GetDlgItem(d, id));
}

void netauto_tick(HWND d)
{
    if (!g_mode || g_step == 2) return;
    DWORD now = GetTickCount();
    if (!g_since) g_since = now;
    if (g_mode == A_HOST) {
        if (!usable(d, ID_CREATE)) return;
        if (g_pass[0]) {
            HWND pw = GetDlgItem(d, ID_PASS);
            if (!pw && now - g_since < 3000) return;   /* passui.c adds the field: a moment */
            if (pw) SetWindowTextW(pw, g_pass);
            SecureZeroMemory(g_pass, sizeof g_pass);
        }
        press(d, ID_CREATE);
        g_step = 2;
        gl_log("netauto: Create pressed");
        return;
    }
    /* join */
    if (g_join[0]) {
        ses_target_set(g_join);
        g_join[0] = 0;
        if (!ses_target_active()) { g_step = 2; return; }   /* address not found: the plain game list */
    }
    if (g_step == 1) {
        if (now - g_pressed < 1000) return;
        g_step = 2;
        ses_target_set("");                          /* back on the list (join refused or cancelled): every game */
        return;
    }
    HWND lb = GetDlgItem(d, ID_LIST);
    int n = lb ? (int)SendMessageA(lb, LB_GETCOUNT, 0, 0) : 0;
    if (n > 0 && usable(d, ID_JOIN) && ses_target_found() > 0) {
        SendMessageA(lb, LB_SETCURSEL, 0, 0);
        SendMessageA(d, WM_COMMAND, MAKEWPARAM(ID_LIST, LBN_SELCHANGE), (LPARAM)lb);
        press(d, ID_JOIN);
        g_step = 1; g_pressed = now;
        gl_log("netauto: the game is listed, Join pressed");
    } else if (now - g_since > 20000) {
        g_step = 2;
        ses_target_set("");
        gl_log("netauto: the game was not found within 20 s, every game listed again");
        passui_notice(L"Game not found", L"The game from GTA2 Manager was not found (the host may not be hosting right now). "
                      L"All games you can join are listed now.");
    }
}
