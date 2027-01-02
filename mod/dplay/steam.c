/* Steam transport for the DirectPlay replacement (same design as the FIFA 98 project).
 *
 * steam_api.dll (Valve's 32-bit redistributable, flat API) is loaded at runtime with manual callback
 * dispatch. AppID 480 (Spacewar, Valve's test app) unless steam_appid.txt / SteamAppId say otherwise.
 * - hosting: a Steam lobby + rich presence. "Steam (everyone)" makes it public (lobby browser: everyone with
 *   the same mod version finds it), "Steam (friends only)" a friends-only one. The lobby data describes the
 *   game (keys game=GTA2_STEAM_GAME, ver=GTA2_VERSION, host, name, players, map, ...) and is kept current;
 *   the lobby is joinable while the game can take a player (lobby, or a running game with an open slot)
 * - finding games: the public lobby list of this game and mod version (strict key filter: app 480 has many
 *   unrelated lobbies) is listed straight from the lobby data, and its hosts become targets; "find games"
 *   goes to those hosts, to friends that are in a lobby of this app and to friends whose invite / "Join
 *   game" was accepted; hosts answer directly
 * - traffic: ISteamNetworkingMessages, reliable and ordered, through the Steam relay (no port forwarding)
 * Session frames are the same as on LAN (session.c); Steam players get connection numbers
 * STEAM_PEER_BASE.. so session.c treats them like LAN connections.
 */
#include "gta2online.h"
#include "partylan.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <mmsystem.h>   /* timeBeginPeriod */

#define SAPI __cdecl
#define STEAM_APPID_DEFAULT "480"
#define GTA2_STEAM_GAME "gta2-online"
#define MAX_SPEERS 16
#define MAX_TARGETS 64
#define NKEYS_ALL (16 * 161)   /* all lobby data values, joined */

typedef struct { int32_t user; int32_t id; uint8_t *param; int32_t size; } CallbackMsg;
typedef struct { int32_t type; int32_t size; union { uint64_t steamid; uint8_t buf[128]; } u; } NetIdentity;
/* SteamNetworkingMessage_t start. The 32-bit steam_api packs it to 4 bytes: the peer identity is at 12, not
 * 16 (with 16 every received message looked like identity type 8 and was dropped: 2026-12-05, joins failed) */
#pragma pack(push, 4)
typedef struct { void *data; int32_t size; uint32_t conn; NetIdentity peer; } NetMessage;
#pragma pack(pop)
typedef struct { uint64_t game; uint32_t ip; uint16_t port, qport; uint64_t lobby; } FriendGameInfo;
_Static_assert(sizeof(NetIdentity) == 136, "SteamNetworkingIdentity size");
_Static_assert(offsetof(NetMessage, peer) == 12, "SteamNetworkingMessage_t layout (32-bit)");
_Static_assert(offsetof(FriendGameInfo, lobby) == 16, "FriendGameInfo_t layout");

enum { CB_RICH_JOIN = 337, CB_LOBBY_JOIN = 333, CB_LOBBY_MATCH_LIST = 510, CB_LOBBY_CREATED = 513, CB_CALL_DONE = 703,
       CB_MSG_SESSION_REQUEST = 1251, CB_MSG_SESSION_FAILED = 1252 };
#define ID_STEAMID 16                 /* k_ESteamNetworkingIdentityType_SteamID */
/* reliable (ordered on a channel), no Nagle delay (GTA2 waits for every player's packets each frame, so
 * each message must go out at once), auto-restart a broken session */
#define SEND_RELIABLE (8 | 1 | 32)

