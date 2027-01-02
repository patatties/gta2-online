/* LAN transport for the DirectPlay replacement.
 *
 * - discovery: UDP broadcast on port GTA2_LAN_PORT (SO_REUSEADDR, so several game instances on one PC
 *   all hear it); hosts answer the sender directly.
 * - sessions: one TCP connection per client to the host (reliable, ordered, any message size),
 *   frames are [u32 length][payload].
 * A background thread does all receiving and calls back into dplay.c (net_on_*).
 */
#include "gta2online.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <string.h>
#include <mmsystem.h>
#include "partylan.h"

/* In a LAN PARTY of TwoFly the sockets go to the party's own LAN (partylan.c); otherwise these are Winsock's own calls. */
#define bind        pl_bind
#define listen      pl_listen
#define connect     pl_connect
#define sendto      pl_sendto
#define recvfrom    pl_recvfrom
#define closesocket pl_closesocket

#define MAX_PEERS 16

typedef struct { SOCKET s; BYTE *buf; DWORD len, cap; BOOL used; } Peer;

static SOCKET g_udp = INVALID_SOCKET, g_listen = INVALID_SOCKET;
static Peer g_peers[MAX_PEERS];
static HANDLE g_thread;
static volatile BOOL g_run;
static CRITICAL_SECTION g_send_lock;
static WORD g_tcp_port;

/* GTA2_TEST_SENDCAP=<bytes per second> (test mode only): every session connection behaves like a Steam
 * ISteamNetworkingMessages connection on a slow link, to test the drop-in feed's pacing without Steam: at most
 * SIM_BUF bytes wait per connection (Steam's default send buffer, 512 KB), a message that does not fit is refused
 * and lost (Steam: k_EResultLimitExceeded, "cannot queue any more messages"), the queue goes out at the given rate.
 * GTA2_TEST_LAG=<ms> (test mode only): every message on a session connection goes out that much later (one-way
 * delay, e.g. 60 for a 120 ms round trip), alone or with the send cap. */
#define SIM_BUF (512 * 1024)
static DWORD g_simcap, g_simlag, g_simjit;   /* GTA2_TEST_JITTER=<ms>: each message 0..ms later still (order kept) */
static struct { BYTE *q; DWORD len, cap, last, refused; double credit; } g_sim[MAX_PEERS];

static BOOL sim_queue(int peer, const void *data, DWORD len)
{
    EnterCriticalSection(&g_send_lock);
    BOOL ok = g_sim[peer].len + 8 + len <= SIM_BUF;
    if (ok) {
        DWORD now = timeGetTime() + (g_simjit ? (DWORD)rand() % (g_simjit + 1) : 0);
        if (g_sim[peer].len + 8 + len > g_sim[peer].cap) { g_sim[peer].cap = g_sim[peer].len + 8 + len + 65536; g_sim[peer].q = realloc(g_sim[peer].q, g_sim[peer].cap); }
        memcpy(g_sim[peer].q + g_sim[peer].len, &len, 4);
        memcpy(g_sim[peer].q + g_sim[peer].len + 4, &now, 4);     /* queued at (test lag) */
        memcpy(g_sim[peer].q + g_sim[peer].len + 8, data, len);
        g_sim[peer].len += 8 + len;
    } else if (g_sim[peer].refused++ < 10) gl_log("net: test send cap: connection %d has %lu bytes waiting, a message of %lu bytes is refused (lost)", peer, g_sim[peer].len, len);
    LeaveCriticalSection(&g_send_lock);
    return ok;
}

