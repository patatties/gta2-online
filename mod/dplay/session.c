/* DirectPlay session logic: sessions, players, groups, messages.
 *
 * Star topology: the host owns the session; every machine keeps a full copy of the players and
 * groups. A client sends everything to the host, the host applies it and passes it on to the other
 * clients. DPIDs are (machine << 16) | counter, machine 1 is the host, so every machine makes its
 * own IDs. The transport (net.c, later Steam) only moves frames between machines.
 */
#include "gta2online.h"
#include "partylan.h"
#include <winsock2.h>
#include <stdio.h>
#include <string.h>
#include <objbase.h>
#include <dplay.h>
#include <bcrypt.h>

#define MAGIC 0x31443247u   /* "G2D1" */
enum { M_QUERY = 1, M_INFO, M_JOIN, M_JOIN_OK, M_JOIN_FAIL, M_ADD, M_DEL, M_DATA, M_NAME, M_SESS, M_GADD, M_GDEL,
       M_APP, M_CHAT, M_BYE, M_HANDOVER, M_SLOT,     /* M_SLOT: dynamic player slots, see "dynamic slots" */
       M_RECS, M_PROGRESS,                           /* drop-in: batched recording feed; the joiner's catch-up frame */
       M_INPUT, M_PACE,                              /* host-paced lockstep: a client's input; the game's mode */
       M_GCHAT,                                      /* in-game chat line (chat.c), never part of a frame */
       M_PING, M_PONG, M_PINGS };                    /* ping: host -> client, its echo, the host's table (scoreboard) */

/* ---------------------------------------------------------------- state */

#define MAX_ENT 256
#define MAX_MEMBERS 64
typedef struct {
    DPID id;
    BOOL group, local;
    DWORD flags;
    WCHAR *shortn, *longn;
    BYTE *data; DWORD size;          /* shared ("remote") data */
    BYTE *ldata; DWORD lsize;        /* local data */
    HANDLE event;
    DPID parent;
    DPID members[MAX_MEMBERS]; int nmem;
} Ent;

typedef struct QMsg {
    DWORD sys;                        /* 0 = application message, else DPSYS_* */
    DPID from, to;
    BYTE *data; DWORD size;           /* app data, or entity data for sys messages */
    Ent snap;                         /* entity snapshot (names, ids) for sys messages */
    DPID a, b;                        /* group/player for add/delete, chat to */
    WCHAR *text;                      /* chat text / session name */
    DPSESSIONDESC2 desc;
    DWORD cur;
    struct QMsg *next;
} QMsg;

typedef struct {
    DPSESSIONDESC2 desc;              /* string pointers unused, see name */
    WCHAR name[64];
    BOOL haspass;
    DWORD ip; WORD port;              /* host address (LAN) */
    unsigned long long sid;           /* host Steam ID (Steam), 0 on LAN */
    DWORD seen;                       /* GetTickCount of the last answer */
    BOOL public_;                     /* Steam: found in the public lobby list (lobby browser) */
    BOOL started;                     /* the game runs (joinable through an open slot) */
    DWORD people; int open_slots;     /* players without free open slots; free open slots of a running game */
    WCHAR map[64];                    /* map in the host's lobby */
    WCHAR ver[24];                    /* host's mod version, "" = a version before the version check */
} Found;

static struct {
    CRITICAL_SECTION lock;
    BOOL net;                         /* LAN transport started */
    BOOL open, host;
    WORD machine, next_machine;
    DWORD counter;
    DPSESSIONDESC2 desc;
    WCHAR name[64], pass[64];
    int host_peer;                    /* client: connection to the host */
    WORD peer_machine[STEAM_PEER_BASE + 16];   /* host: machine of each connection, 0 = not joined */
    Ent *ent[MAX_ENT]; int nent;
    QMsg *qhead, *qtail; DWORD qcount;
    Found found[32]; int nfound;
    BOOL async; DWORD last_query; GUID query_app;
    HANDLE join_event; HRESULT join_result;
    WCHAR join_ver[24];               /* joiner: the host's version when it refused us for another version */
    WCHAR join_data[200];             /* joiner: the game files that differ from the host's when it refused us for them */
    WCHAR map[64], mode[32];          /* host: map and game type in GTA2's host dialog (lobby browser) */
} S;

static BOOL g_init;
void ses_init(void);
static void ensure_init(void) { ses_init(); }

/* called once when the DLL loads: the transport threads may call in before the game opens a session */
void ses_init(void)
{
    if (g_init) return;
    g_init = TRUE;
    InitializeCriticalSection(&S.lock);
    S.join_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    S.host_peer = -1;
}

/* ---------------------------------------------------------------- strings */

static WCHAR *wdup(const WCHAR *s) { if (!s) return NULL; size_t n = wcslen(s) + 1; WCHAR *d = malloc(n * 2); memcpy(d, s, n * 2); return d; }

/* a string from the application: WCHAR for Unicode interfaces, char for ANSI */
static WCHAR *app_str(const void *s, BOOL w)
{
    if (!s) return NULL;
    if (w) return wdup(s);
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
    WCHAR *d = malloc(n * 2);
    MultiByteToWideChar(CP_ACP, 0, s, -1, d, n);
    return d;
}

/* bytes a string takes in the output (with terminator), W or A */
static DWORD out_len(const WCHAR *s, BOOL w)
{
    if (!s) return 0;
    return w ? (DWORD)(wcslen(s) + 1) * 2 : (DWORD)WideCharToMultiByte(CP_ACP, 0, s, -1, NULL, 0, NULL, NULL);
}

/* writes a string at *p (advancing it), returns its address */
static void *out_str(const WCHAR *s, BOOL w, BYTE **p)
{
    if (!s) return NULL;
    void *at = *p;
    DWORD n = out_len(s, w);
    if (w) memcpy(*p, s, n); else WideCharToMultiByte(CP_ACP, 0, s, -1, (char *)*p, (int)n, NULL, NULL);
    *p += n;
    return at;
}

/* ---------------------------------------------------------------- entities */

static Ent *find_ent(DPID id)
{
    for (int i = 0; i < S.nent; i++) if (S.ent[i]->id == id) return S.ent[i];
    return NULL;
}

static void free_ent(Ent *e)
{
    free(e->shortn); free(e->longn); free(e->data); free(e->ldata);
    free(e);
}

static void remove_ent(DPID id)
{
    for (int i = 0; i < S.nent; i++)
        if (S.ent[i]->id == id) { free_ent(S.ent[i]); S.ent[i] = S.ent[--S.nent]; break; }
    for (int i = 0; i < S.nent; i++) {          /* and from every group */
        Ent *g = S.ent[i];
        for (int k = 0; k < g->nmem; k++) if (g->members[k] == id) { g->members[k] = g->members[--g->nmem]; k--; }
    }
}

static DWORD player_count(void)
{
    DWORD n = 0;
    for (int i = 0; i < S.nent; i++) if (!S.ent[i]->group) n++;
    return n;
}

static BOOL in_group(Ent *g, DPID id)
{
    for (int k = 0; k < g->nmem; k++) if (g->members[k] == id) return TRUE;
    return FALSE;
}

static void set_blob(BYTE **dst, DWORD *dsize, const void *src, DWORD size)
{
    free(*dst);
    *dst = size ? malloc(size) : NULL;
    if (size) memcpy(*dst, src, size);
    *dsize = size;
}

/* ---------------------------------------------------------------- wire format */

typedef struct { BYTE *p; DWORD n, cap; } WBuf;
static void w_raw(WBuf *b, const void *d, DWORD n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->p = realloc(b->p, b->cap); }
    memcpy(b->p + b->n, d, n); b->n += n;
}
static void w_u8(WBuf *b, BYTE v) { w_raw(b, &v, 1); }
static void w_u32(WBuf *b, DWORD v) { w_raw(b, &v, 4); }
static void w_guid(WBuf *b, const GUID *g) { w_raw(b, g, sizeof *g); }
static void w_wstr(WBuf *b, const WCHAR *s) { DWORD n = s ? (DWORD)wcslen(s) : 0; w_u32(b, n); w_raw(b, s, n * 2); }
static void w_blob(WBuf *b, const void *d, DWORD n) { w_u32(b, n); w_raw(b, d, n); }
static WBuf w_begin(BYTE type) { WBuf b = { 0 }; w_u32(&b, MAGIC); w_u8(&b, type); return b; }

typedef struct { const BYTE *p; DWORD n, at; BOOL bad; } RBuf;
static const BYTE *r_raw(RBuf *r, DWORD n) { if (r->at + n > r->n) { r->bad = TRUE; return NULL; } const BYTE *p = r->p + r->at; r->at += n; return p; }
static BYTE r_u8(RBuf *r) { const BYTE *p = r_raw(r, 1); return p ? *p : 0; }
static DWORD r_u32(RBuf *r) { const BYTE *p = r_raw(r, 4); return p ? *(const DWORD *)p : 0; }
static void r_guid(RBuf *r, GUID *g) { const BYTE *p = r_raw(r, sizeof *g); if (p) memcpy(g, p, sizeof *g); else memset(g, 0, sizeof *g); }
static WCHAR *r_wstr(RBuf *r)
{
    DWORD n = r_u32(r);
    if (n > 4096) { r->bad = TRUE; return NULL; }
    const BYTE *p = r_raw(r, n * 2);
    if (!p) return NULL;
    WCHAR *s = malloc((n + 1) * 2);
    memcpy(s, p, n * 2); s[n] = 0;
    return s;
}
static BYTE *r_blob(RBuf *r, DWORD *size)
{
    DWORD n = r_u32(r);
    const BYTE *p = r_raw(r, n);
    *size = p ? n : 0;
    if (!p || !n) return NULL;
    BYTE *d = malloc(n); memcpy(d, p, n);
    return d;
}

static void w_desc(WBuf *b, const DPSESSIONDESC2 *d, const WCHAR *name, BOOL haspass)
{
    w_guid(b, &d->guidInstance); w_guid(b, &d->guidApplication);
    w_u32(b, d->dwFlags); w_u32(b, d->dwMaxPlayers); w_u32(b, d->dwCurrentPlayers);
    w_u32(b, d->dwUser1); w_u32(b, d->dwUser2); w_u32(b, d->dwUser3); w_u32(b, d->dwUser4);
    w_wstr(b, name); w_u8(b, (BYTE)haspass);
}
static void r_desc(RBuf *r, DPSESSIONDESC2 *d, WCHAR *name, BOOL *haspass)
{
    memset(d, 0, sizeof *d);
    d->dwSize = sizeof *d;
    r_guid(r, &d->guidInstance); r_guid(r, &d->guidApplication);
    d->dwFlags = r_u32(r); d->dwMaxPlayers = r_u32(r); d->dwCurrentPlayers = r_u32(r);
    d->dwUser1 = r_u32(r); d->dwUser2 = r_u32(r); d->dwUser3 = r_u32(r); d->dwUser4 = r_u32(r);
    WCHAR *n = r_wstr(r);
    lstrcpynW(name, n ? n : L"", 64);
    free(n);
    BOOL hp = r_u8(r);
    if (haspass) *haspass = hp;
}

static void w_ent(WBuf *b, const Ent *e)
{
    w_u8(b, (BYTE)e->group); w_u32(b, e->id); w_u32(b, e->flags);
    w_wstr(b, e->shortn); w_wstr(b, e->longn); w_blob(b, e->data, e->size);
    w_u32(b, e->parent); w_u32(b, e->nmem);
    for (int k = 0; k < e->nmem; k++) w_u32(b, e->members[k]);
}
static Ent *r_ent(RBuf *r)
{
    Ent *e = calloc(1, sizeof *e);
    e->group = r_u8(r); e->id = r_u32(r); e->flags = r_u32(r);
    e->shortn = r_wstr(r); e->longn = r_wstr(r); e->data = r_blob(r, &e->size);
    e->parent = r_u32(r);
    DWORD n = r_u32(r);
    for (DWORD k = 0; k < n && !r->bad; k++) { DPID m = r_u32(r); if (e->nmem < MAX_MEMBERS) e->members[e->nmem++] = m; }
    if (r->bad) { free_ent(e); return NULL; }
    return e;
}

/* ---------------------------------------------------------------- message queue */

static void signal_locals(void)
{
    for (int i = 0; i < S.nent; i++) if (S.ent[i]->local && S.ent[i]->event) SetEvent(S.ent[i]->event);
}

static void queue(QMsg *m)
{
    m->next = NULL;
    if (S.qtail) S.qtail->next = m; else S.qhead = m;
    S.qtail = m;
    S.qcount++;
    signal_locals();
}

static QMsg *sysmsg(DWORD type) { QMsg *m = calloc(1, sizeof *m); m->sys = type; m->from = DPID_SYSMSG; return m; }

static void snap_ent(QMsg *m, const Ent *e)
{
    m->snap = *e;
    m->snap.shortn = wdup(e->shortn); m->snap.longn = wdup(e->longn);
    m->snap.data = NULL; m->snap.ldata = NULL;
    set_blob(&m->snap.data, &m->snap.size, e->data, e->size);
    set_blob(&m->snap.ldata, &m->snap.lsize, e->ldata, e->lsize);
}

static void free_msg(QMsg *m)
{
    free(m->data); free(m->snap.shortn); free(m->snap.longn); free(m->snap.data); free(m->snap.ldata); free(m->text);
    free(m);
}

static void clear_queue(void)
{
    while (S.qhead) { QMsg *m = S.qhead; S.qhead = m->next; free_msg(m); }
    S.qtail = NULL; S.qcount = 0;
}

/* delivers an application message to the local players it is meant for */
static void deliver_app(DPID from, DPID to, const BYTE *data, DWORD size)
{
    Ent *target = to ? find_ent(to) : NULL;
    for (int i = 0; i < S.nent; i++) {
        Ent *e = S.ent[i];
        if (!e->local || e->group || e->id == from) continue;
        if (to == DPID_ALLPLAYERS || e->id == to || (target && target->group && in_group(target, e->id))) {
            QMsg *m = calloc(1, sizeof *m);
            m->from = from; m->to = e->id;
            set_blob(&m->data, &m->size, data, size);
            queue(m);
        }
    }
}

/* ---------------------------------------------------------------- sending to other machines */

/* host: to every joined client except one; client: to the host */
/* drop-in (see "drop-in" below) */
#define NPEERS (STEAM_PEER_BASE + 16)
static BOOL g_started;                        /* host: the game runs (the host's player sent 08) */
static DWORD g_frame;                         /* frames so far: host and drop-in joiner count their own 09 ticks */
static BYTE g_catchup[NPEERS];                /* host: connection still being fed the recording (no live relay) */
static BYTE g_dropin_peer[NPEERS];            /* host: connection that took over an open slot */
static DWORD g_feed_at[NPEERS];               /* host: when the joiner's player joined the game group (feed a bit later) */
static BOOL g_dropin;                         /* client: joined a running game */
static DWORD g_join_frame, g_join_tick;      /* drop-in joiner: the host's frame when we joined, and when (catch-up progress) */
static DWORD g_handover;                      /* client: frame from which its own messages go out */
static void rec_add(DPID from, DPID to, const void *d, DWORD n);
static void rec_clear(void);
static DWORD g_host_heard;                    /* client: when the host last sent us anything */
static BOOL g_feed_seen, g_replay_gave_up;    /* drop-in joiner: the recording feed began; replay input given up */
static void dropin_pump(void);
static void dropin_joiner_tick(void);
static int dropin_free_slot(void);
static void dropin_take(int k, int peer);

static void send_out(const WBuf *b, int except_peer)
{
    if (!S.open) return;
    if (S.host) {
        for (int p = 0; p < NPEERS; p++) if (S.peer_machine[p] && !g_catchup[p] && p != except_peer) net_send(p, b->p, b->n);
    } else if (S.host_peer >= 0) net_send(S.host_peer, b->p, b->n);
}

static int g_nbots;                           /* open slots, see "open slots" below */
static DPID g_bot_group;                      /* host: the game group the bots join */
#define MAX_BOTS 5
#define BOT_MACHINE 0x100                     /* bot k is machine BOT_MACHINE + k, player id (machine << 16) | 1 */
static struct {
    DPID id; int index; BOOL said_buttons;
    int peer;                                 /* drop-in: connection that takes this place over, -1 = none */
    int cursor;                               /* drop-in: next recorded message to feed it */
    DWORD handover;                           /* drop-in: from this frame the joiner plays the place, 0 = not yet */
    DWORD last; BOOL has_last;                /* dynamic slots: last frame the bot ticked for this place */
    BOOL explicit_;                           /* dynamic slots: next bot frame is an explicit 01 with buttons 0 */
    BOOL joined;                              /* dynamic slots: the occupy event for the joiner went out */
    DWORD feed_start, feed_done, feed_bytes;  /* drop-in: feed began / first reached the live end; bytes sent */
    DWORD jframe, jtime; BOOL jseen;          /* drop-in: the joiner's last reported catch-up frame, when */
    DWORD feed_log; int refused;              /* drop-in: last progress line; batches the transport refused */
    BOOL ai;                                  /* bots: a computer player plays this place (see "bots" below) */
    DWORD ai_last;                            /* bots: the buttons of the place's last frame */
} g_bot[MAX_BOTS];
static int g_ai_want;                         /* bots: how many the host wants in this game */
static DWORD g_ai_next;                       /* bots: no bot takes a free place before this frame */
static void ai_on(int k);
static void ai_off(int k);
static void ai_balance(void);
static const WCHAR *ai_name(int index);
static void bots_add(DPID group);
static void bots_on_send(DPID from, DPID to, const BYTE *d, DWORD n);
/* dynamic slots (see "dynamic slots" below) */
static BOOL dyn_on(void);
static void dyn_start(void);
static void dyn_host_frame(void);
static void dyn_start(void);
static BOOL dyn_client_msg(int peer, const BYTE *data, DWORD len);
static BOOL dyn_peer_lost(int peer, WORD m);
static void dyn_watchdog(void);
static BOOL dyn_own_input(DPID from, DPID to, const BYTE *d, DWORD n);
static void dyn_reset(void);
static void bot_frame(int k, DWORD f);
static BYTE g_left_peer[NPEERS];              /* host: connection whose player left a running game (its place is a bot's) */
/* host-paced lockstep (see "host-paced lockstep" below) */
static BOOL g_pace;                           /* this game: the host makes every place's frame message */
static BOOL pace_wanted(void);
static void hp_reset(void);
static void hp_host_frame(void);
static void hp_on_input(int peer, DWORD frame, DWORD value, DWORD target);
static BOOL pace_keep_in(DPID to, const BYTE *d, DWORD n);
static DWORD hp_heard(int idx);
static void hp_forget(int idx);
static void pace_restore(void);

/* ---------------------------------------------------------------- ping (scoreboard.c)
 *
 * Beside the lockstep, never in a frame: once a second, while a game runs, the host sends every connection an
 * M_PING with its clock, the client echoes it at once (M_PONG) and the host keeps the round trip per connection
 * (smoothed). The host then sends everyone its table, player id -> ms (0: the host itself, -2: an open slot,
 * -1: not measured yet), so every machine shows every player's ping to the host. */
#define MAX_PINGS 24
static struct { DPID id; int ms; } g_ping[MAX_PINGS];
static int g_nping;
static int g_rtt[NPEERS];                     /* host: smoothed round trip per connection, ms + 1 (0 = none yet) */
static DWORD g_ping_at;

static void pings_read(RBuf *r)
{
    DWORD n = r_u32(r);
    if (n > MAX_PINGS) n = MAX_PINGS;
    int k = 0;
    for (DWORD i = 0; i < n && !r->bad; i++) {
        DPID id = r_u32(r); int ms = (int)r_u32(r);
        if (!r->bad) { g_ping[k].id = id; g_ping[k].ms = ms; k++; }
    }
    g_nping = k;
}