static struct {
    HMODULE dll; BOOL ready, tried; int32_t pipe; uint64_t me; uint32_t appid;
    void *user, *friends, *mm, *nm, *utils;
    uint64_t lobby, lobby_call; BOOL hosting; char lobby_name[64];
    BOOL friends_only;                       /* host: "Steam (friends only)"; default public */
    BOOL lobby_public;                       /* the lobby was created public */
    uint64_t list_call; DWORD last_list;     /* lobby browser: public lobby list request */
    char lobby_data[NKEYS_ALL];              /* lobby data last set (only changes go to Steam) */
    uint64_t targets[MAX_TARGETS]; int ntargets;
    struct { uint64_t sid; DWORD last; BOOL used; DWORD est, est_at; } peers[MAX_SPEERS];   /* est: bytes sent, for net_pending without GetSessionConnectionInfo */
    CRITICAL_SECTION lock;
    HANDLE thread;
    DWORD last_friends;
    BOOL (SAPI *IsRunning)(void);
    int (SAPI *InitFlat)(char *);
    int32_t (SAPI *GetHSteamPipe)(void);
    void (SAPI *MDInit)(void);
    void (SAPI *MDRunFrame)(int32_t);
    bool (SAPI *MDNext)(int32_t, CallbackMsg *);
    void (SAPI *MDFree)(int32_t);
    bool (SAPI *MDCallResult)(int32_t, uint64_t, void *, int, int, bool *);
    void *(SAPI *User)(void);
    uint64_t (SAPI *GetSteamID)(void *);
    void *(SAPI *Friends)(void);
    const char *(SAPI *PersonaName)(void *);
    int (SAPI *FriendCount)(void *, int);
    uint64_t (SAPI *FriendByIndex)(void *, int, int);
    bool (SAPI *FriendGamePlayed)(void *, uint64_t, FriendGameInfo *);
    const char *(SAPI *FriendName)(void *, uint64_t);
    const char *(SAPI *FriendRP)(void *, uint64_t, const char *);
    void (SAPI *RequestFriendRP)(void *, uint64_t);
    bool (SAPI *SetRichPresence)(void *, const char *, const char *);
    void (SAPI *ClearRichPresence)(void *);
    void *(SAPI *MM)(void);
    uint64_t (SAPI *CreateLobby)(void *, int, int);
    void (SAPI *LeaveLobby)(void *, uint64_t);
    bool (SAPI *SetLobbyData)(void *, uint64_t, const char *, const char *);
    bool (SAPI *SetLobbyJoinable)(void *, uint64_t, bool);
    void (SAPI *AddStringFilter)(void *, const char *, const char *, int);
    void (SAPI *AddDistanceFilter)(void *, int);
    uint64_t (SAPI *RequestLobbyList)(void *);
    uint64_t (SAPI *GetLobbyByIndex)(void *, int);
    const char *(SAPI *GetLobbyData)(void *, uint64_t, const char *);
    void *(SAPI *NM)(void);
    int (SAPI *SendMessageToUser)(void *, const NetIdentity *, const void *, uint32_t, int, int);
    int (SAPI *ReceiveMessages)(void *, int, NetMessage **, int);
    bool (SAPI *AcceptSession)(void *, const NetIdentity *);
    bool (SAPI *CloseSession)(void *, const NetIdentity *);
    void (SAPI *Release)(NetMessage *);
    void *(SAPI *Utils)(void);
    uint32_t (SAPI *GetAppID)(void *);
    void *(SAPI *NU)(void);
    void (SAPI *InitRelay)(void *);
    void (SAPI *SetDebugOutput)(void *, int, void (__cdecl *)(int, const char *));
    int (SAPI *SessionInfo)(void *, const NetIdentity *, void *, void *);   /* GetSessionConnectionInfo (optional) */
} st;

static void __cdecl steamnet_debug(int level, const char *msg)
{
    static int count;                    /* enough to see a failing connection, not a flood */
    if (count++ < 400) gl_log("steamnet[%d]: %s", level, msg);
}

static NetIdentity identity(uint64_t sid)
{
    NetIdentity id;
    memset(&id, 0, sizeof id);
    id.type = ID_STEAMID; id.size = 8; id.u.steamid = sid;
    return id;
}

static BOOL load_dll(void)
{
    if (st.dll) return TRUE;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\steam_api.dll", g_game_dir);
    st.dll = LoadLibraryA(path);
    if (!st.dll) return FALSE;
    st.IsRunning = (void *)GetProcAddress(st.dll, "SteamAPI_IsSteamRunning");
    return TRUE;
}

/* Steam can be offered: steam_api.dll in the game folder and the Steam client running */
BOOL steam_present(void)
{
    return load_dll() && st.IsRunning && st.IsRunning();
}

/* why Steam cannot be offered right now (NULL: it can): shown in the protocol list instead of hiding Steam */
const char *steam_unavailable_why(void)
{
    if (!load_dll()) return "steam_api.dll missing";
    if (!st.IsRunning) return "old steam_api.dll";
    if (!st.IsRunning()) return "start Steam first";
    return NULL;
}

static void add_target(uint64_t sid, const char *why)
{
    if (!sid || sid == st.me) return;
    for (int i = 0; i < st.ntargets; i++) if (st.targets[i] == sid) return;
    if (st.ntargets == MAX_TARGETS) return;
    st.targets[st.ntargets++] = sid;
    gl_log("steam: %s %s", why, st.FriendName ? st.FriendName(st.friends, sid) : "?");
}

/* a favourite host (GTA2 Manager > Online, netauto.c): "find games" goes to it too, friend or not */
void steam_add_target(unsigned long long sid)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    add_target(sid, "favourite host:");
    LeaveCriticalSection(&st.lock);
}