/* net thread: sends what the rate allows; TRUE while something waits */
static BOOL sim_drain(void)
{
    BOOL waiting = FALSE;
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_send_lock);
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!g_peers[i].used || !g_sim[i].len) { g_sim[i].last = now; g_sim[i].credit = 0; continue; }
        g_sim[i].credit += g_simcap * (double)(now - g_sim[i].last) / 1000.0;
        g_sim[i].last = now;
        if (g_sim[i].credit > g_simcap / 10.0 + 4096) g_sim[i].credit = g_simcap / 10.0 + 4096;
        DWORD at = 0;
        DWORD tnow = timeGetTime();
        while (at + 8 <= g_sim[i].len && g_sim[i].credit > 0) {
            DWORD flen = *(DWORD *)(g_sim[i].q + at), queued = *(DWORD *)(g_sim[i].q + at + 4);
            if (g_simlag && (long)(tnow - queued) < (long)g_simlag) break;   /* not due yet (test lag, jitter) */
            send(g_peers[i].s, (const char *)g_sim[i].q + at, 4, 0);
            send(g_peers[i].s, (const char *)g_sim[i].q + at + 8, (int)flen, 0);
            at += 8 + flen;
            g_sim[i].credit -= 4 + flen;
        }
        memmove(g_sim[i].q, g_sim[i].q + at, g_sim[i].len - at);
        g_sim[i].len -= at;
        if (g_sim[i].len) waiting = TRUE;
    }
    LeaveCriticalSection(&g_send_lock);
    return waiting;
}

WORD net_tcp_port(void) { return g_tcp_port; }

static int add_peer(SOCKET s)
{
    for (int i = 0; i < MAX_PEERS; i++)
        if (!g_peers[i].used) {
            BOOL on = TRUE;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&on, sizeof on);
            int big = 1 << 20;
            setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&big, sizeof big);
            g_peers[i] = (Peer){ s, NULL, 0, 0, TRUE };
            return i;
        }
    closesocket(s);
    return -1;
}

static void drop_peer(int i, BOOL notify)
{
    if (!g_peers[i].used) return;
    if (g_simcap) { EnterCriticalSection(&g_send_lock); g_sim[i].len = 0; g_sim[i].refused = 0; LeaveCriticalSection(&g_send_lock); }
    closesocket(g_peers[i].s);
    free(g_peers[i].buf);
    g_peers[i] = (Peer){ INVALID_SOCKET, NULL, 0, 0, FALSE };
    if (notify) net_on_peer_lost(i);
}

static DWORD WINAPI net_thread(LPVOID unused)
{
    static BYTE udpbuf[65536];
    while (g_run) {
        fd_set rd;
        FD_ZERO(&rd);
        if (g_udp != INVALID_SOCKET) FD_SET(g_udp, &rd);
        if (g_listen != INVALID_SOCKET) FD_SET(g_listen, &rd);
        for (int i = 0; i < MAX_PEERS; i++) if (g_peers[i].used) FD_SET(g_peers[i].s, &rd);
        BOOL simwait = g_simcap && sim_drain();          /* test send cap: the queue goes out at its rate */
        struct timeval tv = { 0, simwait ? 2000 : 50000 };
        if (select(0, &rd, NULL, NULL, &tv) <= 0) { net_on_tick(); continue; }

        if (g_udp != INVALID_SOCKET && FD_ISSET(g_udp, &rd)) {
            struct sockaddr_in from;
            int fl = sizeof from;
            int n = recvfrom(g_udp, (char *)udpbuf, sizeof udpbuf, 0, (struct sockaddr *)&from, &fl);
            if (n > 0) net_on_udp(&from, udpbuf, (DWORD)n);
        }
        if (g_listen != INVALID_SOCKET && FD_ISSET(g_listen, &rd)) {
            SOCKET c = accept(g_listen, NULL, NULL);
            if (c != INVALID_SOCKET && !pl_accept_peer(c)) closesocket(c);
            else if (c != INVALID_SOCKET) {
                int i = add_peer(c);
                if (i >= 0) gl_log("net: peer %d connected", i);
            }
        }
        for (int i = 0; i < MAX_PEERS; i++) {
            Peer *p = &g_peers[i];
            if (!p->used || !FD_ISSET(p->s, &rd)) continue;
            if (p->cap - p->len < 65536) { p->cap = p->cap * 2 + 65536; p->buf = realloc(p->buf, p->cap); }
            int n = recv(p->s, (char *)p->buf + p->len, (int)(p->cap - p->len), 0);
            if (n <= 0) { gl_log("net: peer %d closed", i); drop_peer(i, TRUE); continue; }
            p->len += (DWORD)n;
            for (;;) {                                   /* complete frames */
                if (p->len < 4) break;
                DWORD flen = *(DWORD *)p->buf;
                if (flen > (16u << 20)) { gl_log("net: peer %d bad frame", i); drop_peer(i, TRUE); break; }
                if (p->len < 4 + flen) break;
                net_on_tcp(i, p->buf + 4, flen);
                if (!p->used) break;                     /* dropped by the handler */
                memmove(p->buf, p->buf + 4 + flen, p->len - 4 - flen);
                p->len -= 4 + flen;
            }
        }
        net_on_tick();
    }
    return 0;
}

