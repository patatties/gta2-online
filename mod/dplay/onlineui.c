/* GTA2 Manager: an "Online" tab to host or join a network game straight from the launcher, with favourite games.
 *
 * GTA2's own way is GTA2 Manager > Network > protocol > "Start Network Game", then the game's "Network GTA2"
 * dialog: Create or pick a game, then the lobby. This tab does the same in one step:
 *
 * - Host: connection, name, map, game type, frags/points, time limit, game speed, bots, cops and a password are
 *   chosen here. They are written to the settings file where GTA2 keeps its host lobby choices (Network\map_index,
 *   game_type, f_limit, s_limit, game_time_limit, game_speed, police; our Bots), GTA2 reads them back as the
 *   lobby's defaults. Then "gta2.exe -N" starts with GTA2_NET_AUTO=host: netauto.c presses Create, the player
 *   lands in the host lobby and presses Start when everyone is in.
 * - Join: the list shows favourites, LAN games found right now (this tab asks the network itself, every 2 s, from
 *   a small UDP socket of its own, session.c ses_browse_lan) and the last games joined (Recent1..8, written by
 *   session.c on every join). Join starts "gta2.exe -N" with GTA2_NET_AUTO=join and GTA2_NET_JOIN=<target>: the
 *   game list shows only that host's games and the first is joined as soon as it is there (netauto.c).
 *   "Show all games" opens the game's list as GTA2 Manager > Network does.
 * - Favourites: Favorite1..20 = "<target>|<name>" in our key of the settings file. A target is "lan:<address>"
 *   (an IP address or computer name: a LAN, or another network such as a VPN; the game asks that address
 *   directly) or "steam:<Steam ID>" (from a Steam game joined before: the game asks that host directly).
 *
 * The protocol is written exactly as GTA2 Manager's Network tab writes it (protocol_selected, UseProtocols/d,
 * UseConnections/d with the service provider's DirectPlay address), so both tabs stay in step.
 * Steam games are found by the game itself (the Manager never starts Steam networking: two processes on one
 * Steam account broke joins before), so the list here has LAN games, favourites and recent games only. */
#include "gta2online.h"
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

enum { ID_CONN_L = 0x7B00, ID_CONN, ID_NAME_L, ID_NAME,
       ID_HOST_GRP, ID_MAP_L, ID_MAP, ID_MODE_L, ID_MODE, ID_SPEED_L, ID_SPEED, ID_TARGET_L, ID_TARGET,
       ID_TIME_L, ID_TIME, ID_BOTS_L, ID_BOTS, ID_COPS, ID_PASS_L, ID_PASS, ID_HOST,
       ID_JOIN_GRP, ID_LIST, ID_JOIN, ID_ALL, ID_ADD, ID_FAV, ID_RENAME, ID_REMOVE, ID_HINT,
       ID_D_NAME_L, ID_D_NAME, ID_D_ADDR_L, ID_D_ADDR };
#define TIMER_ID 0x7B50
#define MAX_FAV 20
#define MAX_RECENT 8
#define MAX_ROWS 64

static const struct { const char *name; DWORD index; } g_maps[] = {   /* GTA2's map list: 6-player variants */
    { "Downtown", 4 }, { "Face Off", 9 }, { "Hidden surprise", 14 }, { "Industrial", 19 }, { "Residential", 24 }, { "Tiny Town", 29 } };
#define MAP_COUNT (int)(sizeof g_maps / sizeof *g_maps)
static const char *g_conns[] = { "LAN", "Steam (everyone)", "Steam (friends only)" };

typedef struct { char target[96]; char name[64]; } Fav;
enum { R_FAV, R_LAN, R_RECENT };
typedef struct {
    int kind;                  /* R_FAV, R_LAN (found now), R_RECENT */
    int fav;                   /* index in g_fav, -1 */
    char target[96], name[64];
    BOOL live; SesBrowse b;    /* answered just now (LAN games and favourites at a LAN address) */
} Row;

static Fav g_fav[MAX_FAV];
static int g_nfav;
static Row g_rows[MAX_ROWS];
static int g_nrows;
static int g_line = 13;
static HFONT g_font;
static DWORD g_fav_ip[MAX_FAV], g_fav_ip_at[MAX_FAV];   /* favourite addresses, looked up at most every 30 s */

/* ---------------------------------------------------------------- settings */

static DWORD net_get(const char *name, DWORD def) { return portreg_get_dword(GTA2_NETWORK_KEY, name, def); }
static void net_set(const char *name, DWORD v) { portreg_set_value(GTA2_NETWORK_KEY, name, REG_DWORD, &v, 4); }

static void fav_load(void)
{
    g_nfav = 0;
    for (int i = 1; i <= MAX_FAV; i++) {
        char key[16], line[200];
        snprintf(key, sizeof key, "Favorite%d", i);
        portreg_get_own_str(key, line, sizeof line);
        char *bar = strchr(line, '|');
        if (!line[0] || !bar) continue;
        *bar = 0;
        lstrcpynA(g_fav[g_nfav].target, line, sizeof g_fav[0].target);
        lstrcpynA(g_fav[g_nfav].name, bar + 1, sizeof g_fav[0].name);
        g_fav_ip_at[g_nfav] = 0;
        g_nfav++;
    }
}

static void fav_save(void)
{
    for (int i = 0; i < MAX_FAV; i++) {
        char key[16], line[200] = "";
        snprintf(key, sizeof key, "Favorite%d", i + 1);
        if (i < g_nfav) snprintf(line, sizeof line, "%s|%s", g_fav[i].target, g_fav[i].name);
        portreg_set_own_str(key, line);
        g_fav_ip_at[i] = 0;
    }
}