/* friends in a lobby of this app may be hosting a game: they get "find games" */
static void scan_friends(void)
{
    int n = st.FriendCount(st.friends, 4 /* k_EFriendFlagImmediate */);
    for (int i = 0; i < n; i++) {
        uint64_t f = st.FriendByIndex(st.friends, i, 4);
        FriendGameInfo gi;
        if (!st.FriendGamePlayed(st.friends, f, &gi) || (uint32_t)(gi.game & 0xFFFFFF) != st.appid) continue;
        if (gi.lobby) { add_target(f, "friend in a lobby:"); continue; }
        /* Steam does not always show a friend's lobby: a host also says so in its rich presence */
        const char *rp = st.FriendRP(st.friends, f, "gta2");
        if (rp && !strcmp(rp, "host")) add_target(f, "friend hosting (rich presence):");
        else st.RequestFriendRP(st.friends, f);
    }
}

/* ---------------------------------------------------------------- connections */

static int peer_of(uint64_t sid, BOOL create)
{
    for (int i = 0; i < MAX_SPEERS; i++) if (st.peers[i].used && st.peers[i].sid == sid) return STEAM_PEER_BASE + i;
    if (!create) return -1;
    for (int i = 0; i < MAX_SPEERS; i++)
        if (!st.peers[i].used) {
            st.peers[i].used = TRUE; st.peers[i].sid = sid; st.peers[i].last = GetTickCount();
            st.peers[i].est = 0; st.peers[i].est_at = GetTickCount();
            return STEAM_PEER_BASE + i;
        }
    return -1;
}

int steam_connect(uint64_t sid)
{
    EnterCriticalSection(&st.lock);
    int p = peer_of(sid, TRUE);
    LeaveCriticalSection(&st.lock);
    return p;
}

BOOL steam_send_peer(int peer, const void *data, DWORD len)
{
    int i = peer - STEAM_PEER_BASE;
    if (!st.ready || i < 0 || i >= MAX_SPEERS || !st.peers[i].used) return FALSE;
    NetIdentity id = identity(st.peers[i].sid);
    int r = st.SendMessageToUser(st.nm, &id, data, len, SEND_RELIABLE, 0);
    if (r == 1) {                                                                /* k_EResultOK */
        if (!st.SessionInfo) { steam_pending(peer); st.peers[i].est += len; }
        return TRUE;
    }
    static int logged;                   /* 25 = k_EResultLimitExceeded: the connection's send buffer is full */
    if (logged++ < 20) gl_log("steam: send of %lu bytes to connection %d refused (result %d)", len, peer, r);
    return FALSE;
}

/* bytes waiting to go to a connection (sent but not acknowledged included). Steam keeps at most 512 KB per
 * connection by default and refuses more (k_EResultLimitExceeded): the drop-in feed stays well below that. */
DWORD steam_pending(int peer)
{
    int i = peer - STEAM_PEER_BASE;
    if (!st.ready || i < 0 || i >= MAX_SPEERS || !st.peers[i].used) return 0;
    DWORD now = GetTickCount();
    if (st.SessionInfo) {
        /* SteamNetConnectionRealTimeStatus_t: +40 m_cbPendingReliable, +44 m_cbSentUnackedReliable (ints before
         * the first 64-bit field at +48, so the offsets do not depend on packing) */
        static BYTE info[4096];
        int32_t q[64];
        memset(q, 0, sizeof q);
        NetIdentity id = identity(st.peers[i].sid);
        int state = st.SessionInfo(st.nm, &id, info, q);
        if (state > 0) return (DWORD)q[10] + (DWORD)q[11];
    }
    /* estimate: what we sent, minus 128 KB/s (Steam's lowest default send rate) since */
    DWORD gone = (now - st.peers[i].est_at) * 128;
    st.peers[i].est = st.peers[i].est > gone ? st.peers[i].est - gone : 0;
    st.peers[i].est_at = now;
    return st.peers[i].est;
}

void steam_send_to(uint64_t sid, const void *data, DWORD len)
{
    if (!st.ready) return;
    NetIdentity id = identity(sid);
    st.SendMessageToUser(st.nm, &id, data, len, SEND_RELIABLE, 0);
}

void steam_close_peer(int peer)
{
    int i = peer - STEAM_PEER_BASE;
    if (i < 0 || i >= MAX_SPEERS || !st.peers[i].used) return;
    NetIdentity id = identity(st.peers[i].sid);
    st.CloseSession(st.nm, &id);
    st.peers[i].used = FALSE;
}

void steam_close_peers(void)
{
    for (int i = 0; i < MAX_SPEERS; i++) steam_close_peer(STEAM_PEER_BASE + i);
}