static void ping_pong(int peer, DWORD sent)
{
    DWORD rtt = GetTickCount() - sent;
    if (peer < 0 || peer >= NPEERS || rtt > 60000) return;
    g_rtt[peer] = g_rtt[peer] ? (int)(((DWORD)(g_rtt[peer] - 1) * 3 + rtt) / 4) + 1 : (int)rtt + 1;
}

static void ping_host_tick(void)              /* host, network thread, lock held */
{
    DWORD now = GetTickCount();
    if (now - g_ping_at < 1000) return;
    g_ping_at = now;
    WBuf b = w_begin(M_PING); w_u32(&b, now);
    for (int p = 0; p < NPEERS; p++) if (S.peer_machine[p]) net_send(p, b.p, b.n);
    free(b.p);
    int k = 0;
    for (int i = 0; i < S.nent && k < MAX_PINGS; i++) {
        Ent *e = S.ent[i];
        if (e->group) continue;
        WORD m = (WORD)(e->id >> 16);
        int ms = -1;
        if (m == S.machine) ms = 0;
        else {
            for (int p = 0; p < NPEERS; p++) if (S.peer_machine[p] == m && g_rtt[p]) { ms = g_rtt[p] - 1; break; }
            if (ms < 0 && m >= BOT_MACHINE && m < BOT_MACHINE + MAX_BOTS) ms = -2;
        }
        g_ping[k].id = e->id; g_ping[k].ms = ms; k++;
    }
    g_nping = k;
    b = w_begin(M_PINGS); w_u32(&b, (DWORD)k);
    for (int i = 0; i < k; i++) { w_u32(&b, g_ping[i].id); w_u32(&b, (DWORD)g_ping[i].ms); }
    send_out(&b, -1); free(b.p);
}

/* scoreboard.c: the ping of GTA2's player number idx in ms; 0 for the host, -2 an open slot, -1 unknown */
int ses_ping_of_index(int idx)
{
    int ms = -1;
    if (!g_init) return -1;
    EnterCriticalSection(&S.lock);
    for (int i = 0; i < g_nping; i++) if (slots_index_of(g_ping[i].id) == idx) { ms = g_ping[i].ms; break; }
    LeaveCriticalSection(&S.lock);
    return ms;
}

static void bcast_desc_update(void)
{
    if (!S.host) return;
    S.desc.dwCurrentPlayers = player_count();
}

/* ---------------------------------------------------------------- applying messages (from other machines) */

static void apply(BYTE type, RBuf *r, int from_peer)
{
    switch (type) {
    case M_ADD: {
        Ent *e = r_ent(r);
        if (!e) return;
        if (find_ent(e->id) || S.nent >= MAX_ENT) { free_ent(e); return; }
        S.ent[S.nent++] = e;
        bcast_desc_update();
        QMsg *m = sysmsg(DPSYS_CREATEPLAYERORGROUP);
        snap_ent(m, e);
        m->cur = player_count();
        queue(m);
        break;
    }
    case M_DEL: {
        DPID id = r_u32(r);
        Ent *e = find_ent(id);
        if (!e) return;
        QMsg *m = sysmsg(DPSYS_DESTROYPLAYERORGROUP);
        snap_ent(m, e);
        queue(m);
        remove_ent(id);
        bcast_desc_update();
        break;
    }
    case M_DATA: {
        DPID id = r_u32(r);
        DWORD size;
        BYTE *d = r_blob(r, &size);
        Ent *e = find_ent(id);
        if (e && !r->bad) {
            free(e->data); e->data = d; e->size = size;
            QMsg *m = sysmsg(DPSYS_SETPLAYERORGROUPDATA);
            snap_ent(m, e);
            queue(m);
        } else free(d);
        break;
    }
    case M_NAME: {
        DPID id = r_u32(r);
        WCHAR *s = r_wstr(r), *l = r_wstr(r);
        Ent *e = find_ent(id);
        if (e && !r->bad) {
            free(e->shortn); free(e->longn); e->shortn = s; e->longn = l;
            QMsg *m = sysmsg(DPSYS_SETPLAYERORGROUPNAME);
            snap_ent(m, e);
            queue(m);
        } else { free(s); free(l); }
        break;
    }
    case M_SESS: {
        WCHAR name[64];
        DPSESSIONDESC2 d;
        r_desc(r, &d, name, NULL);
        if (r->bad) return;
        S.desc = d;
        lstrcpynW(S.name, name, 64);
        QMsg *m = sysmsg(DPSYS_SETSESSIONDESC);
        m->desc = d; m->text = wdup(name);
        queue(m);
        break;
    }
    case M_GADD: case M_GDEL: {
        DPID g = r_u32(r), p = r_u32(r);
        Ent *ge = find_ent(g);
        if (!ge) return;
        if (type == M_GADD && !in_group(ge, p) && ge->nmem < MAX_MEMBERS) ge->members[ge->nmem++] = p;
        if (type == M_GDEL) for (int k = 0; k < ge->nmem; k++) if (ge->members[k] == p) { ge->members[k] = ge->members[--ge->nmem]; break; }
        QMsg *m = sysmsg(type == M_GADD ? DPSYS_ADDPLAYERTOGROUP : DPSYS_DELETEPLAYERFROMGROUP);
        m->a = g; m->b = p;
        queue(m);
        break;
    }
    case M_APP: {
        DPID from = r_u32(r), to = r_u32(r);
        DWORD size;
        BYTE *d = r_blob(r, &size);
        if (!r->bad && !dyn_own_input(from, to, d, size)) { rec_add(from, to, d, size); deliver_app(from, to, d, size); }
        free(d);
        break;
    }
    case M_SLOT: {                            /* dynamic slots: a place becomes empty/occupied at a tick */
        DWORD tick = r_u32(r);
        int idx = r_u8(r), occ = r_u8(r);
        if (!r->bad) slots_event(tick, idx, occ);
        break;
    }
    case M_RECS: {                            /* drop-in joiner: a batch of the recording (see dropin_pump) */
        DWORD n = r_u32(r);
        for (DWORD i = 0; i < n && !r->bad; i++) {
            if (r_u8(r) == 1) {               /* slot event */
                DWORD tick = r_u32(r);
                int idx = r_u8(r), occ = r_u8(r);
                if (!r->bad) slots_event(tick, idx, occ);
                continue;
            }
            DPID from = r_u32(r), to = r_u32(r);
            DWORD size = r_u32(r);
            const BYTE *d = r_raw(r, size);
            if (!r->bad && !dyn_own_input(from, to, d, size)) { rec_add(from, to, d, size); deliver_app(from, to, d, size); }
        }
        if (r->bad) gl_log("dropin: damaged recording batch");
        g_feed_seen = TRUE;
        break;
    }
    case M_CHAT: {
        DPID from = r_u32(r), to = r_u32(r);
        WCHAR *text = r_wstr(r);
        if (r->bad) { free(text); return; }
        Ent *target = to ? find_ent(to) : NULL;
        for (int i = 0; i < S.nent; i++) {
            Ent *e = S.ent[i];
            if (!e->local || e->group || e->id == from) continue;
            if (to == DPID_ALLPLAYERS || e->id == to || (target && target->group && in_group(target, e->id))) {
                QMsg *m = sysmsg(DPSYS_CHAT);
                m->a = from; m->b = to; m->to = e->id; m->text = wdup(text);
                queue(m);
            }
        }
        free(text);
        break;
    }
    case M_GCHAT: {                           /* in-game chat (chat.c): sender name, text */
        WCHAR *name = r_wstr(r), *text = r_wstr(r);
        if (!r->bad) chat_show(name ? name : L"?", text);   /* NULL would be a notice */
        free(name); free(text);
        break;
    }
    case M_PING: {                            /* client: the host's ping, echoed at once */
        DWORD t = r_u32(r);
        if (r->bad || S.host) break;
        WBuf b = w_begin(M_PONG); w_u32(&b, t);
        send_out(&b, -1); free(b.p);
        break;
    }
    case M_PINGS:                             /* client: the host's ping table */
        if (!S.host) pings_read(r);
        break;
    case M_PACE:                              /* client: the host's mode for this game */
        g_pace = r_u32(r) != 0;
        if (!r->bad) gl_log("pace: %s", g_pace ? "host-paced lockstep (the host makes every place's input, nobody waits for the slowest)" : "classic lockstep");
        break;
    case M_HANDOVER:                          /* drop-in joiner: from this frame our own messages go out */
        g_handover = r_u32(r);
        gl_log("dropin: recording received up to now, handover at frame %lu (we are at %lu)", g_handover, g_frame);
        break;
    }
    (void)from_peer;
}

/* ---------------------------------------------------------------- game password
 *
 * A host may protect its game with a password (GTA2 passes none: the "Password" field passui.c adds to the
 * "Network GTA2" dialog sets it). Password games are still listed, marked "(password)"; joining one asks for
 * the password (passui.c). The password never goes on the wire, into Steam lobby data or the log: a join
 * carries SHA-256("gta2-online password" | session instance GUID | password in UTF-16), and the host compares
 * it with its own. The check comes before any slot is taken, so a drop-in into a running game needs it too. */

static WCHAR g_host_pass[64];                  /* the password field when Create was pressed */
static HRESULT pass_join(const Found *f, const WCHAR *app_pw);

/* host dialog (passui.c): the password for the next game created here, "" = none */
void ses_set_host_password(const WCHAR *pw)
{
    ensure_init();
    EnterCriticalSection(&S.lock);
    lstrcpynW(g_host_pass, pw ? pw : L"", 64);
    LeaveCriticalSection(&S.lock);
}

static BOOL pass_hash(const GUID *inst, const WCHAR *pw, BYTE out[32])
{
    static const char tag[] = "gta2-online password";
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
    BOOL ok = FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return FALSE;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0) {
        ok = BCryptHashData(h, (PUCHAR)tag, sizeof tag - 1, 0) == 0 && BCryptHashData(h, (PUCHAR)inst, sizeof *inst, 0) == 0 &&
             BCryptHashData(h, (PUCHAR)pw, (ULONG)(wcslen(pw) * 2), 0) == 0 && BCryptFinishHash(h, out, 32, 0) == 0;
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* host (lock held), a JOIN's plain password field and the hash after it (got/n, NULL = none; older versions
 * sent the plain text only, a DirectPlay application could too). TRUE when the game has no password or it matches. */
static BOOL pass_join_ok(const BYTE *got, DWORD n, const WCHAR *plain)
{
    if (!S.pass[0]) return TRUE;
    BYTE want[32];
    BOOL ok = (plain && plain[0] && !wcscmp(plain, S.pass)) ||
              (got && n == 32 && pass_hash(&S.desc.guidInstance, S.pass, want) && !memcmp(got, want, 32));
    if (!ok) gl_log("session: join refused: wrong password");
    return ok;
}

/* game list: a password game's name gets "(password)" (fits the 32 characters a Steam entry shows of it) */
static void pass_mark(Found *f)
{
    if (!f->haspass) return;
    WCHAR n[64];
    _snwprintf(n, 64, L"%.21ls (password)", f->name);
    n[63] = 0;
    lstrcpynW(f->name, n, 64);
}

/* ---------------------------------------------------------------- mod version check
 *
 * Every machine in a game must run the same gta2-online version: an older or newer one ignores or misreads the
 * slot events and the drop-in protocol, and the lockstep game desyncs. The Steam lobby list only shows lobbies
 * with ver=<our version>; for LAN, friends' games over Steam and any other join:
 * - "find games" answers (M_INFO) end with VER_TAG + the host's version (older versions stop reading before it);
 *   the list marks a game of another version "Name (version 0.3.0)" ("(older version)": no version at all), and
 *   Join on it shows a message instead of joining;
 * - a JOIN ends with VER_TAG + the joiner's version; the host refuses another or a missing one (versions before
 *   this check) with DPERR_ACCESSDENIED (an old client returns it to GTA2 like any refusal), followed by
 *   VER_TAG + its own version so a new joiner can say which one. Checked before the password and any slot.
 * Same-version games carry the same messages as before plus these appended fields; nothing in the game changes.
 * Test mode only: GTA2_TEST_FAKEVERSION=<x> plays another version on the wire ("old": none, like a version
 * before this check); GTA2_TEST_NOLISTCHECK=1 joins a game listed as another version anyway (the host's check). */

#define VER_TAG 0x31524556u                    /* "VER1" */

static BOOL test_env(const char *name, char *val, DWORD cap)   /* test mode only: a set, non-empty variable */
{
    char t[4];
    DWORD n;
    return GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1' && (n = GetEnvironmentVariableA(name, val, cap)) && n < cap;
}

static const WCHAR *my_version(void)           /* "" = none (test: an old version) */
{
    static WCHAR v[24];
    static BOOL done;
    if (!done) {
        char fake[24];
        done = TRUE;
        lstrcpynW(v, GTA2_VERSION_W, 24);
        if (test_env("GTA2_TEST_FAKEVERSION", fake, sizeof fake)) {
            if (!strcmp(fake, "old")) v[0] = 0; else MultiByteToWideChar(CP_ACP, 0, fake, -1, v, 24);
            gl_log("session: test: playing gta2-online %ls on the wire (really %s)", v[0] ? v : L"before the version check", GTA2_VERSION);
        }
    }
    return v;
}