/* Test runs (GTA2_TEST=1) stay on 127.0.0.1: no firewall question on the user's screen. */
static BOOL loopback_only(void)
{
    char t[4];
    return GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1';
}

/* Test runs can use their own discovery ports (GTA2_TEST_LANPORT=<base>, test mode only), so parallel test runs
   from other folders on this PC never see each other's games. */
static int lan_port(void)
{
    static int base;
    char v[16];
    if (!base) base = loopback_only() && GetEnvironmentVariableA("GTA2_TEST_LANPORT", v, sizeof v) && atoi(v) > 1024 && atoi(v) < 65000
        ? atoi(v) : GTA2_LAN_PORT;
    return base;
}

BOOL net_lan_start(void)
{
    if (g_run) return TRUE;
    if (pl_on() && !pl_ready()) return FALSE;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&g_send_lock);
    char cap[16];
    if (loopback_only() && GetEnvironmentVariableA("GTA2_TEST_SENDCAP", cap, sizeof cap) && atoi(cap) > 0) {
        g_simcap = (DWORD)atoi(cap);
        gl_log("net: test send cap %lu bytes/s, %u KB send buffer per connection (Steam-like)", g_simcap, SIM_BUF >> 10);
    }
    if (loopback_only() && GetEnvironmentVariableA("GTA2_TEST_LAG", cap, sizeof cap) && atoi(cap) > 0) {
        g_simlag = (DWORD)atoi(cap);
        if (!g_simcap) g_simcap = 100u << 20;                    /* the queue only for the delay */
        if (GetEnvironmentVariableA("GTA2_TEST_JITTER", cap, sizeof cap) && atoi(cap) > 0) g_simjit = (DWORD)atoi(cap);
        gl_log("net: test lag: every session message goes out %lu ms late (jitter up to %lu ms more)", g_simlag, g_simjit);
    }
    DWORD bind_ip = loopback_only() ? htonl(INADDR_LOOPBACK) : INADDR_ANY;

    /* discovery: the first free port of GTA2_LAN_PORT..+GTA2_LAN_PORTS-1, so several games on one PC
       each have their own; queries go to all of them */
    g_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    BOOL on = TRUE;
    setsockopt(g_udp, SOL_SOCKET, SO_BROADCAST, (char *)&on, sizeof on);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = bind_ip;
    int port = pl_on() ? PL_DISCOVERY : lan_port();
    int end = port + (pl_on() ? 1 : GTA2_LAN_PORTS);
    for (; port < end; port++) {
        a.sin_port = htons((u_short)port);
        if (!bind(g_udp, (struct sockaddr *)&a, sizeof a)) break;
    }
    if (port == end) goto failed;
    g_tcp_port = 0;
    if (!pl_target()) { /* party guests never register a listener */
        g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        a.sin_port = pl_on() ? htons(PL_GAME_PORT) : 0;
        int al = sizeof a;
        if (bind(g_listen, (struct sockaddr *)&a, sizeof a) || listen(g_listen, 8) ||
            pl_getsockname(g_listen, (struct sockaddr *)&a, &al)) goto failed;
        g_tcp_port = ntohs(a.sin_port);
    }
    g_run = TRUE;
    g_thread = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    if (!g_thread) goto failed;
    gl_log("net: LAN up%s, discovery UDP %d, session TCP %u", pl_on() ? " (LAN PARTY of TwoFly)" : loopback_only() ? " (test: loopback only)" : "", port, g_tcp_port);
    return TRUE;