/* "find games" (every second while the game list is open): to every friend or public game host that may
 * host; every 3 s also Steam's list of public games of this mod version (the lobby browser) */
void steam_query(const void *data, DWORD len)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    if (st.list_call && GetTickCount() - st.last_list >= 15000) st.list_call = 0;   /* no answer: ask again */
    if (!st.list_call && GetTickCount() - st.last_list >= 3000) {
        st.last_list = GetTickCount();
        /* app 480 is shared by many games: only lobbies with our game key and exactly our mod version */
        st.AddStringFilter(st.mm, "game", GTA2_STEAM_GAME, 0 /* k_ELobbyComparisonEqual */);
        st.AddStringFilter(st.mm, "ver", GTA2_VERSION, 0);
        st.AddDistanceFilter(st.mm, 3 /* k_ELobbyDistanceFilterWorldwide */);
        st.list_call = st.RequestLobbyList(st.mm);
    }
    static DWORD logged;                 /* once per 10 s: the game asks every second */
    if (GetTickCount() - logged > 10000) {
        logged = GetTickCount();
        gl_log("steam: find games -> %d host(s)%s", st.ntargets, st.ntargets ? "" : " (no friend's game and no public game of another Steam account found yet)");
    }
    for (int i = 0; i < st.ntargets; i++) steam_send_to(st.targets[i], data, len);
    LeaveCriticalSection(&st.lock);
}

/* ---------------------------------------------------------------- hosting: lobby + rich presence */

void steam_host(BOOL on, const WCHAR *game_name)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    if (on && !st.hosting) {
        st.hosting = TRUE;
        WideCharToMultiByte(CP_UTF8, 0, game_name ? game_name : L"", -1, st.lobby_name, sizeof st.lobby_name, NULL, NULL);
        st.lobby_public = !st.friends_only;
        st.lobby_call = st.CreateLobby(st.mm, st.lobby_public ? 2 /* k_ELobbyTypePublic */ : 1 /* friends only */, 6);
        st.SetRichPresence(st.friends, "status", "Hosting a GTA2 network game");
        st.SetRichPresence(st.friends, "gta2", "host");      /* found by friends even when Steam hides the lobby */
        gl_log("steam: hosting, creating a %s lobby", st.lobby_public ? "public (everyone)" : "friends-only");
    } else if (!on && st.hosting) {
        st.hosting = FALSE;
        if (st.lobby) { st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; }
        st.lobby_data[0] = 0;
        st.ClearRichPresence(st.friends);
        gl_log("steam: stopped hosting");
    }
    LeaveCriticalSection(&st.lock);
}

/* chosen with the protocol: "Steam (everyone)" or "Steam (friends only)" (before hosting) */
void steam_set_public(BOOL everyone)
{
    st.friends_only = !everyone;
}

/* ---------------------------------------------------------------- lobby data (lobby browser) */

static void hex_of(const void *p, int n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    const BYTE *b = p;
    for (int i = 0; i < n; i++) { out[2 * i] = hx[b[i] >> 4]; out[2 * i + 1] = hx[b[i] & 15]; }
    out[2 * n] = 0;
}

static BOOL hex_to(const char *s, void *p, int n)
{
    BYTE *b = p;
    if (!s || (int)strlen(s) != 2 * n) return FALSE;
    for (int i = 0; i < 2 * n; i++) {
        char c = s[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return FALSE;
        if (i & 1) b[i / 2] |= (BYTE)v; else b[i / 2] = (BYTE)(v << 4);
    }
    return TRUE;
}

static void utf8_of(const WCHAR *w, char *out, int size)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w ? w : L"", -1, out, size, NULL, NULL)) out[0] = 0;
    out[size - 1] = 0;
}

static void wide_of(const char *s, WCHAR *out, int count)
{
    if (!s || !MultiByteToWideChar(CP_UTF8, 0, s, -1, out, count)) out[0] = 0;
    out[count - 1] = 0;
}

/* keys and values describing the hosted game; the first 3 (game, ver, host) are what finders filter on */
#define NKEYS 16
static const char *const g_keys[NKEYS] = { "game", "ver", "host", "name", "hostname", "inst", "app", "flags", "players",
                                           "max", "open", "state", "map", "mode", "cur", "pass" };