/* "1.2.3" numerically: <0 when a is older than b */
static int ver_cmp(const WCHAR *a, const WCHAR *b)
{
    for (int i = 0; i < 3; i++) {
        long x = wcstol(a, (WCHAR **)&a, 10), y = wcstol(b, (WCHAR **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return wcscmp(a, b);
}

/* the tagged version at the end of a message, into out ("" = none: a version before the check) */
static void ver_read(RBuf *r, WCHAR *out, int count)
{
    out[0] = 0;
    if (r->bad || r->at + 4 > r->n || r_u32(r) != VER_TAG) return;
    WCHAR *v = r_wstr(r);
    if (v && !r->bad) lstrcpynW(out, v, count);
    free(v);
}
static void ver_write(WBuf *b) { if (my_version()[0]) { w_u32(b, VER_TAG); w_wstr(b, my_version()); } }

static BOOL ver_other(const WCHAR *v) { return wcscmp(v, my_version()) != 0; }

/* game list: a game of another version is marked with it (fits the 32 characters a Steam entry shows of it) */
static void ver_mark(Found *f)
{
    if (!ver_other(f->ver)) return;
    WCHAR tail[40], n[64];
    if (f->ver[0]) _snwprintf(tail, 40, L" (version %.16ls)", f->ver); else lstrcpynW(tail, L" (older version)", 40);
    tail[39] = 0;
    int room = 32 - (int)wcslen(tail);
    _snwprintf(n, 64, L"%.*ls%ls", room < 8 ? 8 : room, f->name, tail);
    n[63] = 0;
    lstrcpynW(f->name, n, 64);
}

/* joiner: tells the player why a game of another version can't be joined ("" = one before the version check) */
static void ver_refuse_msg(const WCHAR *game, const WCHAR *host_ver)
{
    WCHAR text[400];
    const WCHAR *me = my_version()[0] ? my_version() : L"an older one";   /* "": test, playing a version before the check */
    int newer = host_ver[0] ? ver_cmp(host_ver, me) > 0 : 0;
    if (host_ver[0]) _snwprintf(text, 400, L"\"%.40ls\" runs gta2-online %ls, you have %ls. Everyone needs the same version.", game, host_ver, me);
    else _snwprintf(text, 400, L"\"%.40ls\" runs an older gta2-online, you have %ls. Everyone needs the same version.", game, me);
    text[399] = 0;
    size_t len = wcslen(text);
    if (newer && update_on())
        _snwprintf(text + len, 400 - len, L"\n\ngta2-online updates itself to the newest version the next time you start it.");
    else if (newer)
        _snwprintf(text + len, 400 - len, L"\n\nInstall gta2-online %ls to join this game.", host_ver);
    else
        _snwprintf(text + len, 400 - len, L"\n\nThe host needs to update gta2-online.");
    text[399] = 0;
    gl_log("session: join: '%ls' runs gta2-online %ls, we run %ls: not joining", game, host_ver[0] ? host_ver : L"(older, no version)", me);
    passui_notice(L"Other version", text);
}

/* ---------------------------------------------------------------- game file check (datacheck.c)
 *
 * The same map, style, script, car file and gta2.exe on every machine, or the lockstep game goes out of sync
 * (the 1999 CD and the free download differ in the Residential scripts). After the version (same version on both
 * sides from here on): a JOIN ends with DATA_TAG + the joiner's table (file id, CRC); the host refuses a joiner
 * who has a file of the same name with other contents with DPERR_ACCESSDENIED, followed by its version (the same)
 * and DATA_TAG + the names of the files that differ. Checked before the password and any slot: drop-in too. */

#define DATA_TAG 0x31544144u                   /* "DAT1" */

static void data_write(WBuf *b)
{
    const DataFile *f;
    int n = datacheck_table(&f);
    w_u32(b, DATA_TAG); w_u32(b, (DWORD)n);
    for (int i = 0; i < n; i++) { w_u32(b, f[i].id); w_u32(b, f[i].crc); }
}

/* host: the joiner's table against ours; the names of the files that differ into diff ("" = none), returns how many */
static int data_compare(RBuf *r, WCHAR *diff, int count)
{
    diff[0] = 0;
    if (r->bad || r->at + 8 > r->n || r_u32(r) != DATA_TAG) { gl_log("session: join without a game file table: not checked"); return 0; }
    DWORD n = r_u32(r);
    const DataFile *f;
    int mine = datacheck_table(&f), nd = 0;
    for (DWORD i = 0; i < n && !r->bad; i++) {
        DWORD id = r_u32(r), crc = r_u32(r);
        if (r->bad) break;
        for (int k = 0; k < mine; k++) {
            if (f[k].id != id || f[k].crc == crc) continue;
            int len = (int)wcslen(diff);
            if (nd < 6) _snwprintf(diff + len, count - len, L"%ls%hs", nd ? L", " : L"", f[k].name);
            else if (nd == 6) _snwprintf(diff + len, count - len, L", ...");
            diff[count - 1] = 0;
            nd++;
            gl_log("session: join: the joiner's %s is not ours (crc %08lX, ours %08lX)", f[k].name, (unsigned long)crc, (unsigned long)f[k].crc);
        }
    }
    return nd;
}

/* joiner: the host refused us for these game files */
static void data_refuse_msg(const WCHAR *game, const WCHAR *files)
{
    WCHAR text[700];
    _snwprintf(text, 700, L"Your GTA2 files are not the same as those of \"%.40ls\":\n%ls\n\n"
               L"Everyone in a game needs the same game files, or the game goes out of sync. The CD version and Rockstar's free "
               L"download differ in the Residential multiplayer scripts; a changed map, script or car file does this too.", game, files);
    text[699] = 0;
    gl_log("session: join: our game files differ from those of '%ls' (%ls): not joined", game, files);
    passui_notice(L"Different game files", text);
}

/* joiner: JOIN for game `inst` with password `pw` (only its hash goes out), our version and our game file table */
static void pass_join_msg(WBuf *b, const GUID *inst, const WCHAR *pw)
{
    BYTE hash[32];
    w_guid(b, inst);
    w_wstr(b, L"");                            /* plain field: always empty */
    if (pw && pw[0] && pass_hash(inst, pw, hash)) w_blob(b, hash, 32);
    else w_blob(b, NULL, 0);                   /* no hash: an empty one, so the version can follow */
    ver_write(b);
    if (my_version()[0]) data_write(b);        /* (test: a version before the version check sends neither) */
}

/* ---------------------------------------------------------------- transport callbacks (net thread) */

static BOOL g_steam;          /* transport of this process: Steam (TRUE) or LAN, set by InitializeConnection */
void ses_set_steam(BOOL steam) { g_steam = steam; }

/* "find games" to everyone who may host: LAN broadcast or Steam friends */
static char g_target[96];                /* netauto.c: list only this host's games ("lan:<ip or name>", "steam:<id>") */
static DWORD g_target_ip;
static unsigned long long g_target_sid;

static void disc_send(const void *data, DWORD len)
{
    if (pl_on()) { if (pl_target()) net_query_ip(pl_target(), data, len); return; }
    if (g_steam) { if (g_target_sid) steam_add_target(g_target_sid); steam_query(data, len); }
    else { net_broadcast(data, len); if (g_target_ip) net_query_ip(g_target_ip, data, len); }
}

/* GTA2 Manager > Online started this game to join one host: the game list shows only that host's games, and a
 * typed address (another network, a VPN) is asked directly. "" lists every game again. */
void ses_target_set(const char *t)
{
    ensure_init();
    DWORD ip = 0;
    unsigned long long sid = 0;
    if (t && !strncmp(t, "lan:", 4)) ip = net_resolve(t + 4);
    else if (t && !strncmp(t, "steam:", 6)) sid = _strtoui64(t + 6, NULL, 10);
    EnterCriticalSection(&S.lock);
    lstrcpynA(g_target, t && (ip || sid) ? t : "", sizeof g_target);
    g_target_ip = ip; g_target_sid = sid;
    LeaveCriticalSection(&S.lock);
    if (pl_on()) return;
    if (t && t[0] && !ip && !sid) gl_log("session: join target '%s' not understood or not found, all games listed", t);
    else if (t && t[0]) gl_log("session: game list shows only %s", t);
}

BOOL ses_target_active(void) { return g_target[0] != 0; }

static BOOL target_match(const Found *f)
{
    if (g_target_sid) return f->sid == g_target_sid;
    return !f->sid && f->ip == g_target_ip;
}

int ses_target_found(void)
{
    ensure_init();
    int n = 0;
    EnterCriticalSection(&S.lock);
    DWORD now = GetTickCount();
    for (int i = 0; i < S.nfound; i++)
        if (now - S.found[i].seen <= (S.found[i].public_ ? 9000u : 4000u) && target_match(&S.found[i])) n++;
    LeaveCriticalSection(&S.lock);
    return n;
}

/* a joined game goes to the top of GTA2 Manager's "recent" list (Online tab): Recent1..8 = "<target>|<name>" */
static void recent_add(const Found *f)
{
    char t[96], line[200], name[64];
    if (f->sid) snprintf(t, sizeof t, "steam:%llu", f->sid);
    else { struct in_addr a; a.s_addr = f->ip; snprintf(t, sizeof t, "lan:%s", inet_ntoa(a)); }
    if (!WideCharToMultiByte(CP_ACP, 0, f->name, -1, name, sizeof name, NULL, NULL)) name[0] = 0;
    for (char *c = name; *c; c++) if (*c == '|') *c = '/';
    char keep[8][200];
    int n = 0;
    snprintf(keep[n++], 200, "%s|%s", t, name);
    for (int i = 1; i <= 8 && n < 8; i++) {
        char key[16];
        snprintf(key, sizeof key, "Recent%d", i);
        portreg_get_own_str(key, line, sizeof line);
        size_t tl = strlen(t);
        if (!line[0] || (!strncmp(line, t, tl) && line[tl] == '|')) continue;
        lstrcpynA(keep[n++], line, 200);
    }
    for (int i = 0; i < 8; i++) {
        char key[16];
        snprintf(key, sizeof key, "Recent%d", i + 1);
        portreg_set_own_str(key, i < n ? keep[i] : "");
    }
}



/* host (lock held): the session as others see it, in "find games" answers and in the Steam lobby data */
static void advert_desc(DPSESSIONDESC2 *d)
{
    S.desc.dwCurrentPlayers = player_count();
    *d = S.desc;
    if (dropin_free_slot() >= 0) {            /* running game with an open slot: shown as joinable */
        d->dwFlags &= ~(DWORD)(DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED);
        if (d->dwMaxPlayers && d->dwCurrentPlayers >= d->dwMaxPlayers) d->dwCurrentPlayers = d->dwMaxPlayers - 1;
    }
}

static BOOL desc_joinable(const DPSESSIONDESC2 *d)
{
    return !(d->dwFlags & (DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED)) && !(d->dwMaxPlayers && d->dwCurrentPlayers >= d->dwMaxPlayers);
}

/* host (lock held): the hosted game for "find games" answers and the lobby data (lobby browser) */
static void fill_advert(SesAdvert *a, DPSESSIONDESC2 *d)
{
    memset(a, 0, sizeof *a);
    advert_desc(d);
    a->inst = d->guidInstance; a->app = d->guidApplication;
    a->flags = d->dwFlags; a->max = d->dwMaxPlayers; a->cur = d->dwCurrentPlayers;
    a->user[0] = d->dwUser1; a->user[1] = d->dwUser2; a->user[2] = d->dwUser3; a->user[3] = d->dwUser4;
    lstrcpynW(a->name, S.name, 64);
    a->haspass = S.pass[0] != 0;
    a->started = g_started;
    a->joinable = desc_joinable(d);
    int free_slots = 0;                       /* open slots nobody has taken over */
    for (int k = 0; k < g_nbots; k++) if (g_bot[k].peer < 0 && !g_bot[k].handover) free_slots++;
    a->people = player_count() - (DWORD)free_slots;
    a->open_slots = g_started && ses_dropin_on() ? free_slots : 0;
    lstrcpynW(a->map, S.map, 64); lstrcpynW(a->mode, S.mode, 32);
}

/* host, Steam thread: the hosted game for the lobby data (lobby browser), FALSE when nothing is hosted */
BOOL ses_advert(SesAdvert *a)
{
    ensure_init();
    memset(a, 0, sizeof *a);
    EnterCriticalSection(&S.lock);
    BOOL on = S.open && S.host;
    DPSESSIONDESC2 d;
    if (on) fill_advert(a, &d);
    LeaveCriticalSection(&S.lock);
    return on;
}

/* game list text of a Steam game: name, players, running, map (LAN games keep their plain name) */
static void list_text(const Found *f, WCHAR *out, int count)
{
    DWORD max = f->started ? f->people + f->open_slots : f->desc.dwMaxPlayers;
    WCHAR extra[96];
    _snwprintf(extra, 96, L"  %lu/%lu%ls%ls%ls", (unsigned long)f->people, (unsigned long)max, f->started ? L" running" : L"",
               f->map[0] ? L", " : L"", f->map);
    extra[95] = 0;
    _snwprintf(out, count, L"%.32ls%ls", f->name, extra);
    out[count - 1] = 0;
}

/* host lobby dialog: the chosen map and game type (shown in other players' game lists) */
void ses_set_details(const WCHAR *map, const WCHAR *mode)
{
    ensure_init();
    EnterCriticalSection(&S.lock);
    lstrcpynW(S.map, map ? map : L"", 64); lstrcpynW(S.mode, mode ? mode : L"", 32);
    LeaveCriticalSection(&S.lock);
}

/* joiner, Steam thread: a public game from the Steam lobby list. Listed straight from its lobby data; the
 * host's answer to our "find games" (it is a target now) refreshes it, and a join goes to host_sid as for a
 * friend's game. */
void ses_found_lobby(const SesAdvert *a, unsigned long long host_sid)
{
    ensure_init();
    EnterCriticalSection(&S.lock);
    static const GUID null_guid;
    BOOL ours = S.open && S.host && IsEqualGUID(&a->inst, &S.desc.guidInstance);
    BOOL app_ok = IsEqualGUID(&S.query_app, &null_guid) || IsEqualGUID(&a->app, &S.query_app);
    if (!ours && app_ok && host_sid) {
        int i;
        for (i = 0; i < S.nfound; i++) if (IsEqualGUID(&S.found[i].desc.guidInstance, &a->inst)) break;
        if (i == S.nfound && S.nfound < 32) { S.nfound++; memset(&S.found[i], 0, sizeof S.found[i]); }
        if (i < 32) {
            Found *f = &S.found[i];
            DPSESSIONDESC2 *d = &f->desc;
            memset(d, 0, sizeof *d);
            d->dwSize = sizeof *d;
            d->guidInstance = a->inst; d->guidApplication = a->app;
            d->dwFlags = a->flags; d->dwMaxPlayers = a->max; d->dwCurrentPlayers = a->cur;
            d->dwUser1 = a->user[0]; d->dwUser2 = a->user[1]; d->dwUser3 = a->user[2]; d->dwUser4 = a->user[3];
            lstrcpynW(f->name, a->name, 64);
            f->haspass = a->haspass;
            f->ip = 0; f->port = 0; f->sid = host_sid;
            f->public_ = TRUE; f->started = a->started;
            f->people = a->people; f->open_slots = a->open_slots;
            lstrcpynW(f->map, a->map, 64);
            lstrcpynW(f->ver, GTA2_VERSION_W, 24);   /* the lobby list has only lobbies with ver=<our version> */
            f->seen = GetTickCount();
        }
    }
    LeaveCriticalSection(&S.lock);
}

/* game discovery, LAN (from = UDP sender) or Steam (sid) */
static void discovery(const struct sockaddr_in *from, unsigned long long sid, BYTE type, RBuf *r)
{
    static DWORD logged_q, logged_i;            /* Steam discovery in the log, at most every 5 s per kind */
    BOOL log_q = !from && GetTickCount() - logged_q > 5000, log_i = !from && GetTickCount() - logged_i > 5000;
    if (type == M_QUERY && !(S.open && S.host)) {
        if (log_q) { logged_q = GetTickCount(); gl_log("steam: find-games question from a friend, but no game is hosted here"); }
    } else if (type == M_QUERY) {
        GUID app;
        r_guid(r, &app);
        static const GUID null_guid;
        if (r->bad || !(IsEqualGUID(&app, &null_guid) || IsEqualGUID(&app, &S.desc.guidApplication))) {
            if (log_q) { logged_q = GetTickCount(); gl_log("steam: find-games question ignored (%s)", r->bad ? "damaged" : "other application"); }
            return;
        }
        WBuf b = w_begin(M_INFO);
        w_u32(&b, from ? net_tcp_port() : 0);
        DPSESSIONDESC2 d;
        SesAdvert a;
        fill_advert(&a, &d);
        w_desc(&b, &d, S.name, S.pass[0] != 0);
        /* game list details (older versions stop reading before them) */
        w_u32(&b, a.people); w_u32(&b, (DWORD)a.open_slots); w_u8(&b, (BYTE)a.started); w_wstr(&b, a.map);
        ver_write(&b);                                 /* mod version check (older versions stop before it) */
        if (from) net_send_udp(from, b.p, b.n); else steam_send_to(sid, b.p, b.n);
        if (log_q) { logged_q = GetTickCount(); gl_log("steam: find-games question answered (%lu bytes)", (unsigned long)b.n); }
        free(b.p);
    } else if (type == M_INFO) {
        DWORD port = r_u32(r);
        if (pl_on() && (!from || !pl_target() || from->sin_addr.s_addr != pl_target() || port != PL_GAME_PORT)) return;
        Found f = { 0 };
        r_desc(r, &f.desc, f.name, &f.haspass);
        f.people = f.desc.dwCurrentPlayers;
        if (!r->bad && r->at < r->n) {            /* game list details */
            f.people = r_u32(r); f.open_slots = (int)r_u32(r); f.started = r_u8(r);
            WCHAR *map = r_wstr(r);
            lstrcpynW(f.map, map ? map : L"", 64);
            free(map);
            ver_read(r, f.ver, 24);
        }
        if (pl_on() && f.haspass) return;
        if (log_i) {
            logged_i = GetTickCount();
            gl_log("steam: game info received%s: flags %lX, players %lu/%lu%s", r->bad ? " (DAMAGED)" : "", (unsigned long)f.desc.dwFlags,
                   (unsigned long)f.desc.dwCurrentPlayers, (unsigned long)f.desc.dwMaxPlayers, f.haspass ? ", password" : "");
        }
        if (!r->bad && !(S.open && S.host && IsEqualGUID(&f.desc.guidInstance, &S.desc.guidInstance))) {
            if (from) { f.ip = from->sin_addr.s_addr; f.port = (WORD)port; } else f.sid = sid;
            f.seen = GetTickCount();
            int i;
            for (i = 0; i < S.nfound; i++) if (IsEqualGUID(&S.found[i].desc.guidInstance, &f.desc.guidInstance)) break;
            BOOL news = i == S.nfound || wcscmp(S.found[i].ver, f.ver);   /* first answer, or another version now */
            if (i == S.nfound && S.nfound < 32) S.nfound++;
            else if (i < S.nfound) f.public_ = S.found[i].public_;   /* still in the public list */
            if (i < 32) {
                S.found[i] = f;
                if (news && ver_other(f.ver))
                    gl_log("session: game '%ls' runs gta2-online %ls, we run %ls: listed as another version", f.name,
                           f.ver[0] ? f.ver : L"(older, no version)", my_version());
            }
        }
    }
}

void net_on_udp(const struct sockaddr_in *from, const BYTE *data, DWORD len)
{
    RBuf r = { data, len, 0, FALSE };
    if (r_u32(&r) != MAGIC) return;
    BYTE type = r_u8(&r);
    EnterCriticalSection(&S.lock);
    discovery(from, 0, type, &r);
    LeaveCriticalSection(&S.lock);
}

/* GTA2 Manager > Online: LAN games (and games at the given addresses), from its own small socket. Each call asks
 * again and lists what answered in the last 5 s. */
int ses_browse_lan(SesBrowse *out, int max, const DWORD *ips, int nips)
{
    ensure_init();
    EnterCriticalSection(&S.lock);
    WBuf b = w_begin(M_QUERY); w_guid(&b, &S.query_app);
    LeaveCriticalSection(&S.lock);
    net_browse_send(b.p, b.n, ips, nips);
    free(b.p);
    BYTE buf[2048];
    struct sockaddr_in from;
    int len;
    while ((len = net_browse_recv(&from, buf, sizeof buf)) > 0) {
        RBuf r = { buf, (DWORD)len, 0, FALSE };
        if (r_u32(&r) != MAGIC) continue;
        BYTE type = r_u8(&r);
        if (type != M_INFO) continue;
        EnterCriticalSection(&S.lock);
        discovery(&from, 0, type, &r);
        LeaveCriticalSection(&S.lock);
    }
    int n = 0;
    EnterCriticalSection(&S.lock);
    DWORD now = GetTickCount();
    for (int i = 0; i < S.nfound && n < max; i++) {
        const Found *f = &S.found[i];
        if (f->sid || now - f->seen > 5000) continue;
        SesBrowse *e = &out[n++];
        memset(e, 0, sizeof *e);
        struct in_addr a; a.s_addr = f->ip;
        snprintf(e->target, sizeof e->target, "lan:%s", inet_ntoa(a));
        lstrcpynW(e->name, f->name, 64); lstrcpynW(e->map, f->map, 64);
        e->started = f->started; e->haspass = f->haspass;
        e->people = f->people;
        e->max = f->started ? f->people + (DWORD)f->open_slots : f->desc.dwMaxPlayers;
        e->joinable = desc_joinable(&f->desc);
        e->other_ver = ver_other(f->ver);
    }
    LeaveCriticalSection(&S.lock);
    return n;
}

/* a Steam message: discovery, or a session frame from a Steam player (a new one only with JOIN) */
void net_on_steam(unsigned long long sid, int peer, const void *data, DWORD len)
{
    RBuf r = { data, len, 0, FALSE };
    if (r_u32(&r) != MAGIC) { gl_log("steam: message without our marker (%lu bytes), ignored", (unsigned long)len); return; }
    BYTE type = r_u8(&r);
    if (type == M_QUERY || type == M_INFO) {
        EnterCriticalSection(&S.lock);
        discovery(NULL, sid, type, &r);
        LeaveCriticalSection(&S.lock);
        return;
    }
    if (peer < 0) {
        if (type != M_JOIN) return;
        peer = steam_connect(sid);
        if (peer < 0) return;
    }
    net_on_tcp(peer, data, len);
}

void net_on_tcp(int peer, const BYTE *data, DWORD len)
{
    RBuf r = { data, len, 0, FALSE };
    if (r_u32(&r) != MAGIC) return;
    BYTE type = r_u8(&r);
    EnterCriticalSection(&S.lock);
    if (S.host) {
        if (type == M_JOIN) {
            /* a join on a connection that is still in the game: the game behind it was closed or crashed and
             * started again. A Steam connection is one per Steam account, so the new game gets the old one's
             * number: whatever the old game had (a place, a drop-in slot it was catching up in) is let go first.
             * 2026-12-06: a joiner crashed while catching up and was started again within 20 s; the host still
             * fed the dead one's slot on the same connection, handed both slots over and then waited for ever
             * for the input of the dead one's place (host frozen until the new game was closed). */
            BOOL stale = S.peer_machine[peer] != 0;
            for (int k = 0; k < g_nbots && !stale; k++) if (g_bot[k].peer == peer) stale = TRUE;
            if (stale && !g_left_peer[peer]) {
                gl_log("session: connection %d joins again while still in the game (machine %u): the old game left", peer, S.peer_machine[peer]);
                if (!S.peer_machine[peer])                 /* a drop-in slot without a machine: give it up */
                    for (int k = 0; k < g_nbots; k++) if (g_bot[k].peer == peer) { g_bot[k].peer = -1; g_bot[k].cursor = 0; g_bot[k].handover = 0; }
                net_on_peer_lost(peer);                    /* as if it went: its place becomes an open slot */
            }
            g_left_peer[peer] = 0;                     /* a new connection on this number */
            g_catchup[peer] = 0; g_dropin_peer[peer] = 0;
            GUID inst;
            r_guid(&r, &inst);
            WCHAR *pass = r_wstr(&r);
            DWORD hn = 0;
            BYTE *hash = !r.bad && r.at < r.n ? r_blob(&r, &hn) : NULL;   /* password hash (empty: none) */
            WCHAR jver[24];
            ver_read(&r, jver, 24);                    /* the joiner's mod version, "" = before the version check */
            WCHAR jdiff[200] = L"";                    /* the joiner's game files that are not ours */
            HRESULT fail = DP_OK;
            if (!S.open || !IsEqualGUID(&inst, &S.desc.guidInstance)) fail = DPERR_NOSESSIONS;
            else if (ver_other(jver)) {                /* checked before the password and any slot: drop-in too */
                fail = DPERR_ACCESSDENIED;
                gl_log("session: join refused: the joiner runs gta2-online %ls, this game %ls", jver[0] ? jver : L"(older, no version)", my_version());
            }
            else if (data_compare(&r, jdiff, 200)) {   /* other game files: the game would go out of sync */
                fail = DPERR_ACCESSDENIED;
                gl_log("session: join refused: the joiner's game files differ from ours (%ls)", jdiff);
            }
            else if (!pass_join_ok(hash, hn, pass)) fail = DPERR_INVALIDPASSWORD;   /* checked before any slot: drop-in too */
            else if (S.desc.dwFlags & (DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED)) fail = DPERR_NONEWPLAYERS;
            else if (S.desc.dwMaxPlayers && player_count() >= S.desc.dwMaxPlayers) fail = DPERR_NONEWPLAYERS;
            int slot = -1;
            if (fail == DPERR_NONEWPLAYERS && (slot = dropin_free_slot()) >= 0) fail = DP_OK;   /* running game, open slot */
            free(pass); free(hash);
            if (fail == DP_OK && slot >= 0) {
                dropin_take(slot, peer);
            } else if (fail) {
                WBuf b = w_begin(M_JOIN_FAIL); w_u32(&b, (DWORD)fail);
                if (fail == DPERR_ACCESSDENIED) ver_write(&b);   /* our version, for the joiner's message */
                if (fail == DPERR_ACCESSDENIED && jdiff[0]) { w_u32(&b, DATA_TAG); w_wstr(&b, jdiff); }   /* same version, other files */
                net_send(peer, b.p, b.n); free(b.p);
                gl_log("session: join refused (%lX)", (DWORD)fail);
            } else {
                WORD m = S.next_machine++;
                S.peer_machine[peer] = m;
                WBuf b = w_begin(M_JOIN_OK);
                w_u32(&b, m);
                S.desc.dwCurrentPlayers = player_count();
                w_desc(&b, &S.desc, S.name, S.pass[0] != 0);
                w_u32(&b, S.nent);
                for (int i = 0; i < S.nent; i++) w_ent(&b, S.ent[i]);
                net_send(peer, b.p, b.n); free(b.p);
                gl_log("session: machine %u joined (connection %d)", m, peer);
            }
        } else if (S.peer_machine[peer] || (!pl_on() && g_left_peer[peer])) {
            if (dyn_client_msg(peer, data, len)) {         /* dynamic slots: a leaver's messages, PlayerQuit/GiveUp */
                LeaveCriticalSection(&S.lock);
                return;
            }
            if (type == M_INPUT) {                          /* host-paced: a client's input for its next frames */
                DWORD f = r_u32(&r), v = r_u32(&r), target = r.at + 4 <= r.n ? r_u32(&r) : 0;   /* target: rollback.c clients */
                if (!r.bad) hp_on_input(peer, f, v, target);
                LeaveCriticalSection(&S.lock);
                return;
            }
            if (type == M_PONG) {                           /* a client's echo of our ping */
                DWORD t = r_u32(&r);
                if (!r.bad) ping_pong(peer, t);
                LeaveCriticalSection(&S.lock);
                return;
            }
            if (type == M_PROGRESS) {                       /* drop-in joiner: how far its catch-up is */
                DWORD f = r_u32(&r);
                for (int k = 0; k < g_nbots; k++)
                    if (g_bot[k].peer == peer && !r.bad) { g_bot[k].jframe = f; g_bot[k].jtime = GetTickCount(); g_bot[k].jseen = TRUE; }
                LeaveCriticalSection(&S.lock);
                return;
            }
            /* a drop-in joiner's player is the slot's placeholder already: its entity messages change nothing */
            if (g_dropin_peer[peer] && type == M_GADD && g_catchup[peer] == 2) {
                g_catchup[peer] = 1; g_feed_at[peer] = GetTickCount();
                gl_log("dropin: the joiner's player is in the game group, feeding the recording");
            }
            if (g_dropin_peer[peer] && type == M_ADD) {   /* the joiner's player: only its name is new */
                Ent *j = r_ent(&r), *slot = j ? find_ent(j->id) : NULL;
                if (slot && !slot->local && j->shortn) {
                    free(slot->shortn); free(slot->longn);
                    slot->shortn = wdup(j->shortn); slot->longn = wdup(j->longn ? j->longn : j->shortn);
                    QMsg *m = sysmsg(DPSYS_SETPLAYERORGROUPNAME); snap_ent(m, slot); queue(m);
                    WBuf b = w_begin(M_NAME); w_u32(&b, slot->id); w_wstr(&b, slot->shortn); w_wstr(&b, slot->longn);
                    send_out(&b, peer); free(b.p);
                    gl_log("dropin: open slot %lX is now '%ls'", slot->id, slot->shortn);
                }
                if (j) free_ent(j);
            }
            if (g_dropin_peer[peer] && (type == M_ADD || type == M_GADD || type == M_GDEL || type == M_DEL || type == M_DATA)) {
                LeaveCriticalSection(&S.lock);
                return;
            }
            apply(type, &r, peer);
            /* pass it on to the other clients */
            WBuf b = { (BYTE *)data, len, len };
            send_out(&b, peer);
        }
    } else if (peer == S.host_peer) {
        g_host_heard = GetTickCount();
        if (type == M_JOIN_OK) {
            S.machine = (WORD)r_u32(&r);
            r_desc(&r, &S.desc, S.name, NULL);
            DWORD n = r_u32(&r);
            for (DWORD i = 0; i < n && !r.bad; i++) {
                Ent *e = r_ent(&r);
                if (e && S.nent < MAX_ENT) S.ent[S.nent++] = e; else if (e) free_ent(e);
            }
            g_dropin = !r.bad && r.at + 4 <= r.n && r_u32(&r) == 1;          /* joined a running game */
            g_join_frame = g_dropin && r.at + 4 <= r.n ? r_u32(&r) : 0; g_join_tick = GetTickCount();
            g_frame = 0; g_handover = 0; g_feed_seen = FALSE; g_replay_gave_up = FALSE;
            if (g_dropin) { gl_log("dropin: joined a running game as machine %u at host frame %lu, catching up", S.machine, g_join_frame); catchup_begin(); }
            S.join_result = r.bad ? DPERR_GENERIC : DP_OK;
            SetEvent(S.join_event);
        } else if (type == M_JOIN_FAIL) {
            S.join_result = (HRESULT)r_u32(&r);
            ver_read(&r, S.join_ver, 24);             /* refused for another version: the host's */
            S.join_data[0] = 0;                       /* refused for other game files: which */
            if (!r.bad && r.at + 4 <= r.n && r_u32(&r) == DATA_TAG) {
                WCHAR *d = r_wstr(&r);
                if (d && !r.bad) lstrcpynW(S.join_data, d, 200);
                free(d);
            }
            SetEvent(S.join_event);
        } else apply(type, &r, peer);
    }
    LeaveCriticalSection(&S.lock);
}

void net_on_peer_lost(int peer)
{
    EnterCriticalSection(&S.lock);
    if (S.host && S.peer_machine[peer]) {
        WORD m = S.peer_machine[peer];
        S.peer_machine[peer] = 0;
        g_rtt[peer] = 0;
        gl_log("session: machine %u left", m);
        BOOL slot_back = FALSE;
        for (int k = 0; k < g_nbots; k++)              /* a drop-in joiner that left before playing: slot is open again */
            if (g_bot[k].peer == peer && (!g_bot[k].handover || g_frame < g_bot[k].handover)) {
                g_bot[k].peer = -1; g_bot[k].cursor = 0; g_bot[k].handover = 0; slot_back = TRUE;
                gl_log("dropin: joiner left while catching up, slot %d open again", k);
            }
        if (!slot_back && dyn_peer_lost(peer, m)) slot_back = TRUE;   /* running game: its place becomes an open slot */
        g_catchup[peer] = 0; g_dropin_peer[peer] = 0;
        for (int i = S.nent - 1; i >= 0 && !slot_back; i--) {   /* its players and groups go */
            Ent *e = S.ent[i];
            if ((e->id >> 16) != m) continue;
            WBuf b = w_begin(M_DEL); w_u32(&b, e->id);
            RBuf r = { b.p, b.n, 5, FALSE };
            apply(M_DEL, &r, -1);
            send_out(&b, -1);
            free(b.p);
        }
    } else if (!S.host && peer == S.host_peer && S.open) {
        S.host_peer = -1;
        gl_log("session: host lost");
        queue(sysmsg(DPSYS_SESSIONLOST));
        S.join_result = DPERR_CONNECTIONLOST;
        SetEvent(S.join_event);
    }
    LeaveCriticalSection(&S.lock);
}

void net_on_tick(void)
{
    EnterCriticalSection(&S.lock);
    if (S.host && S.open && g_started) { dropin_pump(); dyn_watchdog(); ping_host_tick(); }
    if (!S.host && S.open && g_dropin) dropin_joiner_tick();
    if (S.async && GetTickCount() - S.last_query > 1000) {
        S.last_query = GetTickCount();
        WBuf b = w_begin(M_QUERY); w_guid(&b, &S.query_app);
        disc_send(b.p, b.n); free(b.p);
    }
    LeaveCriticalSection(&S.lock);
}

/* ---------------------------------------------------------------- DirectPlay methods */

static BOOL start_net(void)
{
    datacheck_start();                        /* a network game is coming: hash the game files meanwhile */
    if (!S.net) S.net = g_steam ? steam_start() : net_lan_start();
    return S.net;
}

static void fill_desc_out(const DPSESSIONDESC2 *d, const WCHAR *name, BOOL w, DPSESSIONDESC2 *out, BYTE **strs)
{
    *out = *d;
    out->dwSize = sizeof *out;
    out->lpszSessionName = NULL; out->lpszPassword = NULL;
    void *s = out_str(name, w, strs);
    if (w) out->lpszSessionName = s; else out->lpszSessionNameA = s;
}

HRESULT ses_EnumSessions(BOOL w, DPSESSIONDESC2 *sd, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 cb, void *ctx, DWORD flags)
{
    ensure_init();
    if (flags & DPENUMSESSIONS_STOPASYNC) { EnterCriticalSection(&S.lock); S.async = FALSE; LeaveCriticalSection(&S.lock); return DP_OK; }
    if (!cb) return DPERR_INVALIDPARAMS;
    if (!start_net()) return DPERR_UNAVAILABLE;
    EnterCriticalSection(&S.lock);
    S.query_app = sd ? sd->guidApplication : (GUID){ 0 };
    BOOL first = !S.async;
    if (flags & DPENUMSESSIONS_ASYNC) S.async = TRUE;
    if (first || !(flags & DPENUMSESSIONS_ASYNC)) {
        S.last_query = GetTickCount();
        WBuf b = w_begin(M_QUERY); w_guid(&b, &S.query_app);
        disc_send(b.p, b.n); free(b.p);
    }
    LeaveCriticalSection(&S.lock);
    if (!(flags & DPENUMSESSIONS_ASYNC)) Sleep(timeout ? (timeout > 5000 ? 5000 : timeout) : 1000);

    for (;;) {
        Found list[32];
        int n = 0;
        EnterCriticalSection(&S.lock);
        DWORD now = GetTickCount();
        for (int i = 0; i < S.nfound; i++) {
            Found *f = &S.found[i];
            if (now - f->seen > (f->public_ ? 9000u : 4000u)) continue;   /* gone (the lobby list comes every 3 s) */
            if (g_target[0] && !target_match(f)) continue;               /* GTA2 Manager > Online: one host's games */
            if ((flags & DPENUMSESSIONS_AVAILABLE) || !(flags & DPENUMSESSIONS_ALL)) {
                if (f->desc.dwFlags & (DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED)) continue;
                if (f->desc.dwMaxPlayers && f->desc.dwCurrentPlayers >= f->desc.dwMaxPlayers) continue;
            }
            /* password games are listed too (GTA2 never asks for them): marked, the password is asked on Join;
             * games of another mod version are listed marked with it, Join says why it can't */
            list[n] = *f;
            if (ver_other(f->ver)) ver_mark(&list[n++]); else pass_mark(&list[n++]);
        }
        LeaveCriticalSection(&S.lock);
        for (int i = 0; i < n; i++) {
            BYTE strs[512], *p = strs;
            DPSESSIONDESC2 out;
            /* Steam games: players and map in the list, so a public game list says what each game is (LAN as
             * it always was). The session is found again by its instance GUID when joining, not by this text. */
            WCHAR shown[128];
            const Found *f = &list[i];
            if (f->sid) list_text(f, shown, 128); else lstrcpynW(shown, f->name, 128);
            fill_desc_out(&f->desc, shown, w, &out, &p);
            DWORD t = 0;
            if (!cb(&out, &t, 0, ctx)) return DP_OK;
        }
        DWORD t = timeout;
        if (!cb(NULL, &t, DPESC_TIMEDOUT, ctx) || (flags & DPENUMSESSIONS_ASYNC)) return DP_OK;
        Sleep(t ? (t > 5000 ? 5000 : t) : 1000);                       /* sync: the app wants to wait longer */
    }
}

HRESULT ses_Open(BOOL w, DPSESSIONDESC2 *sd, DWORD flags)
{
    ensure_init();
    if (!sd) return DPERR_INVALIDPARAMS;
    if (!start_net()) return DPERR_UNAVAILABLE;
    EnterCriticalSection(&S.lock);
    if (S.open) { LeaveCriticalSection(&S.lock); return DPERR_ALREADYINITIALIZED; }
    if (pl_on() && (!pl_ready() || (!!(flags & DPOPEN_CREATE) == !!pl_target()))) {
        LeaveCriticalSection(&S.lock); return DPERR_UNAVAILABLE;
    }
    S.async = FALSE;
    dyn_reset();                              /* dynamic slots: nothing from an earlier game */
    if (flags & DPOPEN_CREATE) {
        S.desc = *sd;
        S.desc.dwSize = sizeof S.desc;
        CoCreateGuid(&S.desc.guidInstance);
        WCHAR *n = app_str(w ? (void *)sd->lpszSessionName : (void *)sd->lpszSessionNameA, w);
        WCHAR *pw = app_str(w ? (void *)sd->lpszPassword : (void *)sd->lpszPasswordA, w);
        lstrcpynW(S.name, n ? n : L"", 64); lstrcpynW(S.pass, pw && pw[0] ? pw : g_host_pass, 64);   /* GTA2 passes none: the dialog field */
        if (pl_on()) SecureZeroMemory(S.pass, sizeof S.pass);
        free(n); free(pw);
        S.desc.lpszSessionName = NULL; S.desc.lpszPassword = NULL;
        S.host = TRUE; S.open = TRUE; S.machine = 1; S.next_machine = 2; S.counter = 0;
        if (g_steam) steam_host(TRUE, S.name);
        memset(S.peer_machine, 0, sizeof S.peer_machine);
        gl_log("session: hosting '%ls'%s, max %lu players, flags %lX, user %lX %lX %lX %lX", S.name, S.pass[0] ? " with a password" : "", S.desc.dwMaxPlayers,
               S.desc.dwFlags, S.desc.dwUser1, S.desc.dwUser2, S.desc.dwUser3, S.desc.dwUser4);
        LeaveCriticalSection(&S.lock);
        return DP_OK;
    }
    /* join a session found by EnumSessions */
    Found f;
    int i;
    for (i = 0; i < S.nfound; i++) if (IsEqualGUID(&S.found[i].desc.guidInstance, &sd->guidInstance)) break;
    if (i == S.nfound) { LeaveCriticalSection(&S.lock); gl_log("session: join: unknown session"); return DPERR_NOSESSIONS; }
    f = S.found[i];
    LeaveCriticalSection(&S.lock);
    if (pl_on() && (f.sid || f.ip != pl_target() || f.port != PL_GAME_PORT || GetTickCount() - f.seen > 4000))
        return DPERR_NOSESSIONS;
    char nc[4];
    if (ver_other(f.ver) && !test_env("GTA2_TEST_NOLISTCHECK", nc, sizeof nc)) {   /* another mod version: never joined (lockstep would desync) */
        ver_refuse_msg(f.name, f.ver);
        return DPERR_USERCANCEL;              /* GTA2 stays on its game list */
    }
    WCHAR *pw = app_str(w ? (void *)sd->lpszPassword : (void *)sd->lpszPasswordA, w);
    HRESULT r = pass_join(&f, pw);
    free(pw);
    return r;
}

/* joiner: one JOIN to the host of f, with password pw (NULL/"" = none) */
static HRESULT join_once(const Found *f, const WCHAR *pw, WCHAR host_ver[24], WCHAR host_data[200])
{
    int peer = f->sid ? steam_connect(f->sid) : net_connect(f->ip, f->port);
    if (peer < 0) return DPERR_NOCONNECTION;
    EnterCriticalSection(&S.lock);
    S.host = FALSE; S.host_peer = peer; S.open = TRUE;
    ResetEvent(S.join_event);
    S.join_result = DPERR_TIMEOUT;
    S.join_ver[0] = 0; S.join_data[0] = 0;
    WBuf b = w_begin(M_JOIN); pass_join_msg(&b, &f->desc.guidInstance, pw);
    net_send(peer, b.p, b.n); free(b.p);
    LeaveCriticalSection(&S.lock);
    WaitForSingleObject(S.join_event, 8000);
    EnterCriticalSection(&S.lock);
    HRESULT r = S.join_result;
    lstrcpynW(host_ver, r == DPERR_ACCESSDENIED ? S.join_ver : L"", 24);
    lstrcpynW(host_data, r == DPERR_ACCESSDENIED ? S.join_data : L"", 200);
    if (r != DP_OK) { S.open = FALSE; net_close_peer(peer); S.host_peer = -1; }
    else gl_log("session: joined '%ls' as machine %u, %d players/groups", S.name, S.machine, S.nent);
    LeaveCriticalSection(&S.lock);
    if (r == DP_OK && !pl_on()) recent_add(f);
    return r;
}

/* joiner: join f; a password game asks for its password (passui.c) until it is right or the player cancels */
static HRESULT pass_join(const Found *f, const WCHAR *app_pw)
{
    WCHAR pw[64];
    lstrcpynW(pw, app_pw ? app_pw : L"", 64);
    BOOL need = f->haspass, wrong = FALSE;     /* need: the host wants a password (the list may not have known) */
    for (;;) {
        if (need && (!pw[0] || wrong) && !passui_ask(f->name, wrong, pw, 64)) {
            gl_log("session: join: password asked, cancelled");
            SecureZeroMemory(pw, sizeof pw);
            return DPERR_USERCANCEL;
        }
        WCHAR host_ver[24], host_data[200];
        HRESULT r = join_once(f, pw, host_ver, host_data);
        if (r == DPERR_ACCESSDENIED && host_data[0]) {  /* same version, but our game files are not the host's */
            SecureZeroMemory(pw, sizeof pw);
            data_refuse_msg(f->name, host_data);
            return DPERR_USERCANCEL;
        }
        if (r == DPERR_ACCESSDENIED && host_ver[0]) {   /* the host runs another version (the list did not know) */
            SecureZeroMemory(pw, sizeof pw);
            ver_refuse_msg(f->name, host_ver);
            return DPERR_USERCANCEL;
        }
        if (r != DPERR_INVALIDPASSWORD) { SecureZeroMemory(pw, sizeof pw); return r; }
        gl_log("session: join: wrong password");
        wrong = need && pw[0];
        need = TRUE;
    }
}

HRESULT ses_Close(void)
{
    ensure_init();
    EnterCriticalSection(&S.lock);
    BOOL end_party = S.open && pl_on();
    if (S.open) {
        WBuf b = w_begin(M_BYE); send_out(&b, -1); free(b.p);
        net_close_peers();
        gl_log("session: closed");
        if (g_steam) steam_host(FALSE, NULL);
    }
    S.open = FALSE; S.host = FALSE; S.host_peer = -1; S.async = FALSE; g_nbots = 0; g_bot_group = 0;
    S.map[0] = 0; S.mode[0] = 0; SecureZeroMemory(S.pass, sizeof S.pass);
    pace_restore();
    g_started = FALSE; g_frame = 0; g_dropin = FALSE; g_handover = 0; rec_clear(); dyn_reset();
    catchup_end();
    inputgate_block(FALSE);
    memset(g_catchup, 0, sizeof g_catchup); memset(g_dropin_peer, 0, sizeof g_dropin_peer);
    while (S.nent) free_ent(S.ent[--S.nent]);
    clear_queue();
    if (end_party) { S.nfound = 0; S.net = FALSE; }
    LeaveCriticalSection(&S.lock);
    if (end_party) net_stop(); /* join receiver outside the session lock */
    return DP_OK;
}

static HRESULT create_ent(BOOL w, BOOL group, DPID *out, const DPNAME *name, HANDLE ev, const void *data, DWORD size, DWORD flags, DPID parent)
{
    ensure_init();
    if (!out) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    if (!S.open) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDOBJECT; }
    if (S.nent >= MAX_ENT) { LeaveCriticalSection(&S.lock); return DPERR_CANTCREATEPLAYER; }
    DPID id = ((DPID)S.machine << 16) | ++S.counter;
    Ent *e = find_ent(id);
    BOOL placeholder = e && !e->local && !e->group;  /* drop-in: our player takes over the open slot's entry */
    if (placeholder) { free(e->shortn); free(e->longn); e->shortn = e->longn = NULL; }
    else e = calloc(1, sizeof *e);
    e->id = id;
    e->group = group; e->local = TRUE; e->flags = flags; e->event = ev; e->parent = parent;
    if (name) {
        e->shortn = app_str(w ? (void *)name->lpszShortName : (void *)name->lpszShortNameA, w);
        e->longn = app_str(w ? (void *)name->lpszLongName : (void *)name->lpszLongNameA, w);
    }
    set_blob(&e->data, &e->size, data, size);
    if (!placeholder) S.ent[S.nent++] = e;
    bcast_desc_update();
    WBuf b = w_begin(M_ADD); w_ent(&b, e); send_out(&b, -1); free(b.p);
    *out = e->id;
    gl_log("session: %s %lX '%ls' created", group ? "group" : "player", e->id, e->shortn ? e->shortn : L"");
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_CreatePlayer(BOOL w, DPID *out, const DPNAME *name, HANDLE ev, const void *data, DWORD size, DWORD flags)
{ return create_ent(w, FALSE, out, name, ev, data, size, flags, 0); }

HRESULT ses_CreateGroup(BOOL w, DPID *out, const DPNAME *name, const void *data, DWORD size, DWORD flags)
{ return create_ent(w, TRUE, out, name, NULL, data, size, flags, 0); }

HRESULT ses_Destroy(DPID id, BOOL group)
{
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    remove_ent(id);
    bcast_desc_update();
    WBuf b = w_begin(M_DEL); w_u32(&b, id); send_out(&b, -1); free(b.p);
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GroupMember(DPID g, DPID p, BOOL add)
{
    EnterCriticalSection(&S.lock);
    Ent *ge = find_ent(g);
    if (!ge || !ge->group) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDGROUP; }
    if (!find_ent(p)) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDPLAYER; }
    if (add && !in_group(ge, p) && ge->nmem < MAX_MEMBERS) ge->members[ge->nmem++] = p;
    if (!add) for (int k = 0; k < ge->nmem; k++) if (ge->members[k] == p) { ge->members[k] = ge->members[--ge->nmem]; break; }
    WBuf b = w_begin(add ? M_GADD : M_GDEL); w_u32(&b, g); w_u32(&b, p); send_out(&b, -1); free(b.p);
    /* this machine gets the system message too: GTA2 finds its own player slot through it */
    QMsg *m = sysmsg(add ? DPSYS_ADDPLAYERTOGROUP : DPSYS_DELETEPLAYERFROMGROUP);
    m->a = g; m->b = p;
    queue(m);
    Ent *pe = find_ent(p);
    if (S.host && add && pe && pe->local) bots_add(g);
    if (!S.host && g_dropin && add && pe && pe->local) {
        /* drop-in: the members after our place (not listed by EnumGroupPlayers) arrive now, in the host's order */
        int self = -1;
        for (int k = 0; k < ge->nmem; k++) if (ge->members[k] == p) { self = k; break; }
        for (int k = self + 1; self >= 0 && k < ge->nmem; k++) {
            Ent *e = find_ent(ge->members[k]);
            if (!e || e->group) continue;
            QMsg *c = sysmsg(DPSYS_CREATEPLAYERORGROUP); snap_ent(c, e); c->cur = player_count(); queue(c);
            QMsg *a = sysmsg(DPSYS_ADDPLAYERTOGROUP); a->a = g; a->b = e->id; queue(a);
        }
        gl_log("dropin: our player is number %d of %d in the game group", self + 1, ge->nmem);
    }
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_SetData(DPID id, BOOL group, const void *data, DWORD size, DWORD flags)
{
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    if (flags & DPSET_LOCAL) set_blob(&e->ldata, &e->lsize, data, size);
    else {
        set_blob(&e->data, &e->size, data, size);
        WBuf b = w_begin(M_DATA); w_u32(&b, id); w_blob(&b, data, size); send_out(&b, -1); free(b.p);
    }
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GetData(DPID id, BOOL group, void *data, DWORD *size, DWORD flags)
{
    if (!size) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    BYTE *d = (flags & DPGET_LOCAL) ? e->ldata : e->data;
    DWORD n = (flags & DPGET_LOCAL) ? e->lsize : e->size;
    HRESULT r = DP_OK;
    if (!data || *size < n) r = DPERR_BUFFERTOOSMALL; else if (n) memcpy(data, d, n);
    *size = n;
    LeaveCriticalSection(&S.lock);
    return r;
}

HRESULT ses_SetName(BOOL w, DPID id, BOOL group, const DPNAME *name)
{
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    free(e->shortn); free(e->longn);
    e->shortn = name ? app_str(w ? (void *)name->lpszShortName : (void *)name->lpszShortNameA, w) : NULL;
    e->longn = name ? app_str(w ? (void *)name->lpszLongName : (void *)name->lpszLongNameA, w) : NULL;
    WBuf b = w_begin(M_NAME); w_u32(&b, id); w_wstr(&b, e->shortn); w_wstr(&b, e->longn); send_out(&b, -1); free(b.p);
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GetName(BOOL w, DPID id, BOOL group, void *data, DWORD *size)
{
    if (!size) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    DWORD need = sizeof(DPNAME) + out_len(e->shortn, w) + out_len(e->longn, w);
    HRESULT r = DP_OK;
    if (!data || *size < need) r = DPERR_BUFFERTOOSMALL;
    else {
        DPNAME *n = data;
        BYTE *p = (BYTE *)(n + 1);
        n->dwSize = sizeof *n; n->dwFlags = 0;
        n->lpszShortName = out_str(e->shortn, w, &p);
        n->lpszLongName = out_str(e->longn, w, &p);
    }
    *size = need;
    LeaveCriticalSection(&S.lock);
    return r;
}

HRESULT ses_GetSessionDesc(BOOL w, void *data, DWORD *size)
{
    if (!size) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    if (!S.open) { LeaveCriticalSection(&S.lock); return DPERR_NOSESSIONS; }
    S.desc.dwCurrentPlayers = player_count();
    DWORD need = sizeof(DPSESSIONDESC2) + out_len(S.name, w);
    HRESULT r = DP_OK;
    if (!data || *size < need) r = DPERR_BUFFERTOOSMALL;
    else { BYTE *p = (BYTE *)data + sizeof(DPSESSIONDESC2); fill_desc_out(&S.desc, S.name, w, data, &p); }
    *size = need;
    LeaveCriticalSection(&S.lock);
    return r;
}

HRESULT ses_SetSessionDesc(BOOL w, const DPSESSIONDESC2 *sd)
{
    if (!sd) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    if (!S.open || !S.host) { LeaveCriticalSection(&S.lock); return DPERR_ACCESSDENIED; }
    GUID inst = S.desc.guidInstance;
    S.desc = *sd;
    S.desc.guidInstance = inst;
    S.desc.lpszSessionName = NULL; S.desc.lpszPassword = NULL;
    WCHAR *n = app_str(w ? (void *)sd->lpszSessionName : (void *)sd->lpszSessionNameA, w);
    if (n) { lstrcpynW(S.name, n, 64); free(n); }
    S.desc.dwCurrentPlayers = player_count();
    gl_log("session: desc set, flags %lX max %lu user %lX %lX %lX %lX", S.desc.dwFlags, S.desc.dwMaxPlayers,
           S.desc.dwUser1, S.desc.dwUser2, S.desc.dwUser3, S.desc.dwUser4);
    WBuf b = w_begin(M_SESS); w_desc(&b, &S.desc, S.name, S.pass[0] != 0); send_out(&b, -1); free(b.p);
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_EnumEnts(BOOL w, BOOL groups, DPID ingroup, LPDPENUMPLAYERSCALLBACK2 cb, void *ctx, DWORD flags)
{
    if (!cb) return DPERR_INVALIDPARAMS;
    if (flags & DPENUMPLAYERS_SESSION) return DPERR_UNSUPPORTED;     /* players of a session we are not in */
    DPID ids[MAX_ENT];
    int n = 0;
    EnterCriticalSection(&S.lock);
    Ent *g = ingroup ? find_ent(ingroup) : NULL;
    if (ingroup && (!g || !g->group)) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDGROUP; }
    if (g) {
        /* group members in the group's order: GTA2 numbers the players in the order it learns them, and every
         * machine must have the host's numbering. A drop-in joiner's own player is the open slot's entry and
         * already a member; like a fresh player in DirectPlay it is not listed yet, nor the members after it:
         * those follow its own DPSYS_ADDPLAYERTOGROUP (ses_GroupMember), so it gets the slot's number. */
        int stop = g->nmem;
        if (g_dropin) for (int k = 0; k < g->nmem; k++) { Ent *e = find_ent(g->members[k]); if (e && e->local && !e->group) { stop = k; break; } }
        for (int k = 0; k < stop; k++) {
            Ent *e = find_ent(g->members[k]);
            if (!e || e->group != groups) continue;
            if ((flags & DPENUMPLAYERS_LOCAL) && !e->local) continue;
            if ((flags & DPENUMPLAYERS_REMOTE) && e->local) continue;
            ids[n++] = e->id;
        }
    } else for (int i = 0; i < S.nent; i++) {
        Ent *e = S.ent[i];
        if (e->group != groups) continue;
        if ((flags & DPENUMPLAYERS_LOCAL) && !e->local) continue;
        if ((flags & DPENUMPLAYERS_REMOTE) && e->local) continue;
        ids[n++] = e->id;
    }
    LeaveCriticalSection(&S.lock);
    for (int i = 0; i < n; i++) {
        /* take a copy of the name: the callback may call back into us */
        EnterCriticalSection(&S.lock);
        Ent *e = find_ent(ids[i]);
        if (!e) { LeaveCriticalSection(&S.lock); continue; }
        BYTE buf[sizeof(DPNAME) + 1024], *p = buf + sizeof(DPNAME);
        DPNAME *name = (DPNAME *)buf;
        name->dwSize = sizeof *name; name->dwFlags = 0;
        name->lpszShortName = out_len(e->shortn, w) < 500 ? out_str(e->shortn, w, &p) : NULL;
        name->lpszLongName = out_len(e->longn, w) < 500 ? out_str(e->longn, w, &p) : NULL;
        DWORD fl = e->local ? DPENUMPLAYERS_LOCAL : DPENUMPLAYERS_REMOTE;
        LeaveCriticalSection(&S.lock);
        if (!cb(ids[i], groups ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, name, fl, ctx)) break;
    }
    return DP_OK;
}

/* ---------------------------------------------------------------- open slots ("bots", prototype)
 *
 * GTA2's in-game protocol (captured with GTA2_NETLOG, 2026-12-05), every message to all players:
 *   lobby  02 01 00 <i> 00 00 00 00 00 <t4>   ping, answered with bytes 5..8 = 01 00 <own number, 1-based> 00
 *   start  08 (host, "start pressed"), then every player: 03 <30 bytes, same for all> <own index, 0-based>, 04
 *          then 01 00 00 00 00 00 (buttons at the start)
 *   game   09 <nn> every frame (lockstep: everyone waits for everyone), 01 <frame> <..> <buttons> 00 on a key change
 * A bot is a player that our layer plays on the host: it does the start ritual and ticks along with the host,
 * never pressing a key. GTA2_BOTS=n (test) adds n of them, so a map for more players starts with fewer people;
 * later a player joining a running game takes over a bot's place. */

/* ---------------------------------------------------------------- drop-in
 *
 * GTA2 is pure input lockstep, so a player can join a running game by recomputing it from the start:
 *  - the host records every game message from its 08 (start) on, in the order its own game gets them;
 *  - while a running game has an open slot, discovery shows it as joinable; a joiner gets the slot's machine
 *    number, so its player gets the slot's id and place (the slot's entity stays as a placeholder);
 *  - the host feeds the joiner the recording (without the slot's own messages: the joiner's GTA2 makes them),
 *    its GTA2 starts and recomputes the game at full speed while our layer keeps its messages in;
 *  - when the feed has caught up, the host picks a handover frame H a little ahead: the slot's bot ticks up to
 *    H-1, the joiner's own messages from frame H go out. */
typedef struct { DPID from, to; DWORD size; BYTE *data; } Rec;
#define REC_SLOT 0xFFFFFFFFu                  /* dynamic slots: a slot event in the recording (data: tick, place, occupied) */
static Rec *g_rec; static int g_nrec, g_caprec;

static void rec_add(DPID from, DPID to, const void *d, DWORD n)
{
    if (!S.host || !g_started) return;
    if (g_nrec == g_caprec) { g_caprec = g_caprec ? g_caprec * 2 : 4096; g_rec = realloc(g_rec, g_caprec * sizeof *g_rec); }
    Rec *r = &g_rec[g_nrec++];
    r->from = from; r->to = to; r->size = n; r->data = malloc(n ? n : 1); memcpy(r->data, d, n);
}

static void rec_clear(void)
{
    for (int i = 0; i < g_nrec; i++) free(g_rec[i].data);
    free(g_rec); g_rec = NULL; g_nrec = g_caprec = 0;
}

/* host: give up a drop-in joiner that does not catch up (lock held); its slot is open again */
static void dropin_abort(int k, const char *why)
{
    int p = g_bot[k].peer;
    gl_log("dropin: giving up the joiner of slot %d (%s): at frame %lu of %lu, %d of %d messages fed, %lu KB",
           k, why, g_bot[k].jframe, g_frame, g_bot[k].cursor, g_nrec, g_bot[k].feed_bytes >> 10);
    g_bot[k].peer = -1; g_bot[k].cursor = 0; g_bot[k].handover = 0;
    g_ai_next = g_frame + 75;                 /* bots: the free place may be a bot's again in 3 s */
    if (p >= 0) { S.peer_machine[p] = 0; g_catchup[p] = 0; g_dropin_peer[p] = 0; net_close_peer(p); }
}

/* host, transport thread (lock held): feed joiners the recording, paced to what the connection takes, and hand
 * the place over once the joiner has caught up.
 *
 * 2026-12-06 (Steam, a 3-minute game, 29658 recorded messages): the old feed sent up to 20000 messages per call,
 * one reliable Steam message each, without looking at the result. ISteamNetworkingMessages keeps at most 512 KB
 * per connection ("Connection already has 524287 bytes pending, cannot queue any more messages"): the rest of the
 * recording and the handover were dropped, the joiner replayed up to the gap and hung, the host waited for it at
 * the handover frame (1 s after feeding, not after catching up) and dropped it 4 s later. Now:
 *  - the recording goes in batches (M_RECS, up to FEED_BATCH bytes, ~12 bytes per frame message instead of a
 *    whole transport message each), and only while the connection has less than FEED_WINDOW bytes waiting
 *    (net_pending); a batch the transport refuses is sent again later (the cursor only moves on success);
 *  - the joiner reports its catch-up frame (M_PROGRESS, 4x a second); the handover frame is chosen once the whole
 *    recording is out and the joiner is within a second of the host, so the host never waits for a joiner
 *    that is still recomputing;
 *  - a joiner that stops reporting for 20 s or has not caught up after 3 minutes is given up (slot open again). */
#define FEED_BATCH (8 * 1024)
#define FEED_WINDOW (64 * 1024)
static void dropin_pump(void)
{
    static int unpaced = -1;          /* GTA2_TEST_FEED_UNPACED=1 (test only): the old feed, to show what it loses */
    if (unpaced < 0) { char v[4]; unpaced = test_env("GTA2_TEST_FEED_UNPACED", v, sizeof v) && v[0] == '1'; }
    DWORD now = GetTickCount();
    for (int k = 0; k < g_nbots; k++) {
        int p = g_bot[k].peer;
        if (p < 0 || g_catchup[p] != 1) continue;        /* 2 = its player is not in the game group yet */
        if (now - g_feed_at[p] < 3000) continue;         /* let its lobby settle, as in a normal join */
        if (!g_bot[k].feed_start) {
            g_bot[k].feed_start = now;
            gl_log("dropin: feeding slot %d: %d messages recorded (frame %lu)%s", k, g_nrec, g_frame, unpaced ? " UNPACED (test)" : "");
        }
        while (g_bot[k].cursor < g_nrec && (unpaced || net_pending(p) < FEED_WINDOW)) {
            int at = g_bot[k].cursor, n = 0;
            WBuf b = w_begin(M_RECS); w_u32(&b, 0);
            for (; g_bot[k].cursor < g_nrec && b.n < FEED_BATCH; g_bot[k].cursor++) {
                Rec *r = &g_rec[g_bot[k].cursor];
                if (r->from == REC_SLOT) {                           /* dynamic slots: a slot event, same position */
                    w_u8(&b, 1); w_u32(&b, *(DWORD *)r->data); w_u8(&b, r->data[4]); w_u8(&b, r->data[5]); n++;
                    continue;
                }
                /* the place's own messages: with dynamic slots they are the joiner's recorded input (someone may
                 * have played the place before); without, the joiner's own game makes these */
                if (r->from == g_bot[k].id && !dyn_on()) continue;
                w_u8(&b, 0); w_u32(&b, r->from); w_u32(&b, r->to); w_blob(&b, r->data, r->size); n++;
            }
            *(DWORD *)(b.p + 5) = (DWORD)n;
            BOOL ok = !n || net_send(p, b.p, b.n);
            if (ok) g_bot[k].feed_bytes += n ? b.n : 0;
            free(b.p);
            if (!ok) {
                if (g_bot[k].refused++ < 5) gl_log("dropin: slot %d: the connection refused a batch of %lu bytes (pending %lu), sending it again later",
                                                   k, b.n, net_pending(p));
                if (!unpaced) { g_bot[k].cursor = at; break; }  /* the old feed just went on */
            }
        }
        BOOL all = g_bot[k].cursor >= g_nrec;
        if (all && !g_bot[k].feed_done) {
            g_bot[k].feed_done = now;
            gl_log("dropin: slot %d: recording fed (%d messages, %lu KB in %lu ms)", k, g_nrec, g_bot[k].feed_bytes >> 10, now - g_bot[k].feed_start);
        }
        if (now - g_bot[k].feed_log >= 2000) {
            g_bot[k].feed_log = now;
            gl_log("dropin: slot %d: joiner at frame %lu of %lu, fed %d of %d messages (%lu KB), %lu bytes waiting in the connection",
                   k, g_bot[k].jseen ? g_bot[k].jframe : 0, g_frame, g_bot[k].cursor, g_nrec, g_bot[k].feed_bytes >> 10, net_pending(p));
        }
        DWORD heard = g_bot[k].jseen ? g_bot[k].jtime : g_bot[k].feed_start;
        if (now - heard > 20000) { dropin_abort(k, "no catch-up report for 20 s"); continue; }
        if (now - g_bot[k].feed_start > 180000) { dropin_abort(k, "not caught up after 3 minutes"); continue; }
        /* the handover: everything fed and the joiner within a second of the host (unpaced test: at once, as before) */
        if (!all || (!unpaced && (!g_bot[k].jseen || (LONG)(g_frame - g_bot[k].jframe) > 25))) continue;
        DWORD h = g_frame + 25;                                      /* about a second ahead */
        WBuf b = w_begin(M_HANDOVER); w_u32(&b, h);
        BOOL ok = net_send(p, b.p, b.n); free(b.p);
        if (!ok && !unpaced) continue;                               /* the connection is full: next tick */
        g_bot[k].handover = h;
        g_catchup[p] = 0;                                            /* from now on the normal relay */
        gl_log("dropin: slot %d fed %d messages, joiner at frame %lu, handover at frame %lu (now %lu), %lu ms after the feed began",
               k, g_nrec, g_bot[k].jframe, h, g_frame, now - g_bot[k].feed_start);
    }
}

/* drop-in joiner, transport thread (lock held): report the catch-up frame to the host; leave when the host has
 * gone quiet (a lost feed used to leave the joiner's game waiting for ever) */
static void dropin_joiner_tick(void)
{
    static DWORD last, logged;
    DWORD now = GetTickCount();
    if (!g_handover && now - last >= 250 && S.host_peer >= 0) {
        last = now;
        WBuf b = w_begin(M_PROGRESS); w_u32(&b, g_frame);
        net_send(S.host_peer, b.p, b.n); free(b.p);
        if (now - logged >= 2000) { logged = now; gl_log("dropin: catching up, at frame %lu", g_frame); }
    }
    /* armed once the feed began, until the handover (after it the normal session timeouts apply) */
    if (S.host_peer >= 0 && g_feed_seen && !g_handover && now - g_host_heard > 15000) {
        gl_log("dropin: nothing from the host for 15 s (at frame %lu, handover %lu): leaving the game", g_frame, g_handover);
        int hp = S.host_peer;
        S.host_peer = -1;
        net_close_peer(hp);
        queue(sysmsg(DPSYS_SESSIONLOST));
        S.join_result = DPERR_CONNECTIONLOST;
        SetEvent(S.join_event);
    }
}

/* drop-in joiner: catch-up progress 0..99 while recomputing the game, -1 when not catching up (catchup.c, fps.c).
 * The target is the host's frame when we joined plus the frames the host played since (its frame period),
 * or the handover frame once the host sent it. */
int ses_catchup_progress(void)
{
    if (!g_dropin || (g_handover && g_frame >= g_handover)) return -1;
    DWORD target = g_handover;
    if (!target) {
        BYTE *game = *(BYTE **)0x5EB4FC;                            /* game+0x34: ms per network frame (1 while catching up) */
        DWORD ms = game && !IsBadReadPtr(game + 0x34, 4) ? *(DWORD *)(game + 0x34) : 0;
        if (ms < 10 || ms > 200) ms = 40;                           /* the normal period was saved away: Normal speed */
        target = g_join_frame + (GetTickCount() - g_join_tick) / ms;
    }
    if (!target) return 0;
    DWORD f = g_frame < target ? g_frame : target;
    int pct = (int)((unsigned long long)f * 100 / target);
    return pct > 99 ? 99 : pct;
}

/* joining running games allowed: on unless GTA2_DROPIN=0 */
BOOL ses_dropin_on(void)
{
    static int on = -1;
    if (on < 0) { char v[4]; on = !(GetEnvironmentVariableA("GTA2_DROPIN", v, sizeof v) && v[0] == '0'); }
    return on;
}

/* host: a running game can take a joiner when a slot is free; returns the slot or -1 */
static int dropin_free_slot(void)
{
    if (!ses_dropin_on() || !S.host || !g_started) return -1;
    int best = -1;                            /* the lowest free place first (a place someone left included); */
    for (int k = 0; k < g_nbots; k++)         /* a place a bot plays only when no empty one is left */
        if (g_bot[k].peer < 0 && !g_bot[k].handover &&
            (best < 0 || (g_bot[k].ai != g_bot[best].ai ? !g_bot[k].ai : g_bot[k].index < g_bot[best].index))) best = k;
    return best;
}

/* host: connection `peer` joins the running game in open slot k */
static void dropin_take(int k, int peer)
{
    WORD m = (WORD)(g_bot[k].id >> 16);       /* its player becomes (m << 16) | 1 = the slot's id (an open slot's
                                                 machine BOT_MACHINE + k, or the machine of a player who left) */
    S.peer_machine[peer] = m; g_catchup[peer] = 2;   /* 2: wait until its player is in the game group */ g_dropin_peer[peer] = 1;
    ai_off(k);                                /* a bot makes room for the joiner */
    g_bot[k].peer = peer; g_bot[k].cursor = 0; g_bot[k].handover = 0; g_bot[k].joined = FALSE;
    g_bot[k].feed_start = g_bot[k].feed_done = g_bot[k].feed_bytes = g_bot[k].feed_log = 0;
    g_bot[k].jframe = g_bot[k].jtime = 0; g_bot[k].jseen = FALSE; g_bot[k].refused = 0;
    WBuf b = w_begin(M_JOIN_OK);
    w_u32(&b, m);
    DPSESSIONDESC2 d = S.desc;
    d.dwCurrentPlayers = player_count();
    w_desc(&b, &d, S.name, S.pass[0] != 0);
    w_u32(&b, S.nent);
    for (int i = 0; i < S.nent; i++) w_ent(&b, S.ent[i]);  /* the slot's entity too: the joiner's placeholder */
    w_u32(&b, 1);                                             /* drop-in */
    w_u32(&b, g_frame);                                       /* the frame the joiner catches up to (progress) */
    net_send(peer, b.p, b.n); free(b.p);
    b = w_begin(M_PACE); w_u32(&b, g_pace); net_send(peer, b.p, b.n); free(b.p);   /* the game's mode */
    hp_forget(g_bot[k].index);
    gl_log("dropin: connection %d takes over open slot %d (machine %u) at frame %lu, %d messages recorded", peer, k, m, g_frame, g_nrec);
}

/* a frame message of our own player (09 <frame> or 01 <frame> <buttons>): g_frame follows its frame number
 * (8 bits on the wire, counted on here); the 01 00.. at the start is frame 0 */
static void frame_seen(const BYTE *d, DWORD n)
{
    if (!((n == 2 && d[0] == 0x09) || (n == 6 && d[0] == 0x01))) return;
    if ((BYTE)g_frame == d[1]) return;
    DWORD f = (g_frame & ~0xFFu) | d[1];
    if (f < g_frame) f += 0x100;
    g_frame = f;
}

/* drop-in joiner: its own messages stay in until the handover frame; during catch-up the game runs flat out */
static BOOL dropin_keep_in(const BYTE *d, DWORD n)
{
    if (!g_dropin) return FALSE;
    frame_seen(d, n);
    BOOL live = g_handover && g_frame >= g_handover;
    inputgate_block(!live);
    if (live) catchup_end();                                      /* the catch-up screen goes, sound back on */                                       /* catching up: no local input (the slot had none) */
    static DWORD saved_period;
    BYTE *game = *(BYTE **)0x5EB4FC;                                /* game object; +0x34 = ms per network frame */
    static int fast = -1;                                         /* GTA2_DROPIN_FAST=0: catch up at normal speed (test) */
    if (fast < 0) { char v[4]; fast = !(GetEnvironmentVariableA("GTA2_DROPIN_FAST", v, sizeof v) && v[0] == '0'); }
    if (fast && game && !IsBadWritePtr(game + 0x34, 4)) {
        DWORD *period = (DWORD *)(game + 0x34);
        if (!live && *period > 1) { saved_period = *period; *period = 1; }
        else if (live && saved_period) {
            *period = saved_period; saved_period = 0;
            gl_log("dropin: caught up, playing from frame %lu", g_frame);
        }
    }
    return !live;
}

static void bot_say(int k, DPID to, const void *data, DWORD size)
{
    rec_add(g_bot[k].id, to, data, size);
    deliver_app(g_bot[k].id, to, data, size);                     /* the host's own player */
    WBuf b = w_begin(M_APP); w_u32(&b, g_bot[k].id); w_u32(&b, to); w_blob(&b, data, size);
    send_out(&b, -1); free(b.p);                                  /* and the other machines */
}

/* host: its player joined the game group: the bots join it too */


/* adds n open slots (bots) to the host's game group */
static void bots_fill(int want)
{
    Ent *ge = find_ent(g_bot_group);
    DPID group = g_bot_group;
    for (; want > 0 && g_nbots < MAX_BOTS && S.nent < MAX_ENT && ge; want--) {
        int k = g_nbots;
        Ent *e = calloc(1, sizeof *e);
        e->id = ((DPID)(BOT_MACHINE + k) << 16) | 1;
        int planned = 0;                                          /* bots (bots.c): the first places are theirs */
        for (int j = 0; j < k; j++) if (g_bot[j].ai) planned++;
        BOOL ai = planned < bots_wanted();
        const WCHAR *nm = ai ? ai_name(ge->nmem) : L"Open slot";
        e->shortn = wdup(nm); e->longn = wdup(nm);
        S.ent[S.nent++] = e;
        if (ge->nmem < MAX_MEMBERS) ge->members[ge->nmem++] = e->id;
        g_bot[k].id = e->id; g_bot[k].index = ge->nmem - 1; g_bot[k].said_buttons = FALSE;
        g_bot[k].peer = -1; g_bot[k].cursor = 0; g_bot[k].handover = 0;
        g_bot[k].last = 0; g_bot[k].has_last = FALSE; g_bot[k].explicit_ = FALSE; g_bot[k].joined = FALSE;
        g_bot[k].ai = ai; g_bot[k].ai_last = 0;
        QMsg *m = sysmsg(DPSYS_CREATEPLAYERORGROUP); snap_ent(m, e); m->cur = player_count(); queue(m);
        m = sysmsg(DPSYS_ADDPLAYERTOGROUP); m->a = group; m->b = e->id; queue(m);
        WBuf b = w_begin(M_ADD); w_ent(&b, e); send_out(&b, -1); free(b.p);
        b = w_begin(M_GADD); w_u32(&b, group); w_u32(&b, e->id); send_out(&b, -1); free(b.p);
        gl_log("bots: open slot %d = player %lX, index %d%s", k, e->id, g_bot[k].index, ai ? " (a bot will play it)" : "");
        g_nbots++;
    }
    bcast_desc_update();
}

static void bots_add(DPID group)
{
    g_bot_group = group;
    char v[8];
    int want = GetEnvironmentVariableA("GTA2_BOTS", v, sizeof v) ? atoi(v) : 0;   /* test: slots at once */
    if (!g_nbots && want > 0) bots_fill(want);
}

/* GTA2's host lobby (lobbyui.c): fill the game up with n open slots before Start */
void ses_fill_open_slots(int n)
{
    EnterCriticalSection(&S.lock);
    if (S.host && S.open && g_bot_group && n > 0) bots_fill(n);
    LeaveCriticalSection(&S.lock);
}

/* host: the bots react to what the host's own player sends */
static void bots_on_send(DPID from, DPID to, const BYTE *d, DWORD n)
{
    if (!S.host || !g_nbots || !n) return;
    for (int k = 0; k < g_nbots; k++) {
        if (g_bot[k].handover && g_frame >= g_bot[k].handover) continue;   /* a joiner plays this place now */
        if (to && to != g_bot[k].id && !(find_ent(to) && find_ent(to)->group)) continue;
        if (d[0] == 0x02 && n == 13 && d[5] == 0) {               /* lobby ping: answer it */
            BYTE r[13]; memcpy(r, d, 13); r[5] = 1; r[6] = 0; r[7] = (BYTE)(g_bot[k].index + 1); r[8] = 0;
            bot_say(k, from, r, 13);
        } else if (d[0] == 0x03 && n == 32) {                     /* game start: same settings, own index */
            BYTE r[32]; memcpy(r, d, 32); r[31] = (BYTE)g_bot[k].index;
            bot_say(k, DPID_ALLPLAYERS, r, 32);
            BYTE go = 0x04; bot_say(k, DPID_ALLPLAYERS, &go, 1);
            g_bot[k].said_buttons = FALSE;
            gl_log("bots: slot %d starts as index %d", k, g_bot[k].index);
        } else if (d[0] == 0x01 && n == 6 && !g_bot[k].said_buttons) {   /* buttons at the start: none */
            static const BYTE none[6] = { 0x01 };
            bot_say(k, DPID_ALLPLAYERS, none, 6);
            g_bot[k].said_buttons = TRUE;
            g_bot[k].last = 0; g_bot[k].has_last = TRUE;
        } else if (!to && ((d[0] == 0x09 && n == 2) || (d[0] == 0x01 && n == 6))) {
            /* a frame of the host: 09 <frame>, or 01 <frame> <buttons> when it pressed something (that replaces
             * the 09). GTA2 waits for every player's message for that frame: the bot ticks it. Messages to one
             * player (to != 0) are GTA2's resends to a player it misses, not new frames. */
            bot_frame(k, g_frame);
        }
    }
}

/* ---------------------------------------------------------------- dynamic slots
 *
 * Every network game runs with 6 places (lobbyui.c: the map's 6-player variant, open slots for the rest) and a
 * place without a human has no ped (slots.c). The transport and the game state are kept apart: GTA2 waits for
 * all 6 places' input every frame for the whole game (its NetPlay entries never change), while the host decides
 * which places have a ped and announces it as slot events (M_SLOT: tick, place, occupied):
 *  - Start: every open slot is empty from tick 0 (sent before the host's 08, so everyone has them first);
 *  - a drop-in joiner's place is occupied when its handover frame comes (the joiner's first own input);
 *  - a player who leaves (connection lost, PlayerQuit 05, or no input for 4 s while the host waits for it): the
 *    place's bot takes the transport over from the last frame relayed for it (first an explicit 01 with buttons
 *    0: a 09 would repeat the leaver's held buttons), the place is empty from the next announcement on, and it is
 *    free for the next joiner. GTA2's own leave path (PlayerQuit 05, GiveUp 06, DELETEPLAYERFROMGROUP, its 6 s
 *    timeout) never runs for a place: the host drops 05/06 and keeps the leaver's entity as the place's player.
 * An event goes out right before the host's own frame message, for the host's tick + 2: every machine has it
 * before it can run that tick. It is recorded at the same position, so a joiner replays it at the same tick.
 * A joiner gets the recorded input of its place (whoever played it before) and its GTA2 recomputes the place
 * with it (slots.c replaces the local input while catching up, ses_replay_input).
 * The host itself leaving still ends the game for everyone (vanilla GTA2). */
static struct { int idx; BOOL occ; } g_pend[16];
static int g_npend;
static DWORD g_slot_last[6], g_slot_time[6], g_behind_since[6];   /* host: last frame relayed per place */
static BYTE g_slot_seen[6];
static DWORD *g_hist, g_nhist, g_caphist;    /* drop-in joiner: recorded input of its place per frame */

static BOOL dyn_on(void) { return slots_on(); }

static void dyn_reset(void)
{
    g_npend = 0;
    g_ai_want = 0; g_ai_next = 0; bots_ai_reset();
    memset(g_slot_last, 0, sizeof g_slot_last); memset(g_slot_seen, 0, sizeof g_slot_seen);
    memset(g_slot_time, 0, sizeof g_slot_time); memset(g_behind_since, 0, sizeof g_behind_since);
    memset(g_left_peer, 0, sizeof g_left_peer);
    free(g_hist); g_hist = NULL; g_nhist = g_caphist = 0;
    g_pace = FALSE; hp_reset();
    slots_reset();
}

/* host: a frame number from its low 8 bits, near the host's own frame */
static DWORD near_frame(BYTE b)
{
    DWORD f = (g_frame & ~0xFFu) | b;
    if (f > g_frame + 128 && f >= 0x100) f -= 0x100;
    else if (f + 128 < g_frame) f += 0x100;
    return f;
}

/* host: one slot event to everyone (and to its own game, and into the recording) */
static void slot_announce(DWORD tick, int idx, BOOL occ)
{
    BYTE d[6];
    memcpy(d, &tick, 4); d[4] = (BYTE)idx; d[5] = (BYTE)(occ != 0);
    rec_add(REC_SLOT, 0, d, 6);
    slots_event(tick, idx, occ);
    WBuf b = w_begin(M_SLOT); w_u32(&b, tick); w_u8(&b, d[4]); w_u8(&b, d[5]);
    send_out(&b, -1); free(b.p);
    gl_log("slots: host: player %d %s at tick %lu (frame %lu)", idx, occ ? "joins" : "becomes empty", tick, g_frame);
}

/* host: a chat line from a player to everyone (shown in GTA2's chat) */
static void dyn_notice(DPID from, const WCHAR *text)
{
    WBuf b = w_begin(M_CHAT); w_u32(&b, from); w_u32(&b, DPID_ALLPLAYERS); w_wstr(&b, text);
    RBuf r = { b.p, b.n, 5, FALSE };
    apply(M_CHAT, &r, -1);
    send_out(&b, -1); free(b.p);
}

/* host: bot k ticks frame f for its place (never twice, the first after a takeover explicitly without buttons) */
static void bot_frame(int k, DWORD f)
{
    if (g_bot[k].has_last && (LONG)(f - g_bot[k].last) <= 0) return;
    BYTE m[6] = { 0x09, (BYTE)f };
    DWORD n = 2;
    DWORD v = g_bot[k].ai ? bots_ai_input(g_bot[k].index) & 0xFFF : 0;   /* a bot's buttons (bots.c), else none */
    if (g_bot[k].explicit_ || v != g_bot[k].ai_last) { m[0] = 0x01; memcpy(m + 2, &v, 4); n = 6; g_bot[k].explicit_ = FALSE; }   /* 09 repeats the frame before */
    g_bot[k].ai_last = v;
    bot_say(k, DPID_ALLPLAYERS, m, n);
    g_bot[k].last = f; g_bot[k].has_last = TRUE;
    int idx = g_bot[k].index;
    if (idx >= 0 && idx < 6) { g_slot_last[idx] = f; g_slot_seen[idx] = 1; g_slot_time[idx] = GetTickCount(); }
}

/* host (lock held): the game starts: every open slot is empty from tick 0 */
static void dyn_start(void)
{
    if (!dyn_on()) return;
    /* bots: their places start empty too and are occupied right after the start, the way a joiner's is: at
     * a restart zone. A map's own start point can be a spot only a human gets out of (Downtown's place 3 is a
     * fenced planter: the bot stood there for the whole game). */
    g_ai_want = bots_wanted(); g_ai_next = 10;
    for (int k = 0; k < g_nbots; k++) {
        g_bot[k].ai = FALSE;
        slot_announce(0, g_bot[k].index, FALSE);
    }
    if (g_ai_want) gl_log("bots: the host wants %d bot(s)", g_ai_want);
}

/* ---------------------------------------------------------------- bots (computer players, bots.c)
 *
 * A host option: up to g_ai_want of the places nobody plays are played by a bot. For the transport such a place
 * is an open slot like before (our layer sends its frame messages on the host), only its frames carry the
 * buttons bots.c decides on the host, and the place has a ped: a free place (all of them right after the start,
 * later one a player left, a few seconds on) is occupied for a bot with a slot event like a drop-in joiner's,
 * so the bot appears at a restart zone. A human who joins takes an empty place first; when all free places are bots', a bot makes
 * room: its place empties when the joiner starts catching up and is the joiner's at the handover. Every machine
 * sees only inputs and slot events it already understands, so nothing but the host knows about bots. */
static const WCHAR *ai_name(int index)
{
    static const WCHAR *const names[5] = { L"Bot Zaibatsu", L"Bot Loonie", L"Bot Yakuza", L"Bot Redneck", L"Bot Krishna" };
    return names[(index + 4) % 5];
}

/* host (lock held): a new name for a player, on every machine (netnames.c shows it in the running game) */
static void ent_rename(DPID id, const WCHAR *name)
{
    Ent *e = find_ent(id);
    if (!e || (e->shortn && !wcscmp(e->shortn, name))) return;
    free(e->shortn); free(e->longn);
    e->shortn = wdup(name); e->longn = wdup(name);
    QMsg *m = sysmsg(DPSYS_SETPLAYERORGROUPNAME); snap_ent(m, e); queue(m);
    WBuf b = w_begin(M_NAME); w_u32(&b, id); w_wstr(&b, e->shortn); w_wstr(&b, e->longn); send_out(&b, -1); free(b.p);
}

/* host (lock held): a bot plays open slot k from now on (the caller sees to the place's ped) */
static void ai_on(int k)
{
    g_bot[k].ai = TRUE;
    ent_rename(g_bot[k].id, ai_name(g_bot[k].index));
    bots_ai_set(g_bot[k].index, TRUE);
    gl_log("bots: host: a bot plays place %d (slot %d) from frame %lu", g_bot[k].index, k, g_frame);
}

/* host (lock held): the bot of slot k makes room: no buttons from the next frame on, the place empties */
static void ai_off(int k)
{
    if (!g_bot[k].ai) return;
    g_bot[k].ai = FALSE;
    bots_ai_set(g_bot[k].index, FALSE);
    if (g_npend < 16) { g_pend[g_npend].idx = g_bot[k].index; g_pend[g_npend].occ = FALSE; g_npend++; }
    gl_log("bots: host: the bot of place %d (slot %d) makes room at frame %lu", g_bot[k].index, k, g_frame);
}

/* host, game thread (lock held), every frame: a free place for a bot while the host wants more of them */
static void ai_balance(void)
{
    if (!g_ai_want || (LONG)(g_frame - g_ai_next) < 0 || g_npend >= 16) return;
    int ai = 0, best = -1;
    for (int k = 0; k < g_nbots; k++) {
        if (g_bot[k].ai) ai++;
        else if (g_bot[k].peer < 0 && !g_bot[k].handover && (best < 0 || g_bot[k].index < g_bot[best].index)) best = k;
    }
    if (ai >= g_ai_want || best < 0) return;
    ai_on(best);
    g_pend[g_npend].idx = g_bot[best].index; g_pend[g_npend].occ = TRUE; g_npend++;
    g_ai_next = g_frame + (g_frame < 250 ? 5 : 50);   /* at the start one after the other, quickly */
}

/* host, game thread (lock held): its own frame message is about to go out: pending slot events first */
static void dyn_host_frame(void)
{
    if (!dyn_on()) return;
    ai_balance();
    for (int k = 0; k < g_nbots; k++)
        if (g_bot[k].peer >= 0 && g_bot[k].handover && g_frame >= g_bot[k].handover && !g_bot[k].joined && g_npend < 16) {
            g_bot[k].joined = TRUE;                               /* the joiner's own input starts with this frame */
            g_pend[g_npend].idx = g_bot[k].index; g_pend[g_npend].occ = TRUE; g_npend++;
        }
    if (!g_npend) return;
    DWORD tick = slots_now() + 2;
    for (int i = 0; i < g_npend; i++) slot_announce(tick, g_pend[i].idx, g_pend[i].occ);
    g_npend = 0;
}

/* host (lock held): the player `id` left the running game; peer = its connection (or -1) */
static void slot_left(DPID id, int peer, const char *why)
{
    int idx = slots_index_of(id);
    if (idx <= 0) { gl_log("slots: player %lX left (%s) but has no place in the game", id, why); return; }
    int k;
    for (k = 0; k < g_nbots; k++) if (g_bot[k].id == id) break;
    if (k == g_nbots) {
        if (g_nbots >= MAX_BOTS) { gl_log("slots: no bot left for place %d", idx); return; }
        memset(&g_bot[k], 0, sizeof g_bot[k]);
        g_bot[k].id = id; g_bot[k].said_buttons = TRUE;
        g_nbots++;
    }
    g_bot[k].index = idx; g_bot[k].peer = -1; g_bot[k].cursor = 0; g_bot[k].handover = 0; g_bot[k].joined = FALSE;
    g_bot[k].has_last = g_slot_seen[idx]; g_bot[k].last = g_slot_seen[idx] ? g_slot_last[idx] : (g_frame ? g_frame - 1 : 0);
    if (!g_slot_seen[idx] && g_frame) g_bot[k].has_last = TRUE;
    g_bot[k].explicit_ = TRUE;
    if (peer >= 0) { S.peer_machine[peer] = 0; g_left_peer[peer] = 1; g_catchup[peer] = 0; g_dropin_peer[peer] = 0; }
    DWORD from = g_bot[k].last + 1;
    for (DWORD f = g_bot[k].has_last ? from : 0; (LONG)(f - g_frame) <= 0; f++) bot_frame(k, f);   /* up to the host */
    if (g_npend < 16) { g_pend[g_npend].idx = idx; g_pend[g_npend].occ = FALSE; g_npend++; }
    g_behind_since[idx] = 0;
    g_ai_next = g_frame + 75;                 /* bots: the place stays empty for 3 s before a bot may take it */
    hp_forget(idx);
    gl_log("slots: player %lX (place %d) left (%s): bot %d plays the place from frame %lu, place free again", id, idx, why, k, from);
    dyn_notice(id, L"(left the game)");
}

/* host (lock held): a message from a client connection; TRUE = handled here, not applied or passed on */
static BOOL dyn_client_msg(int peer, const BYTE *data, DWORD len)
{
    if (g_left_peer[peer]) return TRUE;                          /* its place is a bot's now */
    if (!g_started || !dyn_on()) return FALSE;
    RBuf r = { data, len, 0, FALSE };
    r_u32(&r);
    if (r_u8(&r) != M_APP) return FALSE;
    DPID from = r_u32(&r), to = r_u32(&r);
    DWORD n = r_u32(&r);
    const BYTE *d = r_raw(&r, n);
    if (r.bad || !n) return FALSE;
    if (d[0] == 0x05 && n == 2) { slot_left(from, peer, "quit"); return TRUE; }      /* PlayerQuit */
    if (d[0] == 0x06 && n == 6) {                                                       /* GiveUp(place) */
        gl_log("slots: GiveUp from %lX for player %d dropped (dynamic slots)", from, d[2]);
        return TRUE;
    }
    if (!to && ((n == 2 && d[0] == 0x09) || (n == 6 && d[0] == 0x01))) {
        if (g_pace && near_frame(d[1]) >= 1) return TRUE;         /* host-paced: the host makes the place's frames */
        int idx = slots_index_of(from);
        if (idx > 0 && idx < 6) { g_slot_last[idx] = near_frame(d[1]); g_slot_seen[idx] = 1; g_slot_time[idx] = GetTickCount(); }
    }
    return FALSE;
}

/* host (lock held): the player of machine m played a place: it becomes an open slot again */
static BOOL dyn_peer_lost(int peer, WORD m)
{
    if (g_left_peer[peer]) return TRUE;
    if (!g_started || !dyn_on()) return FALSE;
    for (int i = 0; i < S.nent; i++) {
        Ent *e = S.ent[i];
        if (e->group || (e->id >> 16) != m || slots_index_of(e->id) <= 0) continue;
        slot_left(e->id, peer, "connection lost");
        return TRUE;
    }
    return FALSE;
}

/* host, transport thread (lock held): a player whose input is missing for 4 s while the host waits for it has
 * left (before GTA2's own 6 s timeout would give up on it) */
static void dyn_watchdog(void)
{
    if (!dyn_on()) return;
    DWORD now = GetTickCount();
    for (int p = 0; p < NPEERS; p++) {
        WORD m = S.peer_machine[p];
        if (!m || g_catchup[p] || g_left_peer[p]) continue;
        for (int i = 0; i < S.nent; i++) {
            Ent *e = S.ent[i];
            int idx;
            if (e->group || (e->id >> 16) != m || (idx = slots_index_of(e->id)) <= 0) continue;
            BOOL bot = FALSE;
            for (int k = 0; k < g_nbots; k++)
                if (g_bot[k].id == e->id && (g_bot[k].peer < 0 || !g_bot[k].handover || g_frame < g_bot[k].handover)) bot = TRUE;
            if (g_pace && !bot) {                                 /* host-paced: nobody waits; gone after 10 s silent */
                DWORD h = hp_heard(idx);
                if (h && now - h > 10000) { slot_left(e->id, p, "no input for 10 s"); net_close_peer(p); }
                break;
            }
            if (bot || !g_slot_seen[idx] || (LONG)(g_frame - g_slot_last[idx]) <= 0) { g_behind_since[idx] = 0; break; }
            if (!g_behind_since[idx]) g_behind_since[idx] = now;
            else if (now - g_behind_since[idx] > 4000) {
                slot_left(e->id, p, "no input for 4 s");
                net_close_peer(p);
            }
            break;
        }
    }
}

/* drop-in joiner (lock held): a recorded message of its own place: its input for that frame, never delivered */
static BOOL dyn_own_input(DPID from, DPID to, const BYTE *d, DWORD n)
{
    if (S.host || (!g_dropin && !g_pace) || !dyn_on() || !n) return FALSE;
    Ent *fe = find_ent(from);
    if (!fe || !fe->local || fe->group) return FALSE;
    if (!to && ((n == 2 && d[0] == 0x09) || (n == 6 && d[0] == 0x01))) {
        DWORD f = g_nhist ? (g_nhist - 1) + (BYTE)(d[1] - (BYTE)(g_nhist - 1)) : d[1];
        if (g_nhist && f < g_nhist) return TRUE;                  /* the same frame again */
        DWORD prev = g_nhist ? g_hist[g_nhist - 1] : 0;
        DWORD v = d[0] == 0x01 ? *(const DWORD *)(d + 2) : prev;
        if (f + 1 > g_caphist) { g_caphist = (f + 1) * 2 + 1024; g_hist = realloc(g_hist, g_caphist * sizeof *g_hist); }
        while (g_nhist < f) g_hist[g_nhist++] = prev;
        g_hist[g_nhist++] = v;
    }
    return TRUE;
}

/* slots.c, drop-in joiner's game thread: the input of its place for `frame` while catching up (TRUE), or FALSE
 * from the handover on (its own input). Waits for the frame's recorded input: the host's bot sends it right
 * after the host's own frame, which can be a moment after the other inputs this frame needs. */
BOOL ses_replay_input(DWORD frame, DWORD *input)
{
    DWORD start = GetTickCount();
    for (;;) {
        EnterCriticalSection(&S.lock);
        if (!g_dropin || !dyn_on() || (g_handover && frame >= g_handover)) { LeaveCriticalSection(&S.lock); return FALSE; }
        /* without the key event (scan code bits 12..20, key down 0x200000): those only drive the HUD (quit
         * question, chat, radio), and Esc + Enter of a player who quit would make this machine quit too */
        if (frame < g_nhist) { *input = g_hist[frame] & ~0x3FF000u; LeaveCriticalSection(&S.lock); return TRUE; }
        DWORD have = g_nhist;
        BOOL gone = !S.open || S.host_peer < 0;
        LeaveCriticalSection(&S.lock);
        /* the host gone, or the recording stopped: no waiting at every later frame (that froze the game) */
        if (gone || g_replay_gave_up || GetTickCount() - start > 15000) {
            if (!g_replay_gave_up) gl_log("slots: no recorded input for frame %lu (have %lu%s), buttons 0 from now on", frame, have, gone ? ", host gone" : "");
            g_replay_gave_up = TRUE;
            *input = 0;
            return TRUE;
        }
        Sleep(1);
    }
}

/* ---------------------------------------------------------------- host-paced lockstep
 *
 * Classic GTA2 lockstep makes every machine wait each frame for every player's input, so the whole game runs at
 * the pace of the slowest connection (and a late player freezes everyone). Host-paced (2026-12-06, on unless the
 * host sets GTA2_HOSTPACE=0; needs dynamic slots): the host is the clock and the one who decides every place's
 * input per frame, the simulation itself stays GTA2's own deterministic lockstep:
 *  - a client reads its local input as usual (slots.c, the call at 0x462778) but sends it to the host as M_INPUT
 *    instead of putting it in its own frame; its own frame messages (09/01) stay in;
 *  - when the host's own frame message for frame F goes out, the host makes frame F for every place a client
 *    plays live: the newest input that came for it (a key event is never skipped or repeated), or the last one
 *    again when nothing new came (without its key event; buttons 0 when nothing came for 500 ms). That message
 *    goes to the host's game, into the drop-in recording and to every client, the place's own client included;
 *  - the client's game uses that echo as its own input for frame F (ses_live_input, it waits for it like the
 *    receive waits for the other players' frames), so every machine computes the same.
 * So the host never waits for a client; a slow client only plays with its own input a round trip late, and runs
 * its ticks a bit faster while it is more than a few frames behind the host. Bots (open slots) are unchanged; a
 * place played live is the host's from frame 1 (frame 0 is the start ritual's 01 00.., sent as before). A client
 * silent for 10 s has left (the watchdog, like the classic 4 s without input). */
#define PACE_KEYEV 0x3FF000u                   /* scan code bits 12..20 + key down 0x200000: one frame only */
static struct {
    DWORD q[32], qt[32]; int nq;              /* inputs not used yet, oldest first, and the frame each is for (0: next) */
    DWORD cur; BOOL have;                     /* the input of the last frame made for the place */
    DWORD gen;                                /* the last frame made */
    DWORD heard, cframe;                      /* when its last input came, and the client's frame then */
    DWORD logged, made, repeated;             /* stats: last log line, frames made, frames without new input */
} g_hp[6];
static DWORD g_pace_saved;                    /* client: the normal frame period while it runs faster to catch up */
static BOOL g_pace_gave_up;

static BOOL pace_wanted(void)
{
    static int on = -1;
    if (on < 0) { char v[4]; on = !(GetEnvironmentVariableA("GTA2_HOSTPACE", v, sizeof v) && v[0] == '0'); }
    return on;
}

static void hp_reset(void) { memset(g_hp, 0, sizeof g_hp); g_pace_gave_up = FALSE; }
static void hp_forget(int idx) { if (idx >= 0 && idx < 6) memset(&g_hp[idx], 0, sizeof g_hp[idx]); }
static DWORD hp_heard(int idx) { return idx >= 0 && idx < 6 ? g_hp[idx].heard : 0; }

/* host: GTA2's place of the player of connection p, or -1; live: only while no bot plays it */
static int hp_place(int p, DPID *id, BOOL live)
{
    WORD m = S.peer_machine[p];
    if (!m || g_left_peer[p] || (live && g_catchup[p])) return -1;
    for (int i = 0; i < S.nent; i++) {
        Ent *e = S.ent[i];
        int idx;
        if (e->group || (e->id >> 16) != m || (idx = slots_index_of(e->id)) <= 0 || idx >= 6) continue;
        if (live)
            for (int k = 0; k < g_nbots; k++)
                if (g_bot[k].id == e->id && (g_bot[k].peer < 0 || !g_bot[k].handover || g_frame < g_bot[k].handover)) return -1;
        if (id) *id = e->id;
        return idx;
    }
    return -1;
}

/* host (lock held): a client's input (its frame `frame`) */
static void hp_on_input(int peer, DWORD frame, DWORD value, DWORD target)
{
    if (!g_pace) return;
    int idx = hp_place(peer, NULL, FALSE);
    if (idx <= 0) return;
    typeof(g_hp[0]) *P = &g_hp[idx];
    if (P->nq == 32) { memmove(P->q, P->q + 1, 31 * sizeof *P->q); memmove(P->qt, P->qt + 1, 31 * sizeof *P->qt); P->nq--; }
    P->qt[P->nq] = target; P->q[P->nq++] = value;
    P->heard = GetTickCount(); P->cframe = frame;
}

/* host (lock held): frame f for place idx (player id) from its client's input */
static void hp_make(int idx, DPID id, DWORD f, DWORD now)
{
    typeof(g_hp[0]) *P = &g_hp[idx];
    if (P->have && (LONG)(f - P->gen) <= 0) return;               /* never twice */
    if (!P->heard) P->heard = now;                                /* live from now: the watchdog counts from here */
    int due = 0;                                                  /* inputs meant for this frame or earlier (rollback.c clients aim at a frame ahead) */
    while (due < P->nq && (LONG)(P->qt[due] - f) <= 0) due++;
    while (due > 1 && !(P->q[0] & PACE_KEYEV)) { memmove(P->q, P->q + 1, --P->nq * sizeof *P->q); memmove(P->qt, P->qt + 1, P->nq * sizeof *P->qt); due--; }   /* newest wins */
    DWORD v;
    if (due) { v = P->q[0]; memmove(P->q, P->q + 1, --P->nq * sizeof *P->q); memmove(P->qt, P->qt + 1, P->nq * sizeof *P->qt); }
    else { v = P->have && now - P->heard < 500 ? P->cur & ~PACE_KEYEV : 0; P->repeated++; }
    BOOL expl = !P->have || f != P->gen + 1 || v != P->cur;       /* 09 repeats the previous frame's input */
    BYTE m[6] = { 0x09, (BYTE)f };
    DWORD n = 2;
    if (expl) { m[0] = 0x01; memcpy(m + 2, &v, 4); n = 6; }
    rec_add(id, 0, m, n);
    deliver_app(id, 0, m, n);                                     /* the host's game */
    WBuf b = w_begin(M_APP); w_u32(&b, id); w_u32(&b, 0); w_blob(&b, m, n);
    send_out(&b, -1); free(b.p);                                  /* every client, the place's own one included */
    P->cur = v; P->have = TRUE; P->gen = f; P->made++;
    g_slot_last[idx] = f; g_slot_seen[idx] = 1; g_slot_time[idx] = now;
    if (now - P->logged >= 10000) {
        if (P->logged) gl_log("pace: place %d: host frame %lu, client's input from its frame %lu (%ld behind), %lu of %lu frames without new input, %d waiting",
                              idx, f, P->cframe, (long)(f - P->cframe), P->repeated, P->made, P->nq);
        P->logged = now; P->made = P->repeated = 0;
    }
}

/* host, game thread (lock held): its own frame message for g_frame went out: every live place's frame */
static void hp_host_frame(void)
{
    if (!g_pace || g_frame < 1) return;
    DWORD now = GetTickCount();
    for (int p = 0; p < NPEERS; p++) {
        DPID id;
        int idx = hp_place(p, &id, TRUE);
        if (idx > 0) hp_make(idx, id, g_frame, now);
    }
}

/* client: its own frame messages from frame 1 on stay here (the host makes them) */
static BOOL pace_keep_in(DPID to, const BYTE *d, DWORD n)
{
    return g_pace && !S.host && !to && ((n == 2 && d[0] == 0x09) || (n == 6 && d[0] == 0x01)) && g_frame >= 1;
}

/* client: run the ticks a third faster while more than a few frames behind the host, normal again when close */
static void pace_speed(DWORD backlog)
{
    BYTE *game = *(BYTE **)0x5EB4FC;                              /* game object; +0x34 = ms per network frame */
    if (!game || IsBadWritePtr(game + 0x34, 4)) return;
    DWORD *period = (DWORD *)(game + 0x34);
    static DWORD logged;
    if (backlog >= 3 && !g_pace_saved && *period >= 20) {
        g_pace_saved = *period; *period = g_pace_saved * 2 / 3;
        if (GetTickCount() - logged > 5000) { logged = GetTickCount(); gl_log("pace: %lu frames behind the host, catching up", backlog); }
    } else if (backlog <= 1 && g_pace_saved) { *period = g_pace_saved; g_pace_saved = 0; }
}

static void pace_restore(void)
{
    BYTE *game = *(BYTE **)0x5EB4FC;
    if (g_pace_saved && game && !IsBadWritePtr(game + 0x34, 4)) *(DWORD *)(game + 0x34) = g_pace_saved;
    g_pace_saved = 0;
}

/* ---- rollback.c clients: input aimed at a frame ahead ("lead"), so the host uses it exactly at the frame the
 * client already showed it in (prediction). The lead follows the round trip: it grows while inputs come too late
 * (the host's frame for that target does not carry what we sent) and shrinks again after 10 s without a miss. */
static int g_lead;                            /* frames ahead; 0 = off (inputs for the next frame, as before) */
static DWORD g_sent[64], g_sent_f[64];        /* what was sent for target frame t (index t & 63) */
static DWORD g_lead_miss, g_lead_frames, g_lead_clean, g_lead_hold = 750, g_lead_lowered;
void ses_set_lead(int lead) { g_lead = lead < 0 ? 0 : lead > 8 ? 8 : lead; }
int ses_lead(void) { return g_lead; }
BOOL ses_sent_input(DWORD target, DWORD *v)
{
    if (!g_lead || g_sent_f[target & 63] != target) return FALSE;
    *v = g_sent[target & 63];
    return TRUE;
}
static void lead_check(DWORD frame, DWORD echo)
{
    if (!g_lead || g_sent_f[frame & 63] != frame) return;
    if ((g_sent[frame & 63] ^ echo) & 0xFFF) g_lead_miss++;
    if (++g_lead_frames < 25) return;
    if (g_lead_miss) {
        if (g_lead_lowered && g_lead_lowered < 75 && g_lead_hold < 7500) g_lead_hold *= 2;   /* lowering it failed: wait longer next time */
        g_lead_lowered = 0;
        if (g_lead < 8) { g_lead++; gl_log("rollback: input lead %d frames (%lu of the last %lu inputs came too late)", g_lead, g_lead_miss, g_lead_frames); }
        g_lead_clean = 0;
    } else if ((g_lead_clean += g_lead_frames) >= g_lead_hold && g_lead > 1) {
        g_lead--; g_lead_clean = 0; g_lead_lowered = 1;
        gl_log("rollback: input lead %d frames (no late input for %lu s)", g_lead, (unsigned long)(g_lead_hold / 25));
    }
    if (g_lead_lowered) g_lead_lowered += 25;
    g_lead_miss = g_lead_frames = 0;
}

/* lock held: a host-paced client's input for `frame` goes to the host and waits for the host's frame */
static BOOL live_on(DWORD frame)
{
    return g_pace && !S.host && S.open && S.host_peer >= 0 && dyn_on() && frame >= 1 && !g_pace_gave_up &&
           (!g_dropin || (g_handover && frame >= g_handover));
}

/* slots.c, client's game thread: its input for `frame` in a host-paced game: `real` goes to the host, the input
 * is what the host made of it (TRUE); FALSE when not host-paced (or catching up: ses_replay_input) */
BOOL ses_live_input(DWORD frame, DWORD real, DWORD *input)
{
    EnterCriticalSection(&S.lock);
    BOOL on = live_on(frame);
    if (on) {
        WBuf b = w_begin(M_INPUT); w_u32(&b, frame); w_u32(&b, real);
        if (g_lead) { DWORD t = frame + g_lead; w_u32(&b, t); g_sent[t & 63] = real; g_sent_f[t & 63] = t; }   /* rollback.c */
        net_send(S.host_peer, b.p, b.n); free(b.p);
    }
    LeaveCriticalSection(&S.lock);
    if (!on) {
        if (g_pace && g_pace_gave_up && !S.host) { *input = 0; return TRUE; }
        return FALSE;
    }
    DWORD start = GetTickCount();
    for (;;) {
        EnterCriticalSection(&S.lock);
        if (frame < g_nhist) {
            *input = g_hist[frame];
            DWORD backlog = g_nhist - 1 - frame;
            lead_check(frame, *input);
            LeaveCriticalSection(&S.lock);
            pace_speed(backlog);
            return TRUE;
        }
        BOOL gone = !S.open || S.host_peer < 0;
        DWORD have = g_nhist;
        LeaveCriticalSection(&S.lock);
        if (gone || GetTickCount() - start > 15000) {              /* the game's own timeouts end it from here */
            gl_log("pace: no input from the host for frame %lu (have %lu%s), buttons 0 from now on", frame, have, gone ? ", host gone" : "");
            g_pace_gave_up = TRUE;
            *input = 0;
            return TRUE;
        }
        fps_net_wait();                                           /* keep drawing while we wait (60 fps) */
        Sleep(1);
    }
}

/* GTA2_NETLOG=1 (research): every game message sent or received, to gta2-net-<pid>.log in GTA2_TEST_DIR or the
 * game folder: "ms dir from to flags size: hex" */
static void netlog(const char *dir, DPID from, DPID to, DWORD flags, const void *data, DWORD size)
{
    static int on = -1;
    static FILE *f;
    static DWORD t0;
    if (on < 0) {
        char v[8], d[MAX_PATH], p[MAX_PATH];
        on = GetEnvironmentVariableA("GTA2_NETLOG", v, sizeof v) && v[0] == '1';
        if (on) {
            if (!GetEnvironmentVariableA("GTA2_TEST_DIR", d, sizeof d)) lstrcpynA(d, g_game_dir, sizeof d);
            snprintf(p, sizeof p, "%s\\gta2-net-%lu.log", d, GetCurrentProcessId());
            f = fopen(p, "w");
            t0 = GetTickCount();
            if (!f) on = 0;
        }
    }
    if (!on) return;
    fprintf(f, "%lu %s %lX %lX %lX %lu:", (unsigned long)(GetTickCount() - t0), dir, (unsigned long)from, (unsigned long)to,
            (unsigned long)flags, (unsigned long)size);
    const BYTE *b = data;
    for (DWORD i = 0; i < size && i < 256; i++) fprintf(f, " %02X", b[i]);
    fputc('\n', f);
    fflush(f);
}

HRESULT ses_Send(DPID from, DPID to, DWORD flags, const void *data, DWORD size)
{
    if (g_rb_predicting) { gl_log("rollback: game message dropped in a predicted tick (size %lu)", (unsigned long)size); return DP_OK; }
    netlog("send", from, to, flags, data, size);
    EnterCriticalSection(&S.lock);
    if (!S.open) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDOBJECT; }
    Ent *f = find_ent(from);
    if (from && (!f || !f->local)) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDPLAYER; }
    if (to && !find_ent(to)) { LeaveCriticalSection(&S.lock); return DPERR_INVALIDPLAYER; }
    const BYTE *d = data;
    if (S.host && size == 1 && d[0] == 0x08 && !g_started) {      /* the host pressed Start: record from here */
        rec_clear(); g_started = TRUE; g_frame = 0;
        g_pace = dyn_on() && pace_wanted(); hp_reset();           /* before the 08: every client has it first */
        WBuf pb = w_begin(M_PACE); w_u32(&pb, g_pace); send_out(&pb, -1); free(pb.p);
        gl_log("pace: game starts with %s", g_pace ? "host-paced lockstep" : "classic lockstep");
        dyn_start();                                              /* open slots start without a ped */
    }
    if (!to) frame_seen(d, size);                                 /* the host's frames, and a client's own (pace) */
    if (S.host && g_started && !to && ((size == 2 && d[0] == 0x09) || (size == 6 && d[0] == 0x01)))
        dyn_host_frame();                                         /* slot events go out before this frame */
    rec_add(from, to, data, size);
    deliver_app(from, to, data, size);                           /* local players */
    Ent *t = to ? find_ent(to) : NULL;
    if ((!t || !t->local || t->group) && !dropin_keep_in(d, size) && !pace_keep_in(to, d, size)) {   /* and the other machines */
        WBuf b = w_begin(M_APP); w_u32(&b, from); w_u32(&b, to); w_blob(&b, data, size);
        send_out(&b, -1); free(b.p);
    }
    bots_on_send(from, to, data, size);
    if (S.host && g_started && !to && ((size == 2 && d[0] == 0x09) || (size == 6 && d[0] == 0x01)))
        hp_host_frame();                                          /* host-paced: the players' frames, from their input */
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

/* chat.c: an in-game chat line from this machine's player to everyone. Its own message beside the lockstep (the
 * host shows it and passes it on like any session message), never in a frame: it cannot change the game. */
void ses_game_chat(const WCHAR *text)
{
    EnterCriticalSection(&S.lock);
    if (S.open) {
        const WCHAR *name = L"?";
        for (int i = 0; i < S.nent; i++) {
            Ent *e = S.ent[i];
            if (e->local && !e->group && (e->id >> 16) == S.machine && e->shortn && e->shortn[0]) { name = e->shortn; break; }
        }
        WBuf b = w_begin(M_GCHAT); w_wstr(&b, name); w_wstr(&b, text);
        RBuf r = { b.p, b.n, 5, FALSE };
        apply(M_GCHAT, &r, -1);
        send_out(&b, -1); free(b.p);
    }
    LeaveCriticalSection(&S.lock);
}
HRESULT ses_Chat(BOOL w, DPID from, DPID to, const DPCHAT *chat)
{
    if (!chat) return DPERR_INVALIDPARAMS;
    WCHAR *text = app_str(w ? (void *)chat->lpszMessage : (void *)chat->lpszMessageA, w);
    EnterCriticalSection(&S.lock);
    WBuf b = w_begin(M_CHAT); w_u32(&b, from); w_u32(&b, to); w_wstr(&b, text);
    RBuf r = { b.p, b.n, 5, FALSE };
    apply(M_CHAT, &r, -1);                                      /* local players */
    send_out(&b, -1); free(b.p);
    LeaveCriticalSection(&S.lock);
    free(text);
    return DP_OK;
}

/* ---------------------------------------------------------------- Receive: system messages are built in the app's buffer */

static DWORD render(const QMsg *m, BOOL w, BYTE *out)
{
    /* out == NULL: only the size */
    BYTE *p;
    switch (m->sys) {
    case 0:
        if (out) memcpy(out, m->data, m->size);
        return m->size;
    case DPSYS_CREATEPLAYERORGROUP: {
        DWORD need = sizeof(DPMSG_CREATEPLAYERORGROUP) + m->snap.size + out_len(m->snap.shortn, w) + out_len(m->snap.longn, w);
        if (!out) return need;
        DPMSG_CREATEPLAYERORGROUP *c = (void *)out;
        memset(c, 0, sizeof *c);
        p = out + sizeof *c;
        c->dwType = m->sys; c->dwPlayerType = m->snap.group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER;
        c->dpId = m->snap.id; c->dwCurrentPlayers = m->cur;
        if (m->snap.size) { c->lpData = p; memcpy(p, m->snap.data, m->snap.size); p += m->snap.size; }
        c->dwDataSize = m->snap.size;
        c->dpnName.dwSize = sizeof(DPNAME);
        c->dpnName.lpszShortName = out_str(m->snap.shortn, w, &p);
        c->dpnName.lpszLongName = out_str(m->snap.longn, w, &p);
        c->dpIdParent = m->snap.parent; c->dwFlags = m->snap.flags;
        return need;
    }
    case DPSYS_DESTROYPLAYERORGROUP: {
        DWORD need = sizeof(DPMSG_DESTROYPLAYERORGROUP) + m->snap.size + m->snap.lsize + out_len(m->snap.shortn, w) + out_len(m->snap.longn, w);
        if (!out) return need;
        DPMSG_DESTROYPLAYERORGROUP *c = (void *)out;
        memset(c, 0, sizeof *c);
        p = out + sizeof *c;
        c->dwType = m->sys; c->dwPlayerType = m->snap.group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER;
        c->dpId = m->snap.id;
        if (m->snap.lsize) { c->lpLocalData = p; memcpy(p, m->snap.ldata, m->snap.lsize); p += m->snap.lsize; }
        c->dwLocalDataSize = m->snap.lsize;
        if (m->snap.size) { c->lpRemoteData = p; memcpy(p, m->snap.data, m->snap.size); p += m->snap.size; }
        c->dwRemoteDataSize = m->snap.size;
        c->dpnName.dwSize = sizeof(DPNAME);
        c->dpnName.lpszShortName = out_str(m->snap.shortn, w, &p);
        c->dpnName.lpszLongName = out_str(m->snap.longn, w, &p);
        c->dpIdParent = m->snap.parent; c->dwFlags = m->snap.flags;
        return need;
    }
    case DPSYS_SETPLAYERORGROUPDATA: {
        DWORD need = sizeof(DPMSG_SETPLAYERORGROUPDATA) + m->snap.size;
        if (!out) return need;
        DPMSG_SETPLAYERORGROUPDATA *c = (void *)out;
        c->dwType = m->sys; c->dwPlayerType = m->snap.group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER;
        c->dpId = m->snap.id; c->dwDataSize = m->snap.size;
        c->lpData = m->snap.size ? out + sizeof *c : NULL;
        if (m->snap.size) memcpy(out + sizeof *c, m->snap.data, m->snap.size);
        return need;
    }
    case DPSYS_SETPLAYERORGROUPNAME: {
        DWORD need = sizeof(DPMSG_SETPLAYERORGROUPNAME) + out_len(m->snap.shortn, w) + out_len(m->snap.longn, w);
        if (!out) return need;
        DPMSG_SETPLAYERORGROUPNAME *c = (void *)out;
        memset(c, 0, sizeof *c);
        p = out + sizeof *c;
        c->dwType = m->sys; c->dwPlayerType = m->snap.group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER;
        c->dpId = m->snap.id;
        c->dpnName.dwSize = sizeof(DPNAME);
        c->dpnName.lpszShortName = out_str(m->snap.shortn, w, &p);
        c->dpnName.lpszLongName = out_str(m->snap.longn, w, &p);
        return need;
    }
    case DPSYS_SETSESSIONDESC: {
        DWORD need = sizeof(DPMSG_SETSESSIONDESC) + out_len(m->text, w);
        if (!out) return need;
        DPMSG_SETSESSIONDESC *c = (void *)out;
        c->dwType = m->sys;
        p = out + sizeof *c;
        fill_desc_out(&m->desc, m->text, w, &c->dpDesc, &p);
        return need;
    }
    case DPSYS_ADDPLAYERTOGROUP: case DPSYS_DELETEPLAYERFROMGROUP: {
        if (!out) return sizeof(DPMSG_ADDPLAYERTOGROUP);
        DPMSG_ADDPLAYERTOGROUP *c = (void *)out;
        c->dwType = m->sys; c->dpIdGroup = m->a; c->dpIdPlayer = m->b;
        return sizeof *c;
    }
    case DPSYS_CHAT: {
        DWORD need = sizeof(DPMSG_CHAT) + sizeof(DPCHAT) + out_len(m->text, w);
        if (!out) return need;
        DPMSG_CHAT *c = (void *)out;
        DPCHAT *ch = (DPCHAT *)(out + sizeof *c);
        p = (BYTE *)(ch + 1);
        c->dwType = m->sys; c->dwFlags = 0; c->idFromPlayer = m->a;
        Ent *t = m->b ? find_ent(m->b) : NULL;
        c->idToPlayer = (t && t->group) ? 0 : m->b; c->idToGroup = (t && t->group) ? m->b : 0;
        c->lpChat = ch;
        ch->dwSize = sizeof *ch; ch->dwFlags = 0;
        ch->lpszMessage = out_str(m->text, w, &p);
        return need;
    }
    default: {                       /* DPSYS_SESSIONLOST, DPSYS_HOST: only the type */
        if (out) *(DWORD *)out = m->sys;
        return sizeof(DWORD);
    }
    }
}

HRESULT ses_Receive(BOOL w, DPID *from, DPID *to, DWORD flags, void *data, DWORD *size)
{
    if (!size) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    QMsg *prev = NULL, *m = S.qhead;
    for (; m; prev = m, m = m->next) {
        if ((flags & DPRECEIVE_TOPLAYER) && to && m->sys == 0 && m->to != *to) continue;
        if ((flags & DPRECEIVE_FROMPLAYER) && from && m->from != *from) continue;
        break;
    }
    if (!m) { LeaveCriticalSection(&S.lock); return DPERR_NOMESSAGES; }
    DWORD need = render(m, w, NULL);
    if (!data || *size < need) { *size = need; LeaveCriticalSection(&S.lock); return DPERR_BUFFERTOOSMALL; }
    render(m, w, data);
    *size = need;
    if (from) *from = m->from;
    if (to) *to = m->to;
    if (!(flags & DPRECEIVE_PEEK)) netlog(m->sys ? "sys " : "recv", m->from, m->to, flags, data, need);
    if (!(flags & DPRECEIVE_PEEK)) {
        if (m->sys == DPSYS_SETPLAYERORGROUPNAME && !m->snap.group) netnames_set(m->snap.id, m->snap.shortn);   /* GTA2 ignores it: write the name where GTA2 shows it */
        if (prev) prev->next = m->next; else S.qhead = m->next;
        if (S.qtail == m) S.qtail = prev;
        S.qcount--;
        free_msg(m);
    }
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GetMessageCount(DPID player, DWORD *count)
{
    if (!count) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    DWORD n = 0;
    for (QMsg *m = S.qhead; m; m = m->next) if (!player || m->sys || m->to == player) n++;
    *count = n;
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GetCaps(DPCAPS *caps, BOOL player_local)
{
    if (!caps || caps->dwSize < sizeof *caps) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    memset(caps, 0, sizeof *caps);
    caps->dwSize = sizeof *caps;
    caps->dwFlags = DPCAPS_GUARANTEEDSUPPORTED | DPCAPS_GUARANTEEDOPTIMIZED | (S.host ? DPCAPS_ISHOST : 0);
    caps->dwMaxBufferSize = 65536;
    caps->dwMaxPlayers = 64;
    caps->dwHundredBaud = 1000000;
    caps->dwLatency = 20;
    caps->dwMaxLocalPlayers = 16;
    caps->dwHeaderLength = 16;
    caps->dwTimeout = 5000;
    (void)player_local;
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

HRESULT ses_GetFlags(DPID id, BOOL group, DWORD *flags)
{
    if (!flags) return DPERR_INVALIDPARAMS;
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    if (!e || e->group != group) { LeaveCriticalSection(&S.lock); return group ? DPERR_INVALIDGROUP : DPERR_INVALIDPLAYER; }
    *flags = e->flags | (e->local ? DPPLAYER_LOCAL : 0);
    LeaveCriticalSection(&S.lock);
    return DP_OK;
}

BOOL ses_is_local(DPID id)
{
    EnterCriticalSection(&S.lock);
    Ent *e = find_ent(id);
    BOOL r = e && e->local;
    LeaveCriticalSection(&S.lock);
    return r;
}

/* rollback.c: this machine hosts the session; host-paced lockstep is on */
BOOL ses_is_host(void) { return S.host; }
BOOL ses_host_paced(void) { return g_pace; }
/* rollback (fps.c): would the input step for `frame` find the host's frame (no wait)? TRUE when not a waiting client */
BOOL ses_input_ready(DWORD frame)
{
    EnterCriticalSection(&S.lock);
    BOOL wait = live_on(frame) && frame >= g_nhist;
    LeaveCriticalSection(&S.lock);
    return !wait;
}