failed:
    gl_log("net: LAN startup failed (%d)", WSAGetLastError());
    g_run = FALSE;
    if (g_listen != INVALID_SOCKET) closesocket(g_listen);
    if (g_udp != INVALID_SOCKET) closesocket(g_udp);
    g_udp = g_listen = INVALID_SOCKET;
    DeleteCriticalSection(&g_send_lock);
    WSACleanup();
    return FALSE;
}
void net_stop(void)
{
    if (!g_run) return;
    g_run = FALSE;
    if (g_thread && GetCurrentThreadId() != GetThreadId(g_thread)) WaitForSingleObject(g_thread, 2000);
    CloseHandle(g_thread);
    g_thread = NULL;
    for (int i = 0; i < MAX_PEERS; i++) drop_peer(i, FALSE);
    if (g_listen != INVALID_SOCKET) closesocket(g_listen);
    closesocket(g_udp);
    pl_end();
    g_udp = g_listen = INVALID_SOCKET;
}

/* drops all session connections, keeps discovery running */
void net_close_peers(void)
{
    for (int i = 0; i < MAX_PEERS; i++) drop_peer(i, FALSE);
    steam_close_peers();
}

void net_close_peer(int peer)
{
    if (peer >= STEAM_PEER_BASE) { steam_close_peer(peer); return; }
    if (peer >= 0 && peer < MAX_PEERS) drop_peer(peer, FALSE);
}