static void advert_values(const SesAdvert *a, char v[NKEYS][160])
{
    snprintf(v[0], 160, "%s", GTA2_STEAM_GAME);
    snprintf(v[1], 160, "%s", GTA2_VERSION);
    snprintf(v[2], 160, "%llu", (unsigned long long)st.me);
    utf8_of(a->name, v[3], 160);
    snprintf(v[4], 160, "%s", st.PersonaName(st.friends));
    hex_of(&a->inst, 16, v[5]);
    hex_of(&a->app, 16, v[6]);
    snprintf(v[7], 160, "%lx %lx %lx %lx %lx %d", (unsigned long)a->flags, (unsigned long)a->user[0], (unsigned long)a->user[1],
             (unsigned long)a->user[2], (unsigned long)a->user[3], a->haspass ? 1 : 0);
    snprintf(v[8], 160, "%lu", (unsigned long)a->people);
    snprintf(v[9], 160, "%lu", (unsigned long)a->max);
    snprintf(v[10], 160, "%d", a->open_slots);
    snprintf(v[11], 160, "%s", a->started ? "running" : "lobby");
    utf8_of(a->map, v[12], 160);
    utf8_of(a->mode, v[13], 160);
    snprintf(v[14], 160, "%lu", (unsigned long)a->cur);           /* players for DirectPlay (free open slots count) */
    snprintf(v[15], 160, "%d", a->haspass ? 1 : 0);              /* password game: only "1", never the password itself */
}

/* host, Steam thread (no lock held): the lobby data follows the game (players, map, running, joinable) */
static void update_lobby(void)
{
    EnterCriticalSection(&st.lock);
    uint64_t lobby = st.lobby;
    LeaveCriticalSection(&st.lock);
    if (!lobby) return;
    SesAdvert a;
    if (!ses_advert(&a)) return;                 /* takes the session lock: never while st.lock is held */
    char v[NKEYS][160], all[NKEYS_ALL];
    advert_values(&a, v);
    int n = 0;
    for (int i = 0; i < NKEYS && n < (int)sizeof all - 1; i++) n += snprintf(all + n, sizeof all - n, "%s|", v[i]);
    snprintf(all + strlen(all), sizeof all - strlen(all), "%d", a.joinable);
    EnterCriticalSection(&st.lock);
    if (st.lobby == lobby && strcmp(all, st.lobby_data)) {
        lstrcpynA(st.lobby_data, all, sizeof st.lobby_data);
        for (int i = 0; i < NKEYS; i++) st.SetLobbyData(st.mm, lobby, g_keys[i], v[i]);
        st.SetLobbyJoinable(st.mm, lobby, a.joinable);
        gl_log("steam: lobby data: '%s'%s %s/%s players, %s open slot(s), %s, map '%s', %s (%s)", v[3], a.haspass ? " (password)" : "", v[8], v[9], v[10], v[11], v[12],
               a.joinable ? "joinable" : "not joinable", st.lobby_public ? "public: in everyone's game list" : "friends only");
    }
    LeaveCriticalSection(&st.lock);
}

/* joiner: public games from the last lobby list, handed to the session layer outside st.lock */
#define MAX_LISTED 32
static struct { SesAdvert a; uint64_t host; } g_listed[MAX_LISTED];
static int g_nlisted;

static const char *ld(uint64_t lobby, const char *key)    /* lobby data, "" when missing */
{
    const char *v = st.GetLobbyData(st.mm, lobby, key);
    return v ? v : "";
}

/* a lobby of the list (st.lock held): only a complete, matching GTA2 lobby counts */
static void list_lobby(uint64_t lobby)
{
    const char *game = ld(lobby, "game"), *ver = ld(lobby, "ver");
    if (!game || strcmp(game, GTA2_STEAM_GAME) || !ver || strcmp(ver, GTA2_VERSION)) return;   /* filtered by Steam too */
    const char *host = ld(lobby, "host");
    uint64_t sid = host ? strtoull(host, NULL, 10) : 0;
    SesAdvert a;
    memset(&a, 0, sizeof a);
    if (!sid || !hex_to(ld(lobby, "inst"), &a.inst, 16) || !hex_to(ld(lobby, "app"), &a.app, 16))
        return;
    unsigned long fl = 0, u[4] = { 0 };
    int pass = 0;
    const char *flags = ld(lobby, "flags");
    if (!flags || sscanf(flags, "%lx %lx %lx %lx %lx %d", &fl, &u[0], &u[1], &u[2], &u[3], &pass) != 6) return;
    a.flags = fl; for (int i = 0; i < 4; i++) a.user[i] = u[i];
    a.haspass = pass != 0 || !strcmp(ld(lobby, "pass"), "1");
    a.people = strtoul(ld(lobby, "players"), NULL, 10);
    a.cur = strtoul(ld(lobby, "cur"), NULL, 10);
    a.max = strtoul(ld(lobby, "max"), NULL, 10);
    a.open_slots = atoi(ld(lobby, "open"));
    a.started = !strcmp(ld(lobby, "state"), "running");
    a.joinable = TRUE;                           /* Steam lists joinable lobbies only */
    wide_of(ld(lobby, "name"), a.name, 64);
    wide_of(ld(lobby, "map"), a.map, 64);
    wide_of(ld(lobby, "mode"), a.mode, 32);
    if (sid != st.me) add_target(sid, "public game of");
    static uint64_t shown[64];                   /* every public game once in the log */
    int k = 0;
    while (k < 64 && shown[k] && shown[k] != lobby) k++;
    if (k < 64 && !shown[k]) {
        shown[k] = lobby;
        gl_log("steam: public game '%s'%s of %s: %lu/%lu players, %s, map '%s', version %s%s", ld(lobby, "name"), a.haspass ? " (password)" : "",
               ld(lobby, "hostname"), (unsigned long)a.people, (unsigned long)a.max, a.started ? "running" : "lobby",
               ld(lobby, "map"), ver, sid == st.me ? " (hosted with your own Steam account: listed, but Steam cannot connect you to yourself)" : "");
    }
    if (g_nlisted < MAX_LISTED) { g_listed[g_nlisted].a = a; g_listed[g_nlisted].host = sid; g_nlisted++; }
}

/* ---------------------------------------------------------------- polling thread */

static int g_lost[MAX_SPEERS], g_nlost;   /* connections lost while st.lock was held: reported after */

static void callbacks(void)
{
    st.MDRunFrame(st.pipe);
    CallbackMsg cb;
    while (st.MDNext(st.pipe, &cb)) {
        if (cb.id == CB_CALL_DONE) {
            uint64_t call;
            memcpy(&call, cb.param, 8);
            if (call == st.lobby_call) {
                uint8_t res[16];
                bool failed = true;
                if (st.MDCallResult(st.pipe, call, res, sizeof res, CB_LOBBY_CREATED, &failed) && !failed && *(int32_t *)res == 1) {
                    memcpy(&st.lobby, res + 8, 8);
                    char sid[24];
                    snprintf(sid, sizeof sid, "%llu", (unsigned long long)st.me);
                    st.SetLobbyData(st.mm, st.lobby, "game", GTA2_STEAM_GAME);
                    st.SetLobbyData(st.mm, st.lobby, "ver", GTA2_VERSION);
                    st.SetLobbyData(st.mm, st.lobby, "host", sid);
                    st.SetLobbyData(st.mm, st.lobby, "name", st.lobby_name);
                    st.lobby_data[0] = 0;                     /* the rest follows from update_lobby() */
                    char conn[64];
                    snprintf(conn, sizeof conn, "+connect_lobby %llu", (unsigned long long)st.lobby);
                    st.SetRichPresence(st.friends, "connect", conn);
                    gl_log("steam: lobby %llu ready (%s)", (unsigned long long)st.lobby,
                           st.lobby_public ? "public: everyone with this mod version finds it" : "friends only");
                    if (!st.hosting) { st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; }
                } else gl_log("steam: creating the lobby failed");
            } else if (call == st.list_call) {           /* lobby browser: public games of this mod version */
                uint32_t count = 0;
                bool failed = true;
                st.list_call = 0;
                g_nlisted = 0;
                if (st.MDCallResult(st.pipe, call, &count, sizeof count, CB_LOBBY_MATCH_LIST, &failed) && !failed) {
                    static int last_count = -1;
                    if ((int)count != last_count) gl_log("steam: lobby list: %u public game(s) of version %s", (unsigned)(last_count = (int)count), GTA2_VERSION);
                    for (uint32_t i = 0; i < count && i < 50; i++) list_lobby(st.GetLobbyByIndex(st.mm, (int)i));
                } else gl_log("steam: lobby list request failed");
            }
        } else if (cb.id == CB_MSG_SESSION_REQUEST) {
            NetIdentity *id = (NetIdentity *)cb.param;
            bool ok = st.AcceptSession(st.nm, id);
            gl_log("steam: connection request from %s: %s", id->type == ID_STEAMID ? st.FriendName(st.friends, id->u.steamid) : "?",
                   ok ? "accepted" : "ACCEPT FAILED");
        } else if (cb.id == CB_MSG_SESSION_FAILED) {
            /* SteamNetworkingMessagesSessionFailed_t = SteamNetConnectionInfo_t: identity (136), user data, listen
             * socket, remote address (18, packed), pad, POP ids, state at 176, end reason at 180, debug text at 184 */
            NetIdentity *id = (NetIdentity *)cb.param;
            int p = id->type == ID_STEAMID ? peer_of(id->u.steamid, FALSE) : -1;
            int32_t state, reason;
            memcpy(&state, cb.param + 176, 4); memcpy(&reason, cb.param + 180, 4);
            char dbg[129]; memcpy(dbg, cb.param + 184, 128); dbg[128] = 0;
            gl_log("steam: connection to %s failed (state %d, reason %d: %s)", id->type == ID_STEAMID ? st.FriendName(st.friends, id->u.steamid) : "?",
                   state, reason, dbg);
            if (p >= 0) { st.peers[p - STEAM_PEER_BASE].used = FALSE; if (g_nlost < MAX_SPEERS) g_lost[g_nlost++] = p; }
        } else if (cb.id == CB_LOBBY_JOIN) {           /* accepted an invite in the Steam overlay */
            uint64_t f;
            memcpy(&f, cb.param + 8, 8);
            add_target(f, "invite from");
        } else if (cb.id == CB_RICH_JOIN) {            /* "Join game" in the Steam friends list */
            uint64_t f;
            memcpy(&f, cb.param, 8);
            add_target(f, "join request for");
        }
        st.MDFree(st.pipe);
    }
}