static int fav_find(const char *target)
{
    for (int i = 0; i < g_nfav; i++) if (!_stricmp(g_fav[i].target, target)) return i;
    return -1;
}

static void clean_name(char *s) { for (; *s; s++) if (*s == '|' || (unsigned char)*s < 0x20) *s = ' '; }

/* ---------------------------------------------------------------- starting the game */

/* GTA2_NET_MAP (netauto.c): 1-6 in the Online tab's order, or the map's name (case and spaces ignored) */
BOOL online_map_lookup(const char *v, DWORD *index)
{
    char want[32]; int n = 0;
    for (; *v && n < 31; v++) if (*v != ' ' && *v != '-' && *v != '_') want[n++] = (char)(*v | 0x20);
    want[n] = 0;
    if (n == 1 && want[0] >= '1' && want[0] <= '0' + MAP_COUNT) { *index = g_maps[want[0] - '1'].index; return TRUE; }
    for (int i = 0; i < MAP_COUNT; i++) {
        char nm[32]; int k = 0;
        for (const char *c = g_maps[i].name; *c && k < 31; c++) if (*c != ' ') nm[k++] = (char)(*c | 0x20);
        nm[k] = 0;
        if (!strcmp(nm, want) || (n >= 4 && !strncmp(nm, want, (size_t)n))) { *index = g_maps[i].index; return TRUE; }
    }
    return FALSE;
}

/* the protocol as GTA2 Manager's Network tab writes it on "Start Network Game" (also netauto.c: GTA2_NET_PROTO) */
void online_write_protocol(int conn)
{
    static const GUID *sps[] = { &GTA2_SP_LAN, &GTA2_SP_STEAM, &GTA2_SP_STEAM_FRIENDS };
    static const GUID total = { 0x1318F560, 0x912C, 0x11D0, { 0x9D, 0xAA, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
    static const GUID spid = { 0x07D916C0, 0xE0AF, 0x11CF, { 0x9C, 0x4E, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E } };
    if (conn < 0 || conn > 2) conn = 0;
    BYTE addr[60];
    DWORD four = 4, size = sizeof addr, sixteen = 16;
    memcpy(addr, &total, 16); memcpy(addr + 16, &four, 4); memcpy(addr + 20, &size, 4);
    memcpy(addr + 24, &spid, 16); memcpy(addr + 40, &sixteen, 4); memcpy(addr + 44, sps[conn], 16);
    net_set("protocol_selected", (DWORD)conn);
    net_set("UseProtocols", 16);
    portreg_set_value(GTA2_NETWORK_KEY, "UseProtocold", REG_BINARY, sps[conn], 16);
    net_set("UseConnections", sizeof addr);
    portreg_set_value(GTA2_NETWORK_KEY, "UseConnectiond", REG_BINARY, addr, sizeof addr);
}

static void save_name(HWND d)
{
    char name[64];
    GetDlgItemTextA(d, ID_NAME, name, sizeof name);
    clean_name(name);
    int n = (int)strlen(name);
    while (n && name[n - 1] == ' ') name[--n] = 0;
    if (n) portreg_set_value(GTA2_NETWORK_KEY, "PlayerName", REG_SZ, name, (DWORD)n + 1);
}

/* "gta2.exe -N", as GTA2 Manager starts it, with the given environment for netauto.c */
static BOOL start_game(HWND d, const char *mode, const char *target, const WCHAR *pass)
{
    char exe[MAX_PATH], cmd[MAX_PATH + 16];
    snprintf(exe, sizeof exe, "%s\\GTA2.EXE", g_game_dir);
    if (mode) SetEnvironmentVariableA("GTA2_NET_AUTO", mode);
    if (target) SetEnvironmentVariableA("GTA2_NET_JOIN", target);
    if (pass && pass[0]) SetEnvironmentVariableW(L"GTA2_NET_PASS", pass);
    net_browse_stop();                             /* the game finds the games now */
    HINSTANCE r = ShellExecuteA(d, NULL, exe, "-N", g_game_dir, SW_SHOWNORMAL);
    BOOL ok = (INT_PTR)r > 32;
    if (!ok) {                                     /* refused (seen on the invisible test desktop): start it directly */
        STARTUPINFOA si = { sizeof si };
        PROCESS_INFORMATION pi;
        snprintf(cmd, sizeof cmd, "\"%s\" -N", exe);
        ok = CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, g_game_dir, &si, &pi);
        if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    SetEnvironmentVariableA("GTA2_NET_AUTO", NULL);
    SetEnvironmentVariableA("GTA2_NET_JOIN", NULL);
    SetEnvironmentVariableA("GTA2_NET_PASS", NULL);
    gl_log("online tab: %s%s%s -> %s", mode ? mode : "game list", target ? " " : "", target ? target : "", ok ? "started" : "could not start the game");
    if (!ok) MessageBoxA(d, "GTA2 could not be started.", "GTA2 Online", MB_OK | MB_ICONWARNING);
    return ok;
}

static int conn_now(HWND d) { int c = (int)SendDlgItemMessageA(d, ID_CONN, CB_GETCURSEL, 0, 0); return c < 0 ? 0 : c; }

static void host_clicked(HWND d)
{
    int map = (int)SendDlgItemMessageA(d, ID_MAP, CB_GETCURSEL, 0, 0);
    int mode = (int)SendDlgItemMessageA(d, ID_MODE, CB_GETCURSEL, 0, 0);
    int speed = (int)SendDlgItemMessageA(d, ID_SPEED, CB_GETCURSEL, 0, 0);
    int bots = (int)SendDlgItemMessageA(d, ID_BOTS, CB_GETCURSEL, 0, 0);
    BOOL ok;
    UINT target = GetDlgItemInt(d, ID_TARGET, &ok, FALSE);
    UINT time = GetDlgItemInt(d, ID_TIME, NULL, FALSE);
    if (map >= 0 && map < MAP_COUNT) net_set("map_index", g_maps[map].index);
    if (mode >= 0 && mode <= 2) net_set("game_type", (DWORD)mode + 1);
    if (ok && target > 0 && mode == 0) net_set("f_limit", target);
    if (ok && target > 0 && mode == 1) net_set("s_limit", target);
    net_set("game_time_limit", time);
    if (speed >= 0 && speed <= 2) net_set("game_speed", (DWORD)speed);
    net_set("police", IsDlgButtonChecked(d, ID_COPS) == BST_CHECKED);
    if (bots >= 0 && bots <= 5) portreg_set_own("Bots", (DWORD)bots);
    save_name(d);
    online_write_protocol(conn_now(d));
    WCHAR pw[64] = L"";
    GetDlgItemTextW(d, ID_PASS, pw, 64);
    start_game(d, "host", NULL, pw);
    SecureZeroMemory(pw, sizeof pw);
}

static Row *selected_row(HWND d)
{
    int at = (int)SendDlgItemMessageA(d, ID_LIST, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    if (at < 0) return NULL;
    LVITEMA it = { LVIF_PARAM };
    it.iItem = at;
    if (!SendDlgItemMessageA(d, ID_LIST, LVM_GETITEMA, 0, (LPARAM)&it) || it.lParam < 0 || it.lParam >= g_nrows) return NULL;
    return &g_rows[it.lParam];
}

static void join_clicked(HWND d)
{
    Row *r = selected_row(d);
    if (!r) return;
    int conn = conn_now(d);
    if (!strncmp(r->target, "lan:", 4)) conn = 0;                    /* the connection the game was found on */
    else if (conn == 0) conn = 1;                                     /* Steam: either Steam choice finds it */
    if (conn != conn_now(d)) SendDlgItemMessageA(d, ID_CONN, CB_SETCURSEL, conn, 0);
    save_name(d);
    online_write_protocol(conn);
    start_game(d, "join", r->target, NULL);
}

static void all_clicked(HWND d)
{
    save_name(d);
    online_write_protocol(conn_now(d));
    start_game(d, NULL, NULL, NULL);
}

/* ---------------------------------------------------------------- favourite dialog (name + address) */

typedef struct { const char *title; char *name; char *addr; BOOL addr_editable; } FavAsk;

static HWND child(HWND d, const char *cls, const char *text, DWORD style, DWORD ex, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)(INT_PTR)id, NULL, NULL);
    if (c && g_font) SendMessageA(c, WM_SETFONT, (WPARAM)g_font, FALSE);
    return c;
}

static INT_PTR CALLBACK fav_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    FavAsk *a = (FavAsk *)GetWindowLongPtrA(d, DWLP_USER);
    if (msg == WM_INITDIALOG) {
        a = (FavAsk *)l;
        SetWindowLongPtrA(d, DWLP_USER, (LONG_PTR)a);
        SetWindowTextA(d, a->title);
        int m = 10, row = g_line + 10, W = 330;
        int y = m;
        child(d, "STATIC", "Name", SS_LEFT, 0, m, y, W - 2 * m, g_line, ID_D_NAME_L);
        y += g_line + 3;
        HWND e = child(d, "EDIT", a->name, WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, m, y, W - 2 * m, row, ID_D_NAME);
        SendMessageA(e, EM_LIMITTEXT, 40, 0);
        y += row + 8;
        child(d, "STATIC", a->addr_editable ? "Address (IP address or computer name, LAN or VPN)" : "Address", SS_LEFT, 0, m, y, W - 2 * m, g_line, ID_D_ADDR_L);
        y += g_line + 3;
        HWND ad = child(d, "EDIT", a->addr, WS_TABSTOP | ES_AUTOHSCROLL | (a->addr_editable ? 0 : ES_READONLY), WS_EX_CLIENTEDGE, m, y, W - 2 * m, row, ID_D_ADDR);
        SendMessageA(ad, EM_LIMITTEXT, 80, 0);
        y += row + 14;
        child(d, "BUTTON", "OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, W - 2 * 85 - m - 6, y, 85, row + 4, IDOK);
        child(d, "BUTTON", "Cancel", WS_TABSTOP | BS_PUSHBUTTON, 0, W - 85 - m, y, 85, row + 4, IDCANCEL);
        RECT rc = { 0, 0, W, y + row + 4 + m };
        AdjustWindowRectEx(&rc, (DWORD)GetWindowLongA(d, GWL_STYLE), FALSE, (DWORD)GetWindowLongA(d, GWL_EXSTYLE));
        SetWindowPos(d, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT pr, me;
        HWND owner = GetParent(d) ? GetParent(d) : GetDesktopWindow();
        GetWindowRect(owner, &pr); GetWindowRect(d, &me);
        SetWindowPos(d, NULL, pr.left + (pr.right - pr.left - (me.right - me.left)) / 2, pr.top + (pr.bottom - pr.top - (me.bottom - me.top)) / 2,
                     0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetFocus(a->name[0] && a->addr_editable && !a->addr[0] ? ad : e);
        SendMessageA(GetFocus(), EM_SETSEL, 0, -1);
        return FALSE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(w) == IDOK && a) {
            char name[64], addr[96];
            GetDlgItemTextA(d, ID_D_NAME, name, sizeof name);
            GetDlgItemTextA(d, ID_D_ADDR, addr, sizeof addr);
            clean_name(name); clean_name(addr);
            char *s = addr; while (*s == ' ') s++;
            int n = (int)strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0;
            if (a->addr_editable && !s[0]) { MessageBoxA(d, "Type the host's IP address or computer name.", "GTA2 Online", MB_OK | MB_ICONINFORMATION); return TRUE; }
            if (a->addr_editable && !net_resolve(s)) {
                if (MessageBoxA(d, "This address cannot be found right now. Keep it anyway?", "GTA2 Online", MB_YESNO | MB_ICONQUESTION) != IDYES) return TRUE;
            }
            if (!name[0]) lstrcpynA(name, s, sizeof name);
            lstrcpynA(a->name, name, 64);
            lstrcpynA(a->addr, s, 96);
            EndDialog(d, 1);
        } else if (LOWORD(w) == IDCANCEL) EndDialog(d, 0);
        return TRUE;
    }
    return FALSE;
}

static BOOL fav_ask(HWND owner, const char *title, char name[64], char addr[96], BOOL addr_editable)
{
    static struct { DLGTEMPLATE t; WORD menu, cls, title; } __attribute__((aligned(4))) tpl;
    memset(&tpl, 0, sizeof tpl);
    tpl.t.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    tpl.t.cx = 200; tpl.t.cy = 90;
    FavAsk a = { title, name, addr, addr_editable };
    return DialogBoxIndirectParamA(g_self, &tpl.t, GetAncestor(owner, GA_ROOT), fav_proc, (LPARAM)&a) == 1;
}

static void list_refresh(HWND d, BOOL ask);

static void add_clicked(HWND d)
{
    if (g_nfav >= MAX_FAV) { MessageBoxA(d, "The favourites list is full (20). Remove one first.", "GTA2 Online", MB_OK | MB_ICONINFORMATION); return; }
    char name[64] = "", addr[96] = "";
    if (!fav_ask(d, "Add a game by address", name, addr, TRUE)) return;
    char target[96];
    snprintf(target, sizeof target, "lan:%s", addr);
    int i = fav_find(target);
    if (i < 0) i = g_nfav++;
    lstrcpynA(g_fav[i].target, target, sizeof g_fav[i].target);
    lstrcpynA(g_fav[i].name, name, sizeof g_fav[i].name);
    fav_save();
    list_refresh(d, TRUE);
}

static void fav_clicked(HWND d)
{
    Row *r = selected_row(d);
    if (!r || r->fav >= 0) return;
    if (g_nfav >= MAX_FAV) { MessageBoxA(d, "The favourites list is full (20). Remove one first.", "GTA2 Online", MB_OK | MB_ICONINFORMATION); return; }
    lstrcpynA(g_fav[g_nfav].target, r->target, sizeof g_fav[0].target);
    lstrcpynA(g_fav[g_nfav].name, r->name, sizeof g_fav[0].name);
    g_nfav++;
    fav_save();
    list_refresh(d, FALSE);
}

static void rename_clicked(HWND d)
{
    Row *r = selected_row(d);
    if (!r || r->fav < 0) return;
    Fav *f = &g_fav[r->fav];
    BOOL lan = !strncmp(f->target, "lan:", 4);
    char name[64], addr[96];
    lstrcpynA(name, f->name, sizeof name);
    lstrcpynA(addr, lan ? f->target + 4 : f->target, sizeof addr);
    if (!fav_ask(d, "Favourite", name, addr, lan)) return;
    lstrcpynA(f->name, name, sizeof f->name);
    if (lan) snprintf(f->target, sizeof f->target, "lan:%s", addr);
    fav_save();
    list_refresh(d, TRUE);
}

static void remove_clicked(HWND d)
{
    Row *r = selected_row(d);
    if (!r) return;
    if (r->fav >= 0) {
        for (int i = r->fav; i < g_nfav - 1; i++) g_fav[i] = g_fav[i + 1];
        g_nfav--;
        fav_save();
    } else if (r->kind == R_RECENT) {
        char line[200], keep[MAX_RECENT][200];
        int n = 0;
        for (int i = 1; i <= MAX_RECENT; i++) {
            char key[16];
            snprintf(key, sizeof key, "Recent%d", i);
            portreg_get_own_str(key, line, sizeof line);
            size_t tl = strlen(r->target);
            if (line[0] && !(!strncmp(line, r->target, tl) && line[tl] == '|')) lstrcpynA(keep[n++], line, 200);
        }
        for (int i = 0; i < MAX_RECENT; i++) {
            char key[16];
            snprintf(key, sizeof key, "Recent%d", i + 1);
            portreg_set_own_str(key, i < n ? keep[i] : "");
        }
    } else return;
    list_refresh(d, FALSE);
}

/* ---------------------------------------------------------------- the game list */

static void buttons_state(HWND d)
{
    Row *r = selected_row(d);
    EnableWindow(GetDlgItem(d, ID_JOIN), r != NULL);
    EnableWindow(GetDlgItem(d, ID_FAV), r && r->fav < 0);
    EnableWindow(GetDlgItem(d, ID_RENAME), r && r->fav >= 0);
    EnableWindow(GetDlgItem(d, ID_REMOVE), r && (r->fav >= 0 || r->kind == R_RECENT));
}

static void row_text(const Row *r, int col, char *out, size_t cap)
{
    out[0] = 0;
    switch (col) {
    case 0:
        if (r->live && r->kind != R_FAV) WideCharToMultiByte(CP_ACP, 0, r->b.name, -1, out, (int)cap, NULL, NULL);
        else lstrcpynA(out, r->name, (int)cap);
        if (r->live && r->b.haspass) strncat(out, " (password)", cap - strlen(out) - 1);
        break;
    case 1:
        if (r->live) {
            if (r->b.other_ver) lstrcpynA(out, "other version", (int)cap);
            else snprintf(out, cap, "%lu/%lu%s", (unsigned long)r->b.people, (unsigned long)r->b.max, r->b.started ? " running" : "");
        } else if (!strncmp(r->target, "steam:", 6)) lstrcpynA(out, "Steam", (int)cap);
        else lstrcpynA(out, "not hosting", (int)cap);
        break;
    case 2:
        if (r->live) WideCharToMultiByte(CP_ACP, 0, r->b.map, -1, out, (int)cap, NULL, NULL);
        break;
    case 3:
        snprintf(out, cap, "%s", r->kind == R_FAV ? "Favourite" : r->kind == R_LAN ? "LAN" : "Recent");
        if (!strncmp(r->target, "lan:", 4) && r->kind != R_LAN) snprintf(out + strlen(out), cap - strlen(out), ", %s", r->target + 4);
        break;
    }
}

/* the rows: favourites, LAN games found now, recent games; ask: send "find games" now (else only the answers) */
static void list_refresh(HWND d, BOOL ask)
{
    (void)ask;
    HWND lv = GetDlgItem(d, ID_LIST);
    if (!lv) return;
    char keep[96] = "";
    Row *sel = selected_row(d);
    if (sel) lstrcpynA(keep, sel->target, sizeof keep);

    /* favourite addresses (looked up again every 30 s: a computer name or a dynamic address may change) */
    DWORD ips[MAX_FAV];
    int nips = 0;
    DWORD now = GetTickCount();
    for (int i = 0; i < g_nfav; i++) {
        if (strncmp(g_fav[i].target, "lan:", 4)) continue;
        if (!g_fav_ip_at[i] || now - g_fav_ip_at[i] > 30000) { g_fav_ip[i] = net_resolve(g_fav[i].target + 4); g_fav_ip_at[i] = now | 1; }
        if (g_fav_ip[i]) ips[nips++] = g_fav_ip[i];
    }
    SesBrowse found[32];
    int nf = ses_browse_lan(found, 32, ips, nips);
    BOOL used[32] = { 0 };

    g_nrows = 0;
    for (int i = 0; i < g_nfav && g_nrows < MAX_ROWS; i++) {
        Row *r = &g_rows[g_nrows++];
        memset(r, 0, sizeof *r);
        r->kind = R_FAV; r->fav = i;
        lstrcpynA(r->target, g_fav[i].target, sizeof r->target); lstrcpynA(r->name, g_fav[i].name, sizeof r->name);
        if (!strncmp(r->target, "lan:", 4) && g_fav_ip[i]) {
            struct { BYTE a, b, c, d; } *q = (void *)&g_fav_ip[i];
            char t[96];
            snprintf(t, sizeof t, "lan:%u.%u.%u.%u", q->a, q->b, q->c, q->d);
            for (int k = 0; k < nf; k++) if (!used[k] && !strcmp(found[k].target, t)) { r->live = TRUE; r->b = found[k]; used[k] = TRUE; break; }
        }
    }
    for (int k = 0; k < nf && g_nrows < MAX_ROWS; k++) {
        if (used[k]) continue;
        Row *r = &g_rows[g_nrows++];
        memset(r, 0, sizeof *r);
        r->kind = R_LAN; r->fav = -1; r->live = TRUE; r->b = found[k];
        lstrcpynA(r->target, found[k].target, sizeof r->target);
        WideCharToMultiByte(CP_ACP, 0, found[k].name, -1, r->name, sizeof r->name, NULL, NULL);
        clean_name(r->name);
        used[k] = TRUE;
    }
    for (int i = 1; i <= MAX_RECENT && g_nrows < MAX_ROWS; i++) {
        char key[16], line[200];
        snprintf(key, sizeof key, "Recent%d", i);
        portreg_get_own_str(key, line, sizeof line);
        char *bar = strchr(line, '|');
        if (!line[0] || !bar) continue;
        *bar = 0;
        BOOL dup = fav_find(line) >= 0;
        for (int k = 0; k < g_nrows && !dup; k++) if (!_stricmp(g_rows[k].target, line)) dup = TRUE;
        if (dup) continue;
        Row *r = &g_rows[g_nrows++];
        memset(r, 0, sizeof *r);
        r->kind = R_RECENT; r->fav = -1;
        lstrcpynA(r->target, line, sizeof r->target); lstrcpynA(r->name, bar + 1, sizeof r->name);
    }

    SendMessageA(lv, WM_SETREDRAW, FALSE, 0);
    int count = (int)SendMessageA(lv, LVM_GETITEMCOUNT, 0, 0), pick = -1;
    for (int i = 0; i < g_nrows; i++) {
        char t[128];
        row_text(&g_rows[i], 0, t, sizeof t);
        LVITEMA it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i; it.pszText = t; it.lParam = i;
        if (i < count) SendMessageA(lv, LVM_SETITEMA, 0, (LPARAM)&it); else SendMessageA(lv, LVM_INSERTITEMA, 0, (LPARAM)&it);
        for (int c = 1; c < 4; c++) {
            row_text(&g_rows[i], c, t, sizeof t);
            LVITEMA sub = { 0 };
            sub.iSubItem = c; sub.pszText = t;
            SendMessageA(lv, LVM_SETITEMTEXTA, i, (LPARAM)&sub);
        }
        if (keep[0] && !_stricmp(g_rows[i].target, keep) && pick < 0) pick = i;
    }
    for (int i = count - 1; i >= g_nrows; i--) SendMessageA(lv, LVM_DELETEITEM, i, 0);
    for (int i = 0; i < g_nrows; i++) {
        LVITEMA st = { 0 };
        st.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        st.state = i == pick ? LVIS_SELECTED | LVIS_FOCUSED : 0;
        SendMessageA(lv, LVM_SETITEMSTATE, i, (LPARAM)&st);
    }
    SendMessageA(lv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lv, NULL, FALSE);
    buttons_state(d);
}

/* ---------------------------------------------------------------- page */

static void target_label(HWND d)
{
    int mode = (int)SendDlgItemMessageA(d, ID_MODE, CB_GETCURSEL, 0, 0);
    BOOL tag = mode == 2;
    SetDlgItemTextA(d, ID_TARGET_L, mode == 1 ? "Points to win" : "Frags to win");
    if (!tag) SetDlgItemInt(d, ID_TARGET, mode == 1 ? net_get("s_limit", 10000) : net_get("f_limit", 10), FALSE);
    EnableWindow(GetDlgItem(d, ID_TARGET), !tag);
    EnableWindow(GetDlgItem(d, ID_TARGET_L), !tag);
}

static int text_w(HWND d, const char *s)
{
    SIZE z = { 0, 0 };
    HDC dc = GetDC(d);
    HGDIOBJ old = SelectObject(dc, g_font ? (HGDIOBJ)g_font : GetStockObject(DEFAULT_GUI_FONT));
    GetTextExtentPoint32A(dc, s, (int)strlen(s), &z);
    SelectObject(dc, old);
    ReleaseDC(d, dc);
    return z.cx;
}

static HWND combo(HWND d, int id, const char *const *items, int n, int sel)
{
    HWND c = child(d, "COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 10, 200, id);
    for (int i = 0; i < n; i++) SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)items[i]);
    SendMessageA(c, CB_SETCURSEL, sel, 0);
    return c;
}

static void make_controls(HWND d)
{
    char name[64] = "";
    portreg_player_name(name, sizeof name);
    const char *why = steam_unavailable_why();
    char steam1[96], steam2[96];
    snprintf(steam1, sizeof steam1, "%s%s%s", g_conns[1], why ? " - " : "", why ? why : "");
    snprintf(steam2, sizeof steam2, "%s%s%s", g_conns[2], why ? " - " : "", why ? why : "");
    const char *conns[] = { g_conns[0], steam1, steam2 };
    int conn = (int)net_get("protocol_selected", 0);

    child(d, "STATIC", "Connection", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_CONN_L);
    combo(d, ID_CONN, conns, 3, conn >= 0 && conn <= 2 ? conn : 0);
    child(d, "STATIC", "Your name", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_NAME_L);
    HWND ne = child(d, "EDIT", name, WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 0, 0, 10, 10, ID_NAME);
    SendMessageA(ne, EM_LIMITTEXT, 15, 0);                     /* GTA2's name fields */

    child(d, "BUTTON", "Host a game", BS_GROUPBOX, 0, 0, 0, 10, 10, ID_HOST_GRP);
    const char *maps[MAP_COUNT];
    int mi = 0;
    DWORD cur = net_get("map_index", 4);
    for (int i = 0; i < MAP_COUNT; i++) { maps[i] = g_maps[i].name; if (cur / 5 == g_maps[i].index / 5) mi = i; }
    child(d, "STATIC", "Map", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_MAP_L);
    combo(d, ID_MAP, maps, MAP_COUNT, mi);
    static const char *modes[] = { "Frag Game", "Points Game", "Tag Game" };
    int gt = (int)net_get("game_type", 1) - 1;
    child(d, "STATIC", "Game", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_MODE_L);
    combo(d, ID_MODE, modes, 3, gt >= 0 && gt <= 2 ? gt : 0);
    static const char *speeds[] = { "Slow", "Normal", "Fast" };
    int sp = (int)net_get("game_speed", 1);
    child(d, "STATIC", "Speed", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_SPEED_L);
    combo(d, ID_SPEED, speeds, 3, sp >= 0 && sp <= 2 ? sp : 1);
    child(d, "STATIC", "Frags to win", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_TARGET_L);
    HWND te = child(d, "EDIT", "", WS_TABSTOP | ES_NUMBER, WS_EX_CLIENTEDGE, 0, 0, 10, 10, ID_TARGET);
    SendMessageA(te, EM_LIMITTEXT, 6, 0);
    child(d, "STATIC", "Time limit (min)", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_TIME_L);
    HWND tm = child(d, "EDIT", "", WS_TABSTOP | ES_NUMBER, WS_EX_CLIENTEDGE, 0, 0, 10, 10, ID_TIME);
    SendMessageA(tm, EM_LIMITTEXT, 3, 0);
    SetDlgItemInt(d, ID_TIME, net_get("game_time_limit", 0), FALSE);
    static const char *bots[] = { "0", "1", "2", "3", "4", "5" };
    int nb = (int)portreg_get_own("Bots", 0);              /* not bots_wanted(): that checks gta2.exe code, this is GTA2 Manager */
    child(d, "STATIC", "Bots", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_BOTS_L);
    combo(d, ID_BOTS, bots, 6, nb >= 0 && nb <= 5 ? nb : 0);
    child(d, "BUTTON", "Cops", WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 10, 10, ID_COPS);
    CheckDlgButton(d, ID_COPS, net_get("police", 0) ? BST_CHECKED : BST_UNCHECKED);
    child(d, "STATIC", "Password", SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 10, 10, ID_PASS_L);
    HWND pe = child(d, "EDIT", "", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, 0, 0, 10, 10, ID_PASS);
    SendMessageA(pe, EM_LIMITTEXT, 63, 0);
    child(d, "BUTTON", "Host game", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_HOST);
    target_label(d);

    child(d, "BUTTON", "Join a game", BS_GROUPBOX, 0, 0, 0, 10, 10, ID_JOIN_GRP);
    HWND lv = child(d, "SysListView32", "", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | LVS_SHOWSELALWAYS,
                    WS_EX_CLIENTEDGE, 0, 0, 10, 10, ID_LIST);
    if (lv) {
        SendMessageA(lv, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP, LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);   /* a cut-off name shows whole on hover */
        static const char *cols[] = { "Game", "Players", "Map", "Where" };
        static const int widths[] = { 120, 70, 70, 100 };
        for (int c = 0; c < 4; c++) {
            LVCOLUMNA col = { LVCF_TEXT | LVCF_WIDTH };
            col.pszText = (char *)cols[c]; col.cx = widths[c];
            SendMessageA(lv, LVM_INSERTCOLUMNA, c, (LPARAM)&col);
        }
    }
    child(d, "BUTTON", "Join", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_JOIN);
    child(d, "BUTTON", "All games...", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_ALL);
    child(d, "BUTTON", "Add address...", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_ADD);
    child(d, "BUTTON", "Favourite", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_FAV);
    child(d, "BUTTON", "Rename...", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_RENAME);
    child(d, "BUTTON", "Remove", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 10, 10, ID_REMOVE);
    child(d, "STATIC", "LAN games show up here by themselves. Steam games: press All games..., or pick a game you joined before.",
          SS_LEFT | SS_NOPREFIX, 0, 0, 0, 10, 10, ID_HINT);
}

static void put(HWND d, int id, int x, int y, int w, int h)
{
    HWND c = GetDlgItem(d, id);
    if (c) SetWindowPos(c, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* positions follow the page size (font height for the rows) */
static void place(HWND d)
{
    RECT c;
    GetClientRect(d, &c);
    int m = 7, W = c.right - 2 * m, rh = g_line + 8, gap = 5, step = rh + gap;
    int cb_h = rh + 160;                                        /* combobox: with its drop-down */
    int y = m;
    /* Connection [..........]   Your name [......] */
    int lw = text_w(d, "Connection") + 6, nw = text_w(d, "Your name") + 6;
    int name_w = 110, conn_w = W - lw - nw - name_w - 12;
    put(d, ID_CONN_L, m, y, lw, rh); put(d, ID_CONN, m + lw, y, conn_w, cb_h);
    put(d, ID_NAME_L, m + lw + conn_w + 12, y, nw, rh); put(d, ID_NAME, c.right - m - name_w, y, name_w, rh);
    y += step + 2;

    /* Host a game: two columns of label + field, four rows; Host game at the bottom right */
    int gx = m, gw = W, top = y, in = 8;
    int ix = gx + in, iw = gw - 2 * in, cgap = 14;
    int colw = (iw - cgap) / 2;
    static const char *left[] = { "Map", "Speed", "Frags to win", "Points to win", "Password" };
    static const char *right[] = { "Game", "Bots", "Time limit (min)" };
    int labl = 0, labr = 0;
    for (int i = 0; i < 5; i++) { int t = text_w(d, left[i]); if (t > labl) labl = t; }
    for (int i = 0; i < 3; i++) { int t = text_w(d, right[i]); if (t > labr) labr = t; }
    labl += 8; labr += 8;
    int x0 = ix, x1 = ix + colw + cgap, fl = colw - labl, fr = colw - labr;
    int r1 = top + g_line + 6, r2 = r1 + step, r3 = r2 + step, r4 = r3 + step;
    put(d, ID_MAP_L, x0, r1, labl, rh);    put(d, ID_MAP, x0 + labl, r1, fl, cb_h);
    put(d, ID_MODE_L, x1, r1, labr, rh);   put(d, ID_MODE, x1 + labr, r1, fr, cb_h);
    put(d, ID_SPEED_L, x0, r2, labl, rh);  put(d, ID_SPEED, x0 + labl, r2, fl, cb_h);
    int bots_w = text_w(d, "5") + GetSystemMetrics(SM_CXVSCROLL) + 24;
    put(d, ID_BOTS_L, x1, r2, labr, rh);   put(d, ID_BOTS, x1 + labr, r2, bots_w, cb_h);
    put(d, ID_TARGET_L, x0, r3, labl, rh); put(d, ID_TARGET, x0 + labl, r3, fl, rh);
    put(d, ID_TIME_L, x1, r3, labr, rh);   put(d, ID_TIME, x1 + labr, r3, fr, rh);
    put(d, ID_PASS_L, x0, r4, labl, rh);   put(d, ID_PASS, x0 + labl, r4, fl, rh);
    int copsw = text_w(d, "Cops") + GetSystemMetrics(SM_CXMENUCHECK) + 10;
    put(d, ID_COPS, x1, r4, copsw, rh);
    int hostw = text_w(d, "Host game") + 30;
    if (hostw < 90) hostw = 90;
    put(d, ID_HOST, ix + iw - hostw, r4 - 2, hostw, rh + 4);
    int bottom = r4 + rh + 10;
    put(d, ID_HOST_GRP, gx, top, gw, bottom - top);
    y = bottom + 6;

    /* Join a game: the list over its full width, two rows of buttons below it, a two-line hint at the bottom */
    int jtop = y, jbottom = c.bottom - m;
    put(d, ID_JOIN_GRP, gx, jtop, gw, jbottom - jtop);
    int bh = rh + 4, hint_h = 2 * g_line, lx = ix, ly = jtop + g_line + 6;
    int hint_y = jbottom - 8 - hint_h;
    int b2 = hint_y - 6 - bh, b1 = b2 - 4 - bh;
    put(d, ID_LIST, lx, ly, iw, b1 - 6 - ly);
    int btw = (iw - 2 * 6) / 3;
    static const int ids[] = { ID_JOIN, ID_ALL, ID_ADD, ID_FAV, ID_RENAME, ID_REMOVE };
    for (int i = 0; i < 6; i++) put(d, ids[i], lx + (i % 3) * (btw + 6), i < 3 ? b1 : b2, btw, bh);
    put(d, ID_HINT, lx, hint_y, iw, hint_h);
    HWND lv = GetDlgItem(d, ID_LIST);
    if (lv) {
        RECT r;
        GetClientRect(lv, &r);
        int pw = text_w(d, "Players") + 12, mw = text_w(d, "Residential") + 10, ww = text_w(d, "Favourite, 10.0.0.10") + 10;
        int rest = r.right - GetSystemMetrics(SM_CXVSCROLL) - pw - mw - ww;
        if (rest < 90) { ww -= 90 - rest; rest = 90; }
        SendMessageA(lv, LVM_SETCOLUMNWIDTH, 0, rest);
        SendMessageA(lv, LVM_SETCOLUMNWIDTH, 1, pw);
        SendMessageA(lv, LVM_SETCOLUMNWIDTH, 2, mw);
        SendMessageA(lv, LVM_SETCOLUMNWIDTH, 3, ww);
    }
}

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

static INT_PTR CALLBACK page_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_INITDIALOG: {
        g_font = (HFONT)SendMessageA(GetParent(d), WM_GETFONT, 0, 0);
        if (!g_font) g_font = (HFONT)SendMessageA(d, WM_GETFONT, 0, 0);
        TEXTMETRICA tm;
        HDC dc = GetDC(d);
        HGDIOBJ old = SelectObject(dc, g_font ? (HGDIOBJ)g_font : GetStockObject(DEFAULT_GUI_FONT));
        if (GetTextMetricsA(dc, &tm)) g_line = tm.tmHeight + tm.tmExternalLeading;
        SelectObject(dc, old);
        ReleaseDC(d, dc);
        fav_load();
        make_controls(d);
        fit_page(d);
        place(d);
        return TRUE;
    }
    case WM_SIZE:
        place(d);
        return FALSE;
    case WM_TIMER:
        if (w == TIMER_ID) list_refresh(d, TRUE);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_HOST: if (HIWORD(w) == BN_CLICKED) host_clicked(d); return TRUE;
        case ID_JOIN: if (HIWORD(w) == BN_CLICKED) join_clicked(d); return TRUE;
        case ID_ALL: if (HIWORD(w) == BN_CLICKED) all_clicked(d); return TRUE;
        case ID_ADD: if (HIWORD(w) == BN_CLICKED) add_clicked(d); return TRUE;
        case ID_FAV: if (HIWORD(w) == BN_CLICKED) fav_clicked(d); return TRUE;
        case ID_RENAME: if (HIWORD(w) == BN_CLICKED) rename_clicked(d); return TRUE;
        case ID_REMOVE: if (HIWORD(w) == BN_CLICKED) remove_clicked(d); return TRUE;
        case ID_MODE: if (HIWORD(w) == CBN_SELCHANGE) target_label(d); return TRUE;
        case ID_CONN: if (HIWORD(w) == CBN_SELCHANGE) net_set("protocol_selected", (DWORD)conn_now(d)); return TRUE;
        }
        return FALSE;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)l;
        if (n->code == PSN_SETACTIVE) {
            fit_page(d);
            fav_load();
            list_refresh(d, TRUE);
            SetTimer(d, TIMER_ID, 2000, NULL);
            return FALSE;
        }
        if (n->code == PSN_KILLACTIVE) { KillTimer(d, TIMER_ID); net_browse_stop(); return FALSE; }
        if (n->idFrom == ID_LIST) {
            if (n->code == LVN_ITEMCHANGED) buttons_state(d);
            else if (n->code == NM_DBLCLK && selected_row(d)) join_clicked(d);
        }
        return FALSE;
    }
    case WM_DESTROY:
        KillTimer(d, TIMER_ID);
        net_browse_stop();
        return FALSE;
    }
    return FALSE;
}

static WORD g_tmpl[64] __attribute__((aligned(4)));

static const DLGTEMPLATE *make_template(void)
{
    DLGTEMPLATE *t = (DLGTEMPLATE *)g_tmpl;
    memset(g_tmpl, 0, sizeof g_tmpl);
    t->style = WS_CHILD | WS_DISABLED | WS_CAPTION | DS_SETFONT | DS_3DLOOK | DS_CONTROL;
    t->cx = 200; t->cy = 120;                    /* smaller than the other pages: the sheet keeps its size */
    WORD *p = (WORD *)(t + 1);
    *p++ = 0; *p++ = 0; *p++ = 0;
    *p++ = 8;
    MultiByteToWideChar(CP_ACP, 0, "MS Sans Serif", -1, (WCHAR *)p, 32);
    return t;
}

typedef HPROPSHEETPAGE (WINAPI *CreatePage_t)(LPCPROPSHEETPAGEA);
typedef BOOL (WINAPI *InitCC_t)(const INITCOMMONCONTROLSEX *);

void onlineui_add(HWND sheet)
{
    HMODULE cc = GetModuleHandleA("comctl32.dll");
    CreatePage_t create = cc ? (CreatePage_t)GetProcAddress(cc, "CreatePropertySheetPageA") : NULL;
    InitCC_t init = cc ? (InitCC_t)GetProcAddress(cc, "InitCommonControlsEx") : NULL;
    if (!create) { gl_log("manager: no Online tab (comctl32 not found)"); return; }
    if (init) { INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES }; init(&icc); }
    PROPSHEETPAGEA psp;
    memset(&psp, 0, sizeof psp);
    psp.dwSize = PROPSHEETPAGEA_V1_SIZE;
    psp.dwFlags = PSP_DLGINDIRECT | PSP_USETITLE;
    psp.hInstance = g_self;
    psp.pResource = make_template();
    psp.pszTitle = "Online";
    psp.pfnDlgProc = page_proc;
    HPROPSHEETPAGE page = create(&psp);
    if (!page || !SendMessageA(sheet, PSM_ADDPAGE, 0, (LPARAM)page)) gl_log("manager: Online tab could not be added");
}