void net_broadcast(const void *data, DWORD len)
{
    if (pl_on()) return;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    for (int port = lan_port(); port < lan_port() + GTA2_LAN_PORTS; port++) {
        a.sin_port = htons((u_short)port);
        if (!loopback_only()) {
            a.sin_addr.s_addr = INADDR_BROADCAST;
            sendto(g_udp, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
        }
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);     /* other games on this PC, also without a network */
        sendto(g_udp, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
    }
}

void net_send_udp(const struct sockaddr_in *to, const void *data, DWORD len)
{
    sendto(g_udp, data, (int)len, 0, (const struct sockaddr *)to, sizeof *to);
}

int net_connect(DWORD ip, WORD port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = ip;
    if (connect(s, (struct sockaddr *)&a, sizeof a)) {
        if (pl_on()) gl_log("net: LAN PARTY connect failed (%d)", WSAGetLastError());
        else gl_log("net: connect %s:%u failed (%d)", inet_ntoa(a.sin_addr), port, WSAGetLastError());
        closesocket(s);
        return -1;
    }
    return add_peer(s);
}

BOOL net_send(int peer, const void *data, DWORD len)
{
    if (peer >= STEAM_PEER_BASE) return steam_send_peer(peer, data, len);
    if (peer < 0 || peer >= MAX_PEERS || !g_peers[peer].used) return FALSE;
    if (g_simcap) return sim_queue(peer, data, len);
    BYTE one[1024];                                      /* length and data in one packet instead of two */
    EnterCriticalSection(&g_send_lock);
    BOOL ok;
    if (pl_on() && len <= sizeof one - 4) {
        memcpy(one, &len, 4); memcpy(one + 4, data, len);
        ok = send(g_peers[peer].s, (const char *)one, (int)len + 4, 0) == (int)len + 4;
    } else ok = send(g_peers[peer].s, (const char *)&len, 4, 0) == 4 &&
                send(g_peers[peer].s, (const char *)data, (int)len, 0) == (int)len;
    LeaveCriticalSection(&g_send_lock);
    return ok;
}

/* bytes waiting to go to a connection: the drop-in feed sends only while this is small (Steam keeps at most
 * 512 KB per connection and refuses more). LAN: 0, TCP blocks the sender instead of losing anything. */
DWORD net_pending(int peer)
{
    if (peer >= STEAM_PEER_BASE) return steam_pending(peer);
    if (peer < 0 || peer >= MAX_PEERS || !g_simcap) return 0;
    EnterCriticalSection(&g_send_lock);
    DWORD n = g_sim[peer].len;
    LeaveCriticalSection(&g_send_lock);
    return n;
}

/* "find games" straight to one address (a favourite or a typed address: another network, a VPN such as Tailscale
 * or Radmin): every discovery port there, from the game's own discovery socket, so the answer is read as usual */
void net_query_ip(DWORD ip, const void *data, DWORD len)
{
    if (g_udp == INVALID_SOCKET || !ip) return;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ip;
    if (pl_on()) {
        a.sin_port = htons(PL_DISCOVERY);
        sendto(g_udp, data, (int)len, 0, (const struct sockaddr *)&a, sizeof a);
        return;
    }
    for (int port = lan_port(); port < lan_port() + GTA2_LAN_PORTS; port++) {
        a.sin_port = htons((u_short)port);
        sendto(g_udp, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
    }
}

/* GTA2 Manager's Online tab (onlineui.c via session.c): a small UDP socket of its own that asks for games and
 * reads the answers, without the session transport (no listening TCP socket, no discovery port taken) */
static SOCKET g_browse = INVALID_SOCKET;

void net_browse_send(const void *data, DWORD len, const DWORD *ips, int nips)
{
    if (pl_on()) return;
    if (g_browse == INVALID_SOCKET) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        g_browse = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_browse == INVALID_SOCKET) return;
        BOOL on = TRUE;
        setsockopt(g_browse, SOL_SOCKET, SO_BROADCAST, (char *)&on, sizeof on);
        u_long nb = 1;
        ioctlsocket(g_browse, FIONBIO, &nb);
        /* no WSAECONNRESET from "port unreachable" answers to our questions (most discovery ports have nobody
         * listening): without this recvfrom fails on them and the real answers wait for the next round */
        BOOL no_reset = FALSE;
        DWORD got = 0;
        WSAIoctl(g_browse, 0x9800000C /* SIO_UDP_CONNRESET */, &no_reset, sizeof no_reset, NULL, 0, &got, NULL, NULL);
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = loopback_only() ? htonl(INADDR_LOOPBACK) : INADDR_ANY;
        bind(g_browse, (struct sockaddr *)&a, sizeof a);
    }
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    for (int port = lan_port(); port < lan_port() + GTA2_LAN_PORTS; port++) {
        a.sin_port = htons((u_short)port);
        if (!loopback_only()) {
            a.sin_addr.s_addr = INADDR_BROADCAST;
            sendto(g_browse, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
            for (int i = 0; i < nips; i++) {
                if (!ips[i]) continue;
                a.sin_addr.s_addr = ips[i];
                sendto(g_browse, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
            }
        }
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sendto(g_browse, data, (int)len, 0, (struct sockaddr *)&a, sizeof a);
    }
}

/* one waiting answer: its length (0: none) */
int net_browse_recv(struct sockaddr_in *from, BYTE *buf, int cap)
{
    if (g_browse == INVALID_SOCKET) return 0;
    for (int tries = 0; tries < 64; tries++) {   /* skip errors of earlier sends (WSAECONNRESET) */
        int fl = sizeof *from;
        int n = recvfrom(g_browse, (char *)buf, cap, 0, (struct sockaddr *)from, &fl);
        if (n > 0) return n;
        if (n == 0 || WSAGetLastError() == WSAEWOULDBLOCK) return 0;
    }
    return 0;
}

void net_browse_stop(void)
{
    if (g_browse != INVALID_SOCKET) closesocket(g_browse);
    g_browse = INVALID_SOCKET;
}

/* "1.2.3.4" or a host name -> IPv4 address (0: unknown) */
DWORD net_resolve(const char *host)
{
    if (!host || !host[0]) return 0;
    if (pl_on()) {
        char expected[24];
        snprintf(expected, sizeof expected, "10.77.0.%lu", ntohl(pl_target()) & 255UL);
        return !strcmp(host, expected) ? pl_target() : 0; /* no DNS */
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    unsigned long ip = inet_addr(host);
    if (ip != INADDR_NONE) return ip;
    struct addrinfo hints = { 0 }, *res = NULL;
    hints.ai_family = AF_INET;
    DWORD r = 0;
    if (!getaddrinfo(host, NULL, &hints, &res) && res) r = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    if (res) freeaddrinfo(res);
    return r;
}