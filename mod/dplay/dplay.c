/* DirectPlay replacement: COM objects for IDirectPlay (1..4, ANSI and Unicode) and
 * IDirectPlayLobby (1..3). Every call is logged; what GTA2 needs is implemented step by step.
 *
 * Only two service providers exist: "LAN" and "Steam" (IPX, TCP/IP, modem and serial are gone).
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <objbase.h>
#include <dplay.h>
#include <dplobby.h>

/* ---------------------------------------------------------------- GUIDs */

/* our service providers */
const GUID GTA2_SP_LAN   = { 0x6A2B1C10, 0x4E7F, 0x4C1A, { 0x9D, 0x8E, 0x2B, 0x3A, 0x4C, 0x5D, 0x6E, 0x01 } };
const GUID GTA2_SP_STEAM = { 0x6A2B1C10, 0x4E7F, 0x4C1A, { 0x9D, 0x8E, 0x2B, 0x3A, 0x4C, 0x5D, 0x6E, 0x02 } };
const GUID GTA2_SP_STEAM_FRIENDS = { 0x6A2B1C10, 0x4E7F, 0x4C1A, { 0x9D, 0x8E, 0x2B, 0x3A, 0x4C, 0x5D, 0x6E, 0x03 } };

/* both Steam protocols find every game (public games and friends' games); they differ only in who can find
 * a game hosted with them */
BOOL dp_is_steam_sp(const GUID *sp)
{
    return IsEqualGUID(sp, &GTA2_SP_STEAM) || IsEqualGUID(sp, &GTA2_SP_STEAM_FRIENDS);
}