static DWORD WINAPI steam_thread(LPVOID unused)
{
    /* Sleep(1) lasts up to 15.6 ms with Windows' default timer: too slow for GTA2, which waits for every
     * player's packets each frame. 1 ms timer while this thread runs. */
    timeBeginPeriod(1);
    for (;;) {
        EnterCriticalSection(&st.lock);
        callbacks();
        DWORD now = GetTickCount();
        if (now - st.last_friends >= 2000) { st.last_friends = now; scan_friends(); }
        NetMessage *msgs[32];
        int n = st.ReceiveMessages(st.nm, 0, msgs, 32);
        int lost[MAX_SPEERS], nlost = g_nlost;
        memcpy(lost, g_lost, sizeof lost);
        g_nlost = 0;
        static struct { SesAdvert a; uint64_t host; } listed[MAX_LISTED];
        int nlisted = g_nlisted;                     /* a new lobby list: to the game list (session lock) */
        if (nlisted) memcpy(listed, g_listed, nlisted * sizeof *listed);
        g_nlisted = 0;
        LeaveCriticalSection(&st.lock);
        for (int i = 0; i < nlost; i++) net_on_peer_lost(lost[i]);
        for (int i = 0; i < nlisted; i++) ses_found_lobby(&listed[i].a, listed[i].host);
        static DWORD last_lobby;
        if (now - last_lobby >= 1000) { last_lobby = now; update_lobby(); }
        for (int i = 0; i < n; i++) {
            NetMessage *m = msgs[i];
            static int odd;
            if ((m->peer.type != ID_STEAMID || m->size <= 0) && odd++ < 10)
                gl_log("steam: message dropped (identity type %d, %d bytes)", m->peer.type, m->size);
            if (m->peer.type == ID_STEAMID && m->size > 0) {
                uint64_t sid = m->peer.u.steamid;
                EnterCriticalSection(&st.lock);
                int p = peer_of(sid, FALSE);
                if (p >= 0) st.peers[p - STEAM_PEER_BASE].last = now;
                LeaveCriticalSection(&st.lock);
                net_on_steam(sid, p, m->data, (DWORD)m->size);
            }
            st.Release(m);
        }
        /* a player we have not heard from for 30 s is gone (the lobby pings run all the time) */
        BOOL active = FALSE;                 /* a Steam player connected: check every millisecond */
        for (int i = 0; i < MAX_SPEERS; i++) {
            EnterCriticalSection(&st.lock);
            if (st.peers[i].used) active = TRUE;
            BOOL gone = st.peers[i].used && now - st.peers[i].last > 30000;
            if (gone) { gl_log("steam: %s timed out", st.FriendName(st.friends, st.peers[i].sid)); steam_close_peer(STEAM_PEER_BASE + i); }
            LeaveCriticalSection(&st.lock);
            if (gone) net_on_peer_lost(STEAM_PEER_BASE + i);
        }
        net_on_tick();
        Sleep(n || active ? 1 : 10);
    }
    return 0;
}

BOOL steam_start(void)
{
    if (pl_on()) return FALSE;
    if (st.tried) return st.ready;
    st.tried = TRUE;
    InitializeCriticalSection(&st.lock);
    /* Only the game itself uses Steam. GTA2 Manager stays open while the game runs; when it had Steam
     * networking too, there were two processes for one Steam account and a friend's connection could end
     * up in the Manager, which hosts nothing (2026-12-05: joins timed out). The Manager only needs
     * steam_present() for the protocol list, which does not start Steam. */
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return FALSE;
    if (!load_dll()) { gl_log("steam: no steam_api.dll"); return FALSE; }
#define SF(field, name) if (!(*(FARPROC *)&st.field = GetProcAddress(st.dll, name))) { gl_log("steam: %s missing", name); return FALSE; }
    SF(InitFlat, "SteamAPI_InitFlat") SF(GetHSteamPipe, "SteamAPI_GetHSteamPipe")
    SF(MDInit, "SteamAPI_ManualDispatch_Init") SF(MDRunFrame, "SteamAPI_ManualDispatch_RunFrame")
    SF(MDNext, "SteamAPI_ManualDispatch_GetNextCallback") SF(MDFree, "SteamAPI_ManualDispatch_FreeLastCallback")
    SF(MDCallResult, "SteamAPI_ManualDispatch_GetAPICallResult")
    SF(User, "SteamAPI_SteamUser_v023") SF(GetSteamID, "SteamAPI_ISteamUser_GetSteamID")
    SF(Friends, "SteamAPI_SteamFriends_v017") SF(PersonaName, "SteamAPI_ISteamFriends_GetPersonaName")
    SF(FriendCount, "SteamAPI_ISteamFriends_GetFriendCount") SF(FriendByIndex, "SteamAPI_ISteamFriends_GetFriendByIndex")
    SF(FriendGamePlayed, "SteamAPI_ISteamFriends_GetFriendGamePlayed") SF(FriendName, "SteamAPI_ISteamFriends_GetFriendPersonaName")
    SF(FriendRP, "SteamAPI_ISteamFriends_GetFriendRichPresence") SF(RequestFriendRP, "SteamAPI_ISteamFriends_RequestFriendRichPresence")
    SF(SetRichPresence, "SteamAPI_ISteamFriends_SetRichPresence") SF(ClearRichPresence, "SteamAPI_ISteamFriends_ClearRichPresence")
    SF(MM, "SteamAPI_SteamMatchmaking_v009") SF(CreateLobby, "SteamAPI_ISteamMatchmaking_CreateLobby")
    SF(LeaveLobby, "SteamAPI_ISteamMatchmaking_LeaveLobby") SF(SetLobbyData, "SteamAPI_ISteamMatchmaking_SetLobbyData")
    SF(SetLobbyJoinable, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable")
    SF(AddStringFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter")
    SF(AddDistanceFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter")
    SF(RequestLobbyList, "SteamAPI_ISteamMatchmaking_RequestLobbyList")
    SF(GetLobbyByIndex, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex") SF(GetLobbyData, "SteamAPI_ISteamMatchmaking_GetLobbyData")
    SF(NM, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002")
    SF(SendMessageToUser, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser")
    SF(ReceiveMessages, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel")
    SF(AcceptSession, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser")
    SF(CloseSession, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser")
    SF(Release, "SteamAPI_SteamNetworkingMessage_t_Release")
    SF(Utils, "SteamAPI_SteamUtils_v010") SF(GetAppID, "SteamAPI_ISteamUtils_GetAppID")
    SF(NU, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004") SF(InitRelay, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess")
#undef SF
    char appid[16], txt[MAX_PATH];
    snprintf(txt, sizeof txt, "%s\\steam_appid.txt", g_game_dir);
    if (!GetEnvironmentVariableA("SteamAppId", appid, sizeof appid) && GetFileAttributesA(txt) == INVALID_FILE_ATTRIBUTES)
        SetEnvironmentVariableA("SteamAppId", STEAM_APPID_DEFAULT);
    char err[1024] = "";
    int r = st.InitFlat(err);
    if (r != 0) { gl_log("steam: not available (%d: %s)", r, err); return FALSE; }
    st.MDInit();
    st.pipe = st.GetHSteamPipe();
    st.user = st.User(); st.friends = st.Friends(); st.mm = st.MM(); st.nm = st.NM(); st.utils = st.Utils();
    st.me = st.GetSteamID(st.user);
    st.appid = st.GetAppID(st.utils);
    /* Steam's networking reports why a connection fails (relay, NAT, timeouts) in our log */
    st.SessionInfo = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo");
    st.SetDebugOutput = (void *)GetProcAddress(st.dll, "SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction");
    if (st.SetDebugOutput) st.SetDebugOutput(st.NU(), 5 /* k_ESteamNetworkingSocketsDebugOutputType_Msg */, steamnet_debug);
    st.InitRelay(st.NU());
    st.ready = TRUE;
    scan_friends();
    st.thread = CreateThread(NULL, 0, steam_thread, NULL, 0, NULL);
    gl_log("steam: ready as %s, app %u", st.PersonaName(st.friends), st.appid);
    return TRUE;
}

/* the player's Steam name (UTF-8 converted to the ANSI code page by the caller), NULL without Steam */
const char *steam_name(void)
{
    return st.ready ? st.PersonaName(st.friends) : NULL;
}