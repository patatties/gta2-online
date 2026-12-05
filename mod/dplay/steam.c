/* Steam transport for the DirectPlay replacement (same design as the FIFA 98 project).
 *
 * steam_api.dll (Valve's 32-bit redistributable, flat API) is loaded at runtime with manual callback
 * dispatch. AppID 480 (Spacewar, Valve's test app) unless steam_appid.txt / SteamAppId say otherwise.
 * - hosting: a friends-only Steam lobby (key game=GTA2_STEAM_GAME) + rich presence, so friends see it
 * - finding games: "find games" goes to friends that are in a lobby of this app and to friends whose
 *   invite / "Join game" was accepted; hosts answer directly
 * - traffic: ISteamNetworkingMessages, reliable and ordered, through the Steam relay (no port forwarding)
 * Session frames are the same as on LAN (session.c); Steam players get connection numbers
 * STEAM_PEER_BASE.. so session.c treats them like LAN connections.
 */
#include "gta2online.h"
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

enum { CB_RICH_JOIN = 337, CB_LOBBY_JOIN = 333, CB_LOBBY_CREATED = 513, CB_CALL_DONE = 703,
       CB_MSG_SESSION_REQUEST = 1251, CB_MSG_SESSION_FAILED = 1252 };
#define ID_STEAMID 16                 /* k_ESteamNetworkingIdentityType_SteamID */
/* reliable (ordered on a channel), no Nagle delay (GTA2 waits for every player's packets each frame, so
 * each message must go out at once), auto-restart a broken session */
#define SEND_RELIABLE (8 | 1 | 32)

static struct {
    HMODULE dll; BOOL ready, tried; int32_t pipe; uint64_t me; uint32_t appid;
    void *user, *friends, *mm, *nm, *utils;
    uint64_t lobby, lobby_call; BOOL hosting; char lobby_name[64];
    uint64_t targets[MAX_TARGETS]; int ntargets;
    struct { uint64_t sid; DWORD last; BOOL used; } peers[MAX_SPEERS];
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

static void add_target(uint64_t sid, const char *why)
{
    if (!sid || sid == st.me) return;
    for (int i = 0; i < st.ntargets; i++) if (st.targets[i] == sid) return;
    if (st.ntargets == MAX_TARGETS) return;
    st.targets[st.ntargets++] = sid;
    gl_log("steam: %s %s", why, st.FriendName ? st.FriendName(st.friends, sid) : "?");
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
    return st.SendMessageToUser(st.nm, &id, data, len, SEND_RELIABLE, 0) == 1;   /* k_EResultOK */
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

/* "find games": to every friend that may host (and has accepted the session) */
void steam_query(const void *data, DWORD len)
{
    if (!st.ready) return;
    EnterCriticalSection(&st.lock);
    static DWORD logged;                 /* once per 10 s: the game asks every second */
    if (GetTickCount() - logged > 10000) {
        logged = GetTickCount();
        gl_log("steam: find games -> %d friend(s)%s", st.ntargets, st.ntargets ? "" : " (no friend of yours is hosting a GTA2 game, or Steam does not show it yet)");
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
        st.lobby_call = st.CreateLobby(st.mm, 1 /* friends only */, 6);
        st.SetRichPresence(st.friends, "status", "Hosting a GTA2 network game");
        st.SetRichPresence(st.friends, "gta2", "host");      /* found by friends even when Steam hides the lobby */
        gl_log("steam: hosting, creating a friends-only lobby");
    } else if (!on && st.hosting) {
        st.hosting = FALSE;
        if (st.lobby) { st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; }
        st.ClearRichPresence(st.friends);
        gl_log("steam: stopped hosting");
    }
    LeaveCriticalSection(&st.lock);
}

void steam_joinable(BOOL joinable)
{
    EnterCriticalSection(&st.lock);
    if (st.ready && st.lobby) st.SetLobbyJoinable(st.mm, st.lobby, joinable);
    LeaveCriticalSection(&st.lock);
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
                    char conn[64];
                    snprintf(conn, sizeof conn, "+connect_lobby %llu", (unsigned long long)st.lobby);
                    st.SetRichPresence(st.friends, "connect", conn);
                    gl_log("steam: lobby %llu ready (friends only)", (unsigned long long)st.lobby);
                    if (!st.hosting) { st.LeaveLobby(st.mm, st.lobby); st.lobby = 0; }
                } else gl_log("steam: creating the lobby failed");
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
        LeaveCriticalSection(&st.lock);
        for (int i = 0; i < nlost; i++) net_on_peer_lost(lost[i]);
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