static const GUID IID_IUnknown_        = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IDirectPlay_     = { 0x5454E9A0, 0xDB65, 0x11CE, { 0x92, 0x1C, 0x00, 0xAA, 0x00, 0x6C, 0x49, 0x72 } };
static const GUID IID_IDirectPlay2_    = { 0x2B74F7C0, 0x9154, 0x11CF, { 0xA9, 0xCD, 0x00, 0xAA, 0x00, 0x68, 0x86, 0xE3 } };
static const GUID IID_IDirectPlay2A_   = { 0x9D460580, 0xA822, 0x11CF, { 0x96, 0x0C, 0x00, 0x80, 0xC7, 0x53, 0x4E, 0x82 } };
static const GUID IID_IDirectPlay3_    = { 0x133EFE40, 0x32DC, 0x11D0, { 0x9C, 0xFB, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
static const GUID IID_IDirectPlay3A_   = { 0x133EFE41, 0x32DC, 0x11D0, { 0x9C, 0xFB, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
static const GUID IID_IDirectPlay4_    = { 0x0AB1C530, 0x4745, 0x11D1, { 0xA7, 0xA1, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };
static const GUID IID_IDirectPlay4A_   = { 0x0AB1C531, 0x4745, 0x11D1, { 0xA7, 0xA1, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };
static const GUID IID_IDirectPlayLobby_   = { 0xAF465C71, 0x9588, 0x11CF, { 0xA0, 0x20, 0x00, 0xAA, 0x00, 0x61, 0x57, 0xAC } };
static const GUID IID_IDirectPlayLobbyA_  = { 0x26C66A70, 0xB367, 0x11CF, { 0xA0, 0x24, 0x00, 0xAA, 0x00, 0x61, 0x57, 0xAC } };
static const GUID IID_IDirectPlayLobby2_  = { 0x0194C220, 0xA303, 0x11D0, { 0x9C, 0x4F, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E } };
static const GUID IID_IDirectPlayLobby2A_ = { 0x1BB4AF80, 0xA303, 0x11D0, { 0x9C, 0x4F, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E } };
static const GUID IID_IDirectPlayLobby3_  = { 0x2DB72490, 0x652C, 0x11D1, { 0xA7, 0xA8, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };
static const GUID IID_IDirectPlayLobby3A_ = { 0x2DB72491, 0x652C, 0x11D1, { 0xA7, 0xA8, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC } };
static const GUID DPAID_TotalSize_       = { 0x1318F560, 0x912C, 0x11D0, { 0x9D, 0xAA, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB } };
static const GUID DPAID_ServiceProvider_ = { 0x07D916C0, 0xE0AF, 0x11CF, { 0x9C, 0x4E, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E } };

void guid_to_str(const GUID *g, char *out)
{
    sprintf(out, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3,
            g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}

static const char *iid_name(REFIID iid)
{
    static const struct { const GUID *g; const char *n; } names[] = {
        { &IID_IUnknown_, "IUnknown" }, { &IID_IDirectPlay_, "IDirectPlay" },
        { &IID_IDirectPlay2_, "IDirectPlay2" }, { &IID_IDirectPlay2A_, "IDirectPlay2A" },
        { &IID_IDirectPlay3_, "IDirectPlay3" }, { &IID_IDirectPlay3A_, "IDirectPlay3A" },
        { &IID_IDirectPlay4_, "IDirectPlay4" }, { &IID_IDirectPlay4A_, "IDirectPlay4A" },
        { &IID_IDirectPlayLobby_, "IDirectPlayLobby" }, { &IID_IDirectPlayLobbyA_, "IDirectPlayLobbyA" },
        { &IID_IDirectPlayLobby2_, "IDirectPlayLobby2" }, { &IID_IDirectPlayLobby2A_, "IDirectPlayLobby2A" },
        { &IID_IDirectPlayLobby3_, "IDirectPlayLobby3" }, { &IID_IDirectPlayLobby3A_, "IDirectPlayLobby3A" } };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (IsEqualGUID(iid, names[i].g)) return names[i].n;
    static char buf[48];
    guid_to_str(iid, buf);
    return buf;
}

/* ---------------------------------------------------------------- objects */

typedef struct DP DP;
typedef struct { const void *vtbl; DP *dp; BOOL unicode; } Iface;

enum { IF_DP1, IF_DP2, IF_DP2A, IF_DP3, IF_DP3A, IF_DP4, IF_DP4A, IF_COUNT };
enum { IF_LOB1, IF_LOB1A, IF_LOB2, IF_LOB2A, IF_LOB3, IF_LOB3A, IFL_COUNT };

struct DP {
    LONG ref;
    BOOL lobby;
    Iface ifaces[IF_COUNT];
    GUID sp;                /* service provider chosen by InitializeConnection */
    BOOL initialized;
    BOOL opened;            /* this object opened the session: closing it on the last Release */
};


static DP *dp_of(void *self) { return ((Iface *)self)->dp; }
static BOOL is_w(void *self) { return ((Iface *)self)->unicode; }

/* ---------------------------------------------------------------- IUnknown */

static HRESULT WINAPI QueryInterface_(void *self, REFIID iid, void **out)
{
    DP *dp = dp_of(self);
    int idx = -1;
    if (!dp->lobby) {
        if (IsEqualGUID(iid, &IID_IUnknown_) || IsEqualGUID(iid, &IID_IDirectPlay_)) idx = IF_DP1;
        else if (IsEqualGUID(iid, &IID_IDirectPlay2_)) idx = IF_DP2;
        else if (IsEqualGUID(iid, &IID_IDirectPlay2A_)) idx = IF_DP2A;
        else if (IsEqualGUID(iid, &IID_IDirectPlay3_)) idx = IF_DP3;
        else if (IsEqualGUID(iid, &IID_IDirectPlay3A_)) idx = IF_DP3A;
        else if (IsEqualGUID(iid, &IID_IDirectPlay4_)) idx = IF_DP4;
        else if (IsEqualGUID(iid, &IID_IDirectPlay4A_)) idx = IF_DP4A;
    } else {
        if (IsEqualGUID(iid, &IID_IUnknown_) || IsEqualGUID(iid, &IID_IDirectPlayLobby_)) idx = IF_LOB1;
        else if (IsEqualGUID(iid, &IID_IDirectPlayLobbyA_)) idx = IF_LOB1A;
        else if (IsEqualGUID(iid, &IID_IDirectPlayLobby2_)) idx = IF_LOB2;
        else if (IsEqualGUID(iid, &IID_IDirectPlayLobby2A_)) idx = IF_LOB2A;
        else if (IsEqualGUID(iid, &IID_IDirectPlayLobby3_)) idx = IF_LOB3;
        else if (IsEqualGUID(iid, &IID_IDirectPlayLobby3A_)) idx = IF_LOB3A;
    }
    gl_log("%s::QueryInterface(%s) -> %s", dp->lobby ? "Lobby" : "DP", iid_name(iid), idx < 0 ? "E_NOINTERFACE" : "ok");
    if (!out) return E_POINTER;
    if (idx < 0) { *out = NULL; return E_NOINTERFACE; }
    InterlockedIncrement(&dp->ref);
    *out = &dp->ifaces[idx];
    return S_OK;
}

HRESULT ses_Close(void);

static ULONG WINAPI AddRef_(void *self) { return InterlockedIncrement(&dp_of(self)->ref); }

static ULONG WINAPI Release_(void *self)
{
    DP *dp = dp_of(self);
    LONG r = InterlockedDecrement(&dp->ref);
    if (r == 0) {
        gl_log("%s released", dp->lobby ? "Lobby" : "DP");
        if (dp->opened) ses_Close();
        free(dp);
    }
    return r;
}

/* ---------------------------------------------------------------- stubs: logged, not implemented */

#define A0
#define A1 , DWORD a
#define A2 A1, DWORD b
#define A3 A2, DWORD c
#define A4 A3, DWORD d
#define A5 A4, DWORD e
#define A6 A5, DWORD f
#define A9 A6, DWORD g, DWORD h, DWORD i
#define L0 0
#define L1 a
#define L2 L1, b
#define L3 L2, c
#define L4 L3, d
#define L5 L4, e
#define L6 L5, f
#define L9 L6, g, h, i
static void log_stub(const char *name, BOOL w, int n, const DWORD *v)
{
    char buf[256];
    int k = snprintf(buf, sizeof buf, "%s%s(", name, w ? "" : " [A]");
    for (int i = 0; i < n && k < (int)sizeof buf - 12; i++) k += snprintf(buf + k, sizeof buf - k, "%s%lX", i ? ", " : "", v[i]);
    gl_log("%s) not implemented", buf);
}
#define STUB(pfx, name, n) \
    static HRESULT WINAPI pfx##_##name(void *self A##n) { \
        DWORD v[] = { L##n }; \
        log_stub(#pfx "::" #name, is_w(self), n, v); \
        return DPERR_UNSUPPORTED; }

/* IDirectPlay (version 1): only reached through DirectPlayCreate, apps move on to a newer interface */
STUB(DP1, AddPlayerToGroup, 2) STUB(DP1, Close, 0) STUB(DP1, CreatePlayer, 4) STUB(DP1, CreateGroup, 4)
STUB(DP1, DeletePlayerFromGroup, 2) STUB(DP1, DestroyPlayer, 1) STUB(DP1, DestroyGroup, 1) STUB(DP1, EnableNewPlayers, 1)
STUB(DP1, EnumGroupPlayers, 4) STUB(DP1, EnumGroups, 4) STUB(DP1, EnumPlayers, 4) STUB(DP1, EnumSessions, 5)
STUB(DP1, GetCaps, 1) STUB(DP1, GetMessageCount, 2) STUB(DP1, GetPlayerCaps, 2) STUB(DP1, GetPlayerName, 5)
STUB(DP1, Initialize, 1) STUB(DP1, Open, 1) STUB(DP1, Receive, 5) STUB(DP1, SaveSession, 1) STUB(DP1, Send, 5)
STUB(DP1, SetPlayerName, 3)

static const void *vt_dp1[] = { QueryInterface_, AddRef_, Release_,
    DP1_AddPlayerToGroup, DP1_Close, DP1_CreatePlayer, DP1_CreateGroup, DP1_DeletePlayerFromGroup, DP1_DestroyPlayer,
    DP1_DestroyGroup, DP1_EnableNewPlayers, DP1_EnumGroupPlayers, DP1_EnumGroups, DP1_EnumPlayers, DP1_EnumSessions,
    DP1_GetCaps, DP1_GetMessageCount, DP1_GetPlayerCaps, DP1_GetPlayerName, DP1_Initialize, DP1_Open, DP1_Receive,
    DP1_SaveSession, DP1_Send, DP1_SetPlayerName };

/* IDirectPlay2..4 */
/* not used by GTA2: logged when called */
STUB(DP, GetPlayerAddress, 3) STUB(DP, AddGroupToGroup, 2) STUB(DP, CreateGroupInGroup, 6)
STUB(DP, DeleteGroupFromGroup, 2) STUB(DP, EnumGroupsInGroup, 5) STUB(DP, GetGroupConnectionSettings, 4)
STUB(DP, SecureOpen, 4) STUB(DP, SetGroupConnectionSettings, 3) STUB(DP, StartSession, 2)
STUB(DP, GetPlayerAccount, 4) STUB(DP, GetGroupOwner, 2) STUB(DP, SetGroupOwner, 2) STUB(DP, GetMessageQueue, 5)
STUB(DP, CancelMessage, 2) STUB(DP, CancelPriority, 3)

/* ---------------------------------------------------------------- implemented methods (session.c) */

HRESULT ses_EnumSessions(BOOL w, DPSESSIONDESC2 *sd, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 cb, void *ctx, DWORD flags);
HRESULT ses_Open(BOOL w, DPSESSIONDESC2 *sd, DWORD flags);
HRESULT ses_Close(void);
HRESULT ses_CreatePlayer(BOOL w, DPID *out, const DPNAME *name, HANDLE ev, const void *data, DWORD size, DWORD flags);
HRESULT ses_CreateGroup(BOOL w, DPID *out, const DPNAME *name, const void *data, DWORD size, DWORD flags);
HRESULT ses_Destroy(DPID id, BOOL group);
HRESULT ses_GroupMember(DPID g, DPID p, BOOL add);
HRESULT ses_SetData(DPID id, BOOL group, const void *data, DWORD size, DWORD flags);
HRESULT ses_GetData(DPID id, BOOL group, void *data, DWORD *size, DWORD flags);
HRESULT ses_SetName(BOOL w, DPID id, BOOL group, const DPNAME *name);
HRESULT ses_GetName(BOOL w, DPID id, BOOL group, void *data, DWORD *size);
HRESULT ses_GetSessionDesc(BOOL w, void *data, DWORD *size);
HRESULT ses_SetSessionDesc(BOOL w, const DPSESSIONDESC2 *sd);
HRESULT ses_EnumEnts(BOOL w, BOOL groups, DPID ingroup, LPDPENUMPLAYERSCALLBACK2 cb, void *ctx, DWORD flags);
HRESULT ses_Send(DPID from, DPID to, DWORD flags, const void *data, DWORD size);
HRESULT ses_Chat(BOOL w, DPID from, DPID to, const DPCHAT *chat);
HRESULT ses_Receive(BOOL w, DPID *from, DPID *to, DWORD flags, void *data, DWORD *size);
HRESULT ses_GetMessageCount(DPID player, DWORD *count);
HRESULT ses_GetCaps(DPCAPS *caps, BOOL player_local);
HRESULT ses_GetFlags(DPID id, BOOL group, DWORD *flags);
BOOL ses_is_local(DPID id);

/* logs a call and its result (results other than DP_OK always; frequent calls only when they fail) */
#define LOGR(name, r, fmt, ...) do { if ((r) != DP_OK || !quiet_##name) gl_log("DP::" #name fmt " -> %lX", __VA_ARGS__, (DWORD)(r)); } while (0)
enum { quiet_Close = 0, quiet_CreatePlayer = 0, quiet_CreateGroup = 0, quiet_Destroy = 0, quiet_Open = 0, quiet_EnumSessions = 1,
       quiet_SetData = 0, quiet_GetData = 1, quiet_Name = 1, quiet_SessionDesc = 0, quiet_Enum = 1, quiet_Send = 1,
       quiet_Receive = 1, quiet_Count = 1, quiet_Caps = 1, quiet_Group = 0, quiet_Chat = 0, quiet_Flags = 1 };

static HRESULT WINAPI DP_Close(void *self)
{ HRESULT r = ses_Close(); LOGR(Close, r, "%s", ""); return r; }

static HRESULT WINAPI DP_CreatePlayer(void *self, LPDPID id, LPDPNAME name, HANDLE ev, LPVOID data, DWORD size, DWORD flags)
{ HRESULT r = ses_CreatePlayer(is_w(self), id, name, ev, data, size, flags); LOGR(CreatePlayer, r, " size %lu flags %lX", size, flags); return r; }

static HRESULT WINAPI DP_CreateGroup(void *self, LPDPID id, LPDPNAME name, LPVOID data, DWORD size, DWORD flags)
{ HRESULT r = ses_CreateGroup(is_w(self), id, name, data, size, flags); LOGR(CreateGroup, r, " size %lu flags %lX", size, flags); return r; }

static HRESULT WINAPI DP_DestroyPlayer(void *self, DPID id)
{ HRESULT r = ses_Destroy(id, FALSE); LOGR(Destroy, r, "Player %lX", id); return r; }

static HRESULT WINAPI DP_DestroyGroup(void *self, DPID id)
{ HRESULT r = ses_Destroy(id, TRUE); LOGR(Destroy, r, "Group %lX", id); return r; }

static HRESULT WINAPI DP_AddPlayerToGroup(void *self, DPID g, DPID p)
{ HRESULT r = ses_GroupMember(g, p, TRUE); LOGR(Group, r, " add %lX to %lX", p, g); return r; }

static HRESULT WINAPI DP_DeletePlayerFromGroup(void *self, DPID g, DPID p)
{ HRESULT r = ses_GroupMember(g, p, FALSE); LOGR(Group, r, " remove %lX from %lX", p, g); return r; }

static HRESULT WINAPI DP_EnumSessions(void *self, LPDPSESSIONDESC2 sd, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 cb, LPVOID ctx, DWORD flags)
{
    if (dp_of(self)->lobby || !dp_of(self)->initialized) return DPERR_UNINITIALIZED;
    HRESULT r = ses_EnumSessions(is_w(self), sd, timeout, cb, ctx, flags);
    LOGR(EnumSessions, r, " timeout %lu flags %lX", timeout, flags);
    return r;
}

static HRESULT WINAPI DP_Open(void *self, LPDPSESSIONDESC2 sd, DWORD flags)
{
    if (!dp_of(self)->initialized) return DPERR_UNINITIALIZED;
    HRESULT r = ses_Open(is_w(self), sd, flags);
    if (r == DP_OK) dp_of(self)->opened = TRUE;
    LOGR(Open, r, " flags %lX", flags);
    return r;
}

static HRESULT WINAPI DP_GetCaps(void *self, LPDPCAPS caps, DWORD flags)
{ HRESULT r = ses_GetCaps(caps, FALSE); LOGR(Caps, r, " flags %lX", flags); return r; }

static HRESULT WINAPI DP_GetPlayerCaps(void *self, DPID id, LPDPCAPS caps, DWORD flags)
{ HRESULT r = ses_GetCaps(caps, ses_is_local(id)); LOGR(Caps, r, " player %lX", id); return r; }

static HRESULT WINAPI DP_GetPlayerData(void *self, DPID id, LPVOID data, LPDWORD size, DWORD flags)
{ HRESULT r = ses_GetData(id, FALSE, data, size, flags); if (r != DPERR_BUFFERTOOSMALL) LOGR(GetData, r, "Player %lX", id); return r; }

static HRESULT WINAPI DP_GetGroupData(void *self, DPID id, LPVOID data, LPDWORD size, DWORD flags)
{ HRESULT r = ses_GetData(id, TRUE, data, size, flags); if (r != DPERR_BUFFERTOOSMALL) LOGR(GetData, r, "Group %lX", id); return r; }

static HRESULT WINAPI DP_SetPlayerData(void *self, DPID id, LPVOID data, DWORD size, DWORD flags)
{ HRESULT r = ses_SetData(id, FALSE, data, size, flags); LOGR(SetData, r, "Player %lX size %lu flags %lX", id, size, flags); return r; }

static HRESULT WINAPI DP_SetGroupData(void *self, DPID id, LPVOID data, DWORD size, DWORD flags)
{ HRESULT r = ses_SetData(id, TRUE, data, size, flags); LOGR(SetData, r, "Group %lX size %lu flags %lX", id, size, flags); return r; }

static HRESULT WINAPI DP_GetPlayerName(void *self, DPID id, LPVOID data, LPDWORD size)
{ HRESULT r = ses_GetName(is_w(self), id, FALSE, data, size); if (r != DPERR_BUFFERTOOSMALL) LOGR(Name, r, " get player %lX", id); return r; }

static HRESULT WINAPI DP_GetGroupName(void *self, DPID id, LPVOID data, LPDWORD size)
{ HRESULT r = ses_GetName(is_w(self), id, TRUE, data, size); if (r != DPERR_BUFFERTOOSMALL) LOGR(Name, r, " get group %lX", id); return r; }

static HRESULT WINAPI DP_SetPlayerName(void *self, DPID id, LPDPNAME name, DWORD flags)
{ HRESULT r = ses_SetName(is_w(self), id, FALSE, name); LOGR(Name, r, " set player %lX", id); return r; }

static HRESULT WINAPI DP_SetGroupName(void *self, DPID id, LPDPNAME name, DWORD flags)
{ HRESULT r = ses_SetName(is_w(self), id, TRUE, name); LOGR(Name, r, " set group %lX", id); return r; }

static HRESULT WINAPI DP_GetSessionDesc(void *self, LPVOID data, LPDWORD size)
{ HRESULT r = ses_GetSessionDesc(is_w(self), data, size); if (r != DPERR_BUFFERTOOSMALL) LOGR(SessionDesc, r, "%s", " get"); return r; }

static HRESULT WINAPI DP_SetSessionDesc(void *self, LPDPSESSIONDESC2 sd, DWORD flags)
{ HRESULT r = ses_SetSessionDesc(is_w(self), sd); LOGR(SessionDesc, r, " set flags %lX", flags); return r; }

static HRESULT WINAPI DP_EnumPlayers(void *self, LPGUID inst, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx, DWORD flags)
{ HRESULT r = ses_EnumEnts(is_w(self), FALSE, 0, cb, ctx, flags); LOGR(Enum, r, "Players flags %lX", flags); return r; }

static HRESULT WINAPI DP_EnumGroups(void *self, LPGUID inst, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx, DWORD flags)
{ HRESULT r = ses_EnumEnts(is_w(self), TRUE, 0, cb, ctx, flags); LOGR(Enum, r, "Groups flags %lX", flags); return r; }

static HRESULT WINAPI DP_EnumGroupPlayers(void *self, DPID g, LPGUID inst, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx, DWORD flags)
{ HRESULT r = ses_EnumEnts(is_w(self), FALSE, g, cb, ctx, flags); LOGR(Enum, r, "GroupPlayers %lX flags %lX", g, flags); return r; }

static HRESULT WINAPI DP_Send(void *self, DPID from, DPID to, DWORD flags, LPVOID data, DWORD size)
{ HRESULT r = ses_Send(from, to, flags, data, size); LOGR(Send, r, " %lX -> %lX size %lu", from, to, size); return r; }

static HRESULT WINAPI DP_SendEx(void *self, DPID from, DPID to, DWORD flags, LPVOID data, DWORD size, DWORD pri, DWORD timeout, LPVOID ctx, LPDWORD msgid)
{ if (msgid) *msgid = 0; HRESULT r = ses_Send(from, to, flags, data, size); LOGR(Send, r, "Ex %lX -> %lX size %lu", from, to, size); return r; }

static HRESULT WINAPI DP_Receive(void *self, LPDPID from, LPDPID to, DWORD flags, LPVOID data, LPDWORD size)
{ HRESULT r = ses_Receive(is_w(self), from, to, flags, data, size); if (r != DPERR_NOMESSAGES && r != DPERR_BUFFERTOOSMALL) LOGR(Receive, r, " flags %lX", flags); return r; }

static HRESULT WINAPI DP_GetMessageCount(void *self, DPID id, LPDWORD count)
{ HRESULT r = ses_GetMessageCount(id, count); LOGR(Count, r, " %lX", id); return r; }

static HRESULT WINAPI DP_SendChatMessage(void *self, DPID from, DPID to, DWORD flags, LPDPCHAT chat)
{ HRESULT r = ses_Chat(is_w(self), from, to, chat); LOGR(Chat, r, " %lX -> %lX", from, to); return r; }

static HRESULT WINAPI DP_GetPlayerFlags(void *self, DPID id, LPDWORD flags)
{ HRESULT r = ses_GetFlags(id, FALSE, flags); LOGR(Flags, r, " player %lX", id); return r; }

static HRESULT WINAPI DP_GetGroupFlags(void *self, DPID id, LPDWORD flags)
{ HRESULT r = ses_GetFlags(id, TRUE, flags); LOGR(Flags, r, " group %lX", id); return r; }

static HRESULT WINAPI DP_GetGroupParent(void *self, DPID id, LPDPID parent)
{ if (parent) *parent = 0; return DP_OK; }

static HRESULT WINAPI DP_Initialize(void *self, LPGUID g)
{ return DPERR_ALREADYINITIALIZED; }

/* ---------------------------------------------------------------- EnumConnections / InitializeConnection */

typedef struct { GUID type; DWORD size; } AddrChunk;

/* DirectPlay address of a service provider: [TotalSize][ServiceProvider] */
static DWORD make_sp_address(const GUID *sp, BYTE *out)
{
    BYTE *p = out;
    AddrChunk c = { DPAID_TotalSize_, 4 };
    DWORD total = 2 * sizeof(AddrChunk) + 4 + sizeof(GUID);
    memcpy(p, &c, sizeof c); p += sizeof c; memcpy(p, &total, 4); p += 4;
    c.type = DPAID_ServiceProvider_; c.size = sizeof(GUID);
    memcpy(p, &c, sizeof c); p += sizeof c; memcpy(p, sp, sizeof(GUID)); p += sizeof(GUID);
    return (DWORD)(p - out);
}

/* the service provider in an address, if any */
static BOOL address_sp(const void *addr, DWORD size, GUID *sp)
{
    const BYTE *p = addr, *end = p + size;
    while (p + sizeof(AddrChunk) <= end) {
        const AddrChunk *c = (const AddrChunk *)p;
        if (IsEqualGUID(&c->type, &DPAID_ServiceProvider_) && c->size == sizeof(GUID)) { memcpy(sp, c + 1, sizeof(GUID)); return TRUE; }
        p += sizeof(AddrChunk) + c->size;
    }
    return FALSE;
}

static HRESULT WINAPI DP_EnumConnections(void *self, LPCGUID app, LPDPENUMCONNECTIONSCALLBACK cb, LPVOID ctx, DWORD flags)
{
    gl_log("DP::EnumConnections flags %lX%s", flags, is_w(self) ? "" : " [A]");
    if (!cb) return DPERR_INVALIDPARAMS;
    if (flags && !(flags & DPCONNECTION_DIRECTPLAY)) return DP_OK;     /* lobby providers: none */
    /* GTA2 Manager's "Protocols Available": a game hosted with "Steam (everyone)" is in the public game list
     * of everyone with this mod version, one hosted with "Steam (friends only)" only Steam friends find */
    static const struct { const GUID *sp; const char *name; } sps[] = {
        { &GTA2_SP_LAN, "LAN" }, { &GTA2_SP_STEAM, "Steam (everyone)" }, { &GTA2_SP_STEAM_FRIENDS, "Steam (friends only)" } };
    /* Steam is always listed: when it cannot work right now the entry says why (the game still tries Steam when
     * it is chosen, so starting Steam afterwards is enough). It used to be left out, which looked like "no Steam". */
    const char *why = steam_unavailable_why();
    if (why) gl_log("DP::EnumConnections: Steam not available (%s), listed with the reason", why);
    for (size_t i = 0; i < sizeof sps / sizeof *sps; i++) {
        char text[96];
        if (dp_is_steam_sp(sps[i].sp) && why) snprintf(text, sizeof text, "%s - %s", sps[i].name, why);
        else snprintf(text, sizeof text, "%s", sps[i].name);
        BYTE addr[64];
        DWORD n = make_sp_address(sps[i].sp, addr);
        WCHAR wname[96];
        MultiByteToWideChar(CP_ACP, 0, text, -1, wname, 96);
        DPNAME name = { sizeof name, 0, { 0 }, { 0 } };
        if (is_w(self)) name.lpszShortName = wname; else name.lpszShortNameA = text;
        if (!cb(sps[i].sp, addr, n, &name, DPCONNECTION_DIRECTPLAY, ctx)) break;
    }
    return DP_OK;
}

static HRESULT WINAPI DP_InitializeConnection(void *self, LPVOID conn, DWORD flags)
{
    DP *dp = dp_of(self);
    GUID sp;
    char s[48] = "?";
    if (!conn) return DPERR_INVALIDPARAMS;
    if (dp->initialized) return DPERR_ALREADYINITIALIZED;
    /* the address size is not passed: it must start with a sane TotalSize chunk */
    const AddrChunk *c = conn;
    if (IsBadReadPtr(conn, sizeof *c + 4) || !IsEqualGUID(&c->type, &DPAID_TotalSize_) || c->size != 4) {
        gl_log("DP::InitializeConnection: not a DirectPlay address");
        return DPERR_INVALIDPARAMS;
    }
    DWORD size = *(const DWORD *)(c + 1);
    if (size < sizeof *c + 4 || size > 4096 || IsBadReadPtr(conn, size)) {
        gl_log("DP::InitializeConnection: bad address size %lu", size);
        return DPERR_INVALIDPARAMS;
    }
    if (!address_sp(conn, size, &sp)) { gl_log("DP::InitializeConnection: no service provider in address"); return DPERR_INVALIDPARAMS; }
    guid_to_str(&sp, s);
    if (!IsEqualGUID(&sp, &GTA2_SP_LAN) && !dp_is_steam_sp(&sp)) {
        gl_log("DP::InitializeConnection %s: not LAN/Steam -> unavailable", s);
        return DPERR_UNAVAILABLE;
    }
    dp->sp = sp;
    dp->initialized = TRUE;
    ses_set_steam(dp_is_steam_sp(&sp));
    steam_set_public(IsEqualGUID(&sp, &GTA2_SP_STEAM));
    if (dp_is_steam_sp(&sp) && !steam_start()) {      /* early: the player name comes from Steam */
        dp->initialized = FALSE;
        gl_log("DP::InitializeConnection Steam: Steam is not available");
        return DPERR_UNAVAILABLE;
    }
    gl_log("DP::InitializeConnection %s (%s) flags %lX", IsEqualGUID(&sp, &GTA2_SP_LAN) ? "LAN" : IsEqualGUID(&sp, &GTA2_SP_STEAM) ? "Steam (everyone)" : "Steam (friends only)", s, flags);
    return DP_OK;
}

static const void *vt_dp[] = { QueryInterface_, AddRef_, Release_,
    DP_AddPlayerToGroup, DP_Close, DP_CreateGroup, DP_CreatePlayer, DP_DeletePlayerFromGroup, DP_DestroyGroup,
    DP_DestroyPlayer, DP_EnumGroupPlayers, DP_EnumGroups, DP_EnumPlayers, DP_EnumSessions, DP_GetCaps,
    DP_GetGroupData, DP_GetGroupName, DP_GetMessageCount, DP_GetPlayerAddress, DP_GetPlayerCaps, DP_GetPlayerData,
    DP_GetPlayerName, DP_GetSessionDesc, DP_Initialize, DP_Open, DP_Receive, DP_Send, DP_SetGroupData,
    DP_SetGroupName, DP_SetPlayerData, DP_SetPlayerName, DP_SetSessionDesc,
    /* IDirectPlay3 */
    DP_AddGroupToGroup, DP_CreateGroupInGroup, DP_DeleteGroupFromGroup, DP_EnumConnections, DP_EnumGroupsInGroup,
    DP_GetGroupConnectionSettings, DP_InitializeConnection, DP_SecureOpen, DP_SendChatMessage,
    DP_SetGroupConnectionSettings, DP_StartSession, DP_GetGroupFlags, DP_GetGroupParent, DP_GetPlayerAccount,
    DP_GetPlayerFlags,
    /* IDirectPlay4 */
    DP_GetGroupOwner, DP_SetGroupOwner, DP_SendEx, DP_GetMessageQueue, DP_CancelMessage, DP_CancelPriority };

/* ---------------------------------------------------------------- IDirectPlayLobby */

STUB(LOB, Connect, 3) STUB(LOB, CreateAddress, 6) STUB(LOB, EnumAddress, 4) STUB(LOB, EnumAddressTypes, 4)
STUB(LOB, EnumLocalApplications, 3) STUB(LOB, ReceiveLobbyMessage, 5) STUB(LOB, RunApplication, 4)
STUB(LOB, SendLobbyMessage, 4) STUB(LOB, SetConnectionSettings, 3) STUB(LOB, SetLobbyMessageEvent, 3)
STUB(LOB, CreateCompoundAddress, 4) STUB(LOB, ConnectEx, 4) STUB(LOB, RegisterApplication, 2)
STUB(LOB, UnregisterApplication, 2) STUB(LOB, WaitForConnectionSettings, 1)

static HRESULT WINAPI LOB_GetConnectionSettings(void *self, DWORD app, LPVOID data, LPDWORD size)
{
    gl_log("Lobby::GetConnectionSettings -> not lobbied");
    return DPERR_NOTLOBBIED;   /* the game was not started by a lobby */
}

static const void *vt_lob[] = { QueryInterface_, AddRef_, Release_,
    LOB_Connect, LOB_CreateAddress, LOB_EnumAddress, LOB_EnumAddressTypes, LOB_EnumLocalApplications,
    LOB_GetConnectionSettings, LOB_ReceiveLobbyMessage, LOB_RunApplication, LOB_SendLobbyMessage,
    LOB_SetConnectionSettings, LOB_SetLobbyMessageEvent,
    /* Lobby2 */ LOB_CreateCompoundAddress,
    /* Lobby3 */ LOB_ConnectEx, LOB_RegisterApplication, LOB_UnregisterApplication, LOB_WaitForConnectionSettings };

/* ---------------------------------------------------------------- creation */

static DP *dp_new(BOOL lobby)
{
    DP *dp = calloc(1, sizeof *dp);
    dp->ref = 1;
    dp->lobby = lobby;
    if (!lobby) {
        static const BOOL w[IF_COUNT] = { TRUE, TRUE, FALSE, TRUE, FALSE, TRUE, FALSE };
        for (int i = 0; i < IF_COUNT; i++) dp->ifaces[i] = (Iface){ i == IF_DP1 ? (const void *)vt_dp1 : (const void *)vt_dp, dp, w[i] };
    } else {
        static const BOOL w[IFL_COUNT] = { TRUE, FALSE, TRUE, FALSE, TRUE, FALSE };
        for (int i = 0; i < IFL_COUNT; i++) dp->ifaces[i] = (Iface){ vt_lob, dp, w[i] };
    }
    return dp;
}

HRESULT dp_create(REFIID iid, void **out, BOOL lobby)
{
    DP *dp = dp_new(lobby);
    HRESULT r = QueryInterface_(&dp->ifaces[0], iid, out);
    Release_(&dp->ifaces[0]);
    return r;
}

HRESULT WINAPI DirectPlayCreate(LPGUID sp, LPDIRECTPLAY *out, IUnknown *outer)
{
    char s[48] = "NULL";
    if (sp) guid_to_str(sp, s);
    gl_log("DirectPlayCreate sp %s", s);
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!out) return DPERR_INVALIDPARAMS;
    DP *dp = dp_new(FALSE);
    *out = (LPDIRECTPLAY)&dp->ifaces[IF_DP1];
    return DP_OK;
}

static HRESULT lobby_create(void **out, IUnknown *outer, BOOL unicode)
{
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!out) return DPERR_INVALIDPARAMS;
    DP *dp = dp_new(TRUE);
    *out = &dp->ifaces[unicode ? IF_LOB1 : IF_LOB1A];
    return DP_OK;
}

HRESULT WINAPI DirectPlayLobbyCreateA(LPGUID sp, LPDIRECTPLAYLOBBYA *out, IUnknown *outer, void *data, DWORD size)
{
    gl_log("DirectPlayLobbyCreateA");
    return lobby_create((void **)out, outer, FALSE);
}

HRESULT WINAPI DirectPlayLobbyCreateW(LPGUID sp, LPDIRECTPLAYLOBBY *out, IUnknown *outer, void *data, DWORD size)
{
    gl_log("DirectPlayLobbyCreateW");
    return lobby_create((void **)out, outer, TRUE);
}

HRESULT WINAPI DirectPlayEnumerateA(LPDPENUMDPCALLBACKA cb, LPVOID ctx) { gl_log("DirectPlayEnumerateA (not implemented)"); return DPERR_UNSUPPORTED; }
HRESULT WINAPI DirectPlayEnumerateW(LPDPENUMDPCALLBACKW cb, LPVOID ctx) { gl_log("DirectPlayEnumerateW (not implemented)"); return DPERR_UNSUPPORTED; }
HRESULT WINAPI DirectPlayEnumerate(LPDPENUMDPCALLBACKA cb, LPVOID ctx) { return DirectPlayEnumerateA(cb, ctx); }
