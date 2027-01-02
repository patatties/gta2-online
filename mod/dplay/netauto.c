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
 * Without these variables nothing changes.
 *
 * Host settings for one start without GTA2 Manager (TwoFly's HOST form). With GTA2_NET_AUTO=host, each of these
 * that is set is written to the settings file exactly as the Online tab writes it, so GTA2 opens the host lobby
 * with it (and keeps it as the next default, as the Online tab does). Each is read once and wiped. Bad values
 * are logged and skipped.
 *   GTA2_NET_NAME   player name (= the game's name in the list), at most 15 characters
 *   GTA2_NET_MAP    1 Downtown, 2 Face Off, 3 Hidden surprise, 4 Industrial, 5 Residential, 6 Tiny Town
 *                   (or the name; the 6-player versions, as in the Online tab)
 *   GTA2_NET_TYPE   frags / points / tag
 *   GTA2_NET_LIMIT  the frag or points target (frags / points games)
 *   GTA2_NET_TIME   time limit in minutes, 0 = none
 *   GTA2_NET_SPEED  game speed 0-2 (as GTA2's lobby list: 0 = the first entry)
 *   GTA2_NET_COPS   0 / 1
 *   GTA2_NET_BOTS   0-5
 *   GTA2_NET_PROTO  lan / steam (join too; without it a join takes the connection from its target)
 *   GTA2_NET_WHO    all / friends: who sees a Steam game (Steam lobby: public or friends only) */
#include "gta2online.h"
#include "partylan.h"
#include <string.h>
#include <stdlib.h>

enum { ID_LIST = 1000, ID_JOIN = 1001, ID_CREATE = 1002, ID_PASS = 0x7A62 };
enum { A_NONE, A_HOST, A_JOIN };

static int g_mode;
static int g_step;                 /* 0 waiting, 1 pressed, 2 done */
static DWORD g_since, g_pressed;
static WCHAR g_pass[64];
static char g_join[96];            /* the target, given to session.c at the first tick (not in DllMain: DNS) */

/* one GTA2_NET_* variable, read and wiped; FALSE when not set */
static BOOL take_env(const char *name, char *out, DWORD cap)
{
    DWORD n = GetEnvironmentVariableA(name, out, cap);
    SetEnvironmentVariableA(name, NULL);
    if (!n || n >= cap) { out[0] = 0; return FALSE; }
    return TRUE;
}

static BOOL take_num(const char *name, DWORD lo, DWORD hi, DWORD *v)
{
    char t[16], *end;
    if (!take_env(name, t, sizeof t)) return FALSE;
    unsigned long x = strtoul(t, &end, 10);
    if (end == t || *end || x < lo || x > hi) { gl_log("netauto: %s=%s ignored (allowed: %lu-%lu)", name, t, lo, hi); return FALSE; }
    *v = (DWORD)x;
    return TRUE;
}

static void net_set(const char *name, DWORD v) { portreg_set_value(GTA2_NETWORK_KEY, name, REG_DWORD, &v, 4); }

/* GTA2_NET_PROTO / GTA2_NET_WHO; join_target: the connection a join's target was found on */
static void take_protocol(const char *join_target)
{
    char proto[16] = "", who[16] = "";
    take_env("GTA2_NET_PROTO", proto, sizeof proto);
    take_env("GTA2_NET_WHO", who, sizeof who);
    if (pl_on()) { online_write_protocol(0); return; }
    int now = (int)portreg_get_dword(GTA2_NETWORK_KEY, "protocol_selected", 0), conn = -1;
    if (!_stricmp(proto, "lan")) conn = 0;
    else if (!_stricmp(proto, "steam")) conn = !_stricmp(who, "friends") ? 2 : !_stricmp(who, "all") ? 1 : (now == 2 ? 2 : 1);
    else if (proto[0]) gl_log("netauto: GTA2_NET_PROTO=%s ignored (lan or steam)", proto);
    else if (join_target && !_strnicmp(join_target, "lan:", 4)) conn = 0;
    else if (join_target && !_strnicmp(join_target, "steam:", 6)) conn = now == 0 ? 1 : now;
    else if (who[0] && now != 0) conn = !_stricmp(who, "friends") ? 2 : 1;   /* WHO alone: the Steam choice only */
    if (who[0] && _stricmp(who, "all") && _stricmp(who, "friends")) gl_log("netauto: GTA2_NET_WHO=%s ignored (all or friends)", who);
    /* a settings file that never had a connection (TwoFly on a fresh profile, GTA2 Manager never opened):
     * GTA2's Create would fail without one, so write the one chosen (or the default, LAN) */
    BOOL stored = portreg_get_dword(GTA2_NETWORK_KEY, "UseConnections", 0) != 0;
    if (conn < 0 && !stored) conn = now;
    if (conn < 0 || (conn == now && stored)) return;
    online_write_protocol(conn);
    gl_log("netauto: connection %s", conn == 0 ? "LAN" : conn == 1 ? "Steam (everyone)" : "Steam (friends only)");
}

static void take_name(void)
{
    char name[64];
    if (!take_env("GTA2_NET_NAME", name, sizeof name)) return;
    for (char *c = name; *c; c++) if (*c == '|' || (unsigned char)*c < 0x20) *c = ' ';
    char *s = name; while (*s == ' ') s++;
    int n = (int)strlen(s);
    if (n > 15) n = 15;                                 /* GTA2's name fields hold 15 characters */
    while (n && s[n - 1] == ' ') n--;
    s[n] = 0;
    if (!n) return;
    portreg_set_value(GTA2_NETWORK_KEY, "PlayerName", REG_SZ, s, (DWORD)n + 1);
    gl_log("netauto: player name from GTA2_NET_NAME");
}

/* the host lobby's settings, as GTA2 Manager > Online writes them */
static void take_host_settings(void)
{
    char t[32]; DWORD v, type = portreg_get_dword(GTA2_NETWORK_KEY, "game_type", 1);
    if (take_env("GTA2_NET_MAP", t, sizeof t)) {
        if (online_map_lookup(t, &v)) net_set("map_index", v); else gl_log("netauto: GTA2_NET_MAP=%s ignored (1-6 or a map name)", t);
    }
    if (take_env("GTA2_NET_TYPE", t, sizeof t)) {
        if (!_stricmp(t, "frags")) type = 1; else if (!_stricmp(t, "points")) type = 2; else if (!_stricmp(t, "tag")) type = 3;
        else { gl_log("netauto: GTA2_NET_TYPE=%s ignored (frags, points or tag)", t); type = 0; }
        if (type) net_set("game_type", type);
    }
    /* Points in GTA2 Manager have six digits; its default alone is 10000. */
    if (take_num("GTA2_NET_LIMIT", 1, type == 2 ? 999999 : 999, &v)) {
        if (type == 1) net_set("f_limit", v);
        else if (type == 2) net_set("s_limit", v);
        else gl_log("netauto: GTA2_NET_LIMIT ignored (only for frags or points games)");
    }
    if (take_num("GTA2_NET_TIME", 0, 999, &v)) net_set("game_time_limit", v);
    if (take_num("GTA2_NET_SPEED", 0, 2, &v)) net_set("game_speed", v);
    if (take_num("GTA2_NET_COPS", 0, 1, &v)) net_set("police", v);
    if (take_num("GTA2_NET_BOTS", 0, 5, &v)) portreg_set_own("Bots", v);
}

static const char *g_host_vars[] = { "GTA2_NET_MAP", "GTA2_NET_TYPE", "GTA2_NET_LIMIT", "GTA2_NET_TIME", "GTA2_NET_SPEED",
                                     "GTA2_NET_COPS", "GTA2_NET_BOTS" };

void netauto_init(void)
{
    char v[96];
    if (pl_on()) { /* capture the role before consuming AUTO; keep saved Manager choices */
        portreg_set_volatile();
        SetEnvironmentVariableA("GTA2_NET_PASS", NULL);
        if (!pl_ready()) {
            gl_log("netauto: invalid LAN PARTY configuration, networking blocked");
            return;
        }
    }
    DWORD len = GetEnvironmentVariableA("GTA2_NET_AUTO", v, sizeof v);
    BOOL have = len && len < sizeof v;
    SetEnvironmentVariableA("GTA2_NET_AUTO", NULL);   /* a game started from this one does not inherit it */
    if (!have || (_stricmp(v, "host") && _stricmp(v, "join"))) {   /* host settings only count with a host */
        for (int i = 0; i < (int)(sizeof g_host_vars / sizeof *g_host_vars); i++) SetEnvironmentVariableA(g_host_vars[i], NULL);
        SetEnvironmentVariableA("GTA2_NET_PROTO", NULL); SetEnvironmentVariableA("GTA2_NET_WHO", NULL);
        SetEnvironmentVariableA("GTA2_NET_NAME", NULL);
        return;
    }
    if (!_stricmp(v, "host")) {
        g_mode = A_HOST;
        take_name();
        take_protocol(NULL);
        take_host_settings();
        if (GetEnvironmentVariableW(L"GTA2_NET_PASS", g_pass, 64) >= 64) g_pass[0] = 0;
        g_pass[63] = 0;
        SetEnvironmentVariableA("GTA2_NET_PASS", NULL);
        gl_log("netauto: GTA2 Manager > Online: host a game%s", g_pass[0] ? " with a password" : "");
    } else if (!_stricmp(v, "join")) {
        char t[96] = "";
        take_env("GTA2_NET_JOIN", t, sizeof t);
        for (int i = 0; i < (int)(sizeof g_host_vars / sizeof *g_host_vars); i++) SetEnvironmentVariableA(g_host_vars[i], NULL);
        take_name();
        take_protocol(t[0] ? t : NULL);
        if (!t[0]) return;                           /* nothing to look for: the plain game list */
        g_mode = A_JOIN;
        lstrcpynA(g_join, t, sizeof g_join);
        if (pl_on()) gl_log("netauto: LAN PARTY join");
        else gl_log("netauto: GTA2 Manager > Online: join %s", t);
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
        if (!pl_on()) ses_target_set("");            /* back on the list (join refused or cancelled): every game */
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
        if (pl_on()) { passui_notice(L"Game not found", L"Return to LAN PARTY and try JOIN again."); return; }
        ses_target_set("");
        gl_log("netauto: the game was not found within 20 s, every game listed again");
        passui_notice(L"Game not found", L"The game from GTA2 Manager was not found (the host may not be hosting right now). "
                      L"All games you can join are listed now.");
    }
}