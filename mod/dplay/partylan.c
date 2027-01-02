/* The game's side of the party LAN (TwoFly: src/partylan.h). Plain C, no dependencies but ws2_32: the same file goes into every mod.
 *
 * TWOFLY_LAN=<udp port>,<tcp port>,<own address>,<token>: TwoFly's two sockets on 127.0.0.1.
 * TWOFLY_LAN_PID selects socket pinning (mandatory in the new core). GTA2 also verifies ownership and restricts the guest to the selected host.
 * The sockets of the game stay real sockets, on 127.0.0.1 with a port of their own. So select, FIONBIO and WSAAsyncSelect work as always, two
 * games on one PC do not fight over a fixed port, and Windows Firewall has nothing to ask.
 *   UDP: every packet goes to TwoFly with a head: "TFL1", token (8), type (1), source port (2), address (4), destination port (2).
 *   TCP: connect() goes to TwoFly, which first gets token, address and port (14 bytes) and answers 1 when the other side has accepted. */
#include "partylan.h"
#include <iphlpapi.h>
#include <stdlib.h>
#include <string.h>

#define HEAD 21

enum { T_BIND = 1, T_OUT = 2, T_IN = 3, T_LISTEN = 4, T_UNBIND = 5, T_UNLISTEN = 6 };

static SOCKET discovery = INVALID_SOCKET, listener = INVALID_SOCKET;
static struct sockaddr_in g_udp, g_tcp;
static unsigned long g_ip;                                    /* host order */
static unsigned char g_token[8];
static volatile LONG g_state;                                           /* 0 not looked, 1 off, 2 on, 3 blocked */
static CRITICAL_SECTION g_cs;

static DWORD g_pid;
static unsigned long g_target;
static int deny(void) { WSASetLastError(WSAEACCES); return SOCKET_ERROR; }
static int slot(unsigned long ip) { return (ip >> 8) == 0x0a4d00 && (ip & 255) && (ip & 255) != 255; }

static unsigned long field(char **p)
{
    char *start = *p;
    if (*start < '0' || *start > '9') return 0;
    unsigned long v = strtoul(start, p, 10);
    if (**p != ',') return 0;
    ++*p;
    return v;
}

static int config(void)
{
    char v[96], *p = v, mode[16], target[32];
    SetLastError(ERROR_SUCCESS);
    DWORD n = GetEnvironmentVariableA("TWOFLY_LAN", v, sizeof v);
    int absent = !n && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
    char pid[16];
    SetLastError(ERROR_SUCCESS);
    DWORD len = GetEnvironmentVariableA("TWOFLY_LAN_PID", pid, sizeof pid);
    if (absent && !len && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return 1;
    SetEnvironmentVariableA("TWOFLY_LAN_PID", NULL);
    SetEnvironmentVariableA("TWOFLY_LAN", NULL);
    if (!n || n >= sizeof v || !len || len >= sizeof pid || pid[0] == '0') return 3;
    for (DWORD i = 0; i < len; ++i) {
        if (pid[i] < '0' || pid[i] > '9') return 3;
        DWORD digit = pid[i] - '0';
        if (g_pid > (MAXDWORD - digit) / 10) return 3;
        g_pid = g_pid * 10 + digit;
    }
    unsigned long u = field(&p), t = field(&p);
    g_ip = field(&p);
    if (!u || u > 65535 || !t || t > 65535 || !slot(g_ip) || strlen(p) != 16) return 3;
    for (int i = 0; i < 16; i++) {
        char c = p[i];
        int x = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (x < 0) return 3;
        g_token[i / 2] |= (unsigned char)(i % 2 ? x : x << 4);
    }
    SecureZeroMemory(v, sizeof v);
    n = GetEnvironmentVariableA("GTA2_NET_AUTO", mode, sizeof mode);
    if (!n || n >= sizeof mode) return 3;
    if (!_stricmp(mode, "join")) {
        n = GetEnvironmentVariableA("GTA2_NET_JOIN", target, sizeof target);
        if (n <= 12 || n >= sizeof target || strncmp(target, "lan:10.77.0.", 12) || target[12] == '0') return 3;
        unsigned id = 0;
        for (p = target + 12; *p; ++p) {
            if (*p < '0' || *p > '9' || (id = id * 10 + *p - '0') > 254) return 3;
        }
        g_target = 0x0a4d0000 | id;
        if (g_target == g_ip) return 3;
    } else if (_stricmp(mode, "host")) return 3;
    g_udp.sin_family = g_tcp.sin_family = AF_INET;
    g_udp.sin_addr.s_addr = g_tcp.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_udp.sin_port = htons((unsigned short)u); g_tcp.sin_port = htons((unsigned short)t);
    return 2;
}

int pl_on(void)
{
    static volatile LONG once;
    if (!g_state && !InterlockedCompareExchange(&once, 1, 0)) {
        InitializeCriticalSection(&g_cs);
        InterlockedExchange(&g_state, config());
    }
    while (!g_state) Sleep(1);
    return g_state != 1;
}

int pl_ready(void) { return pl_on() && g_state == 2; }
unsigned long pl_target(void) { return pl_ready() ? htonl(g_target) : 0; }
unsigned long pl_ip(void) { return pl_ready() ? htonl(g_ip) : 0; }

void pl_end(void)
{
    if (!pl_on()) return;
    InterlockedExchange(&g_state, 3); /* only a fresh launch may register again */
    SecureZeroMemory(g_token, sizeof g_token);
}

static int is_udp(SOCKET s) { int t = 0, n = sizeof t; return !getsockopt(s, SOL_SOCKET, SO_TYPE, (char *)&t, &n) && t == SOCK_DGRAM; }

static void head(unsigned char *b, int type, unsigned short port, unsigned long ip, unsigned short port2)
{
    memcpy(b, "TFL1", 4); memcpy(b + 4, g_token, 8); b[12] = (unsigned char)type;
    b[13] = (unsigned char)(port >> 8); b[14] = (unsigned char)port;
    b[15] = (unsigned char)(ip >> 24); b[16] = (unsigned char)(ip >> 16); b[17] = (unsigned char)(ip >> 8); b[18] = (unsigned char)ip;
    b[19] = (unsigned char)(port2 >> 8); b[20] = (unsigned char)port2;
}

/* TFL1 accepted streams have no preamble. Only the local process owning BOTH
 * broker endpoints may open them. Remote membership is the broker's responsibility.
 * Do this at setup/accept only, never on a gameplay frame. */

static DWORD tcp_owner(const struct sockaddr_in *local, unsigned short remote)
{
    DWORD size = 0, pid = 0;
    if (GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) != ERROR_INSUFFICIENT_BUFFER) return 0;
    MIB_TCPTABLE_OWNER_PID *rows = malloc(size);
    if (rows && !GetExtendedTcpTable(rows, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0)) {
        for (DWORD i = 0; i < rows->dwNumEntries; ++i) {
            MIB_TCPROW_OWNER_PID *r = &rows->table[i];
            if (r->dwLocalAddr != local->sin_addr.s_addr || r->dwLocalPort != local->sin_port) continue;
            if (remote ? (r->dwState == MIB_TCP_STATE_ESTAB && r->dwRemotePort == remote && r->dwRemoteAddr == g_tcp.sin_addr.s_addr)
                       : r->dwState == MIB_TCP_STATE_LISTEN) { pid = r->dwOwningPid; break; }
        }
    }
    free(rows);
    return pid;
}

static int pin_broker(void)
{
    DWORD size = 0, pid = tcp_owner(&g_tcp, 0);
    if (!pid || g_pid != pid) return 0;
    if (GetExtendedUdpTable(NULL, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) != ERROR_INSUFFICIENT_BUFFER) return 0;
    MIB_UDPTABLE_OWNER_PID *rows = malloc(size);
    int ok = 0;
    if (rows && !GetExtendedUdpTable(rows, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0)) {
        for (DWORD i = 0; i < rows->dwNumEntries; ++i) {
            MIB_UDPROW_OWNER_PID *r = &rows->table[i];
            if (r->dwLocalAddr == g_udp.sin_addr.s_addr && r->dwLocalPort == g_udp.sin_port) {
                ok = r->dwOwningPid == pid;
                if (!ok) break;
            }
        }
    }
    free(rows);
    return ok;
}

int pl_accept_peer(SOCKET s)
{
    if (!pl_on()) return 1;
    struct sockaddr_in peer, local; int n = sizeof peer;
    return pl_ready() && !g_target && g_pid && !getpeername(s, (struct sockaddr *)&peer, &n) &&
        peer.sin_addr.s_addr == g_tcp.sin_addr.s_addr && !getsockname(s, (struct sockaddr *)&local, &n) &&
        tcp_owner(&peer, local.sin_port) == g_pid && tcp_owner(&g_tcp, 0) == g_pid;
}

static int tell(SOCKET s, int type, unsigned short port, unsigned short port2)
{
    unsigned char b[HEAD + sizeof(WSAPROTOCOL_INFOW)];
    int n = HEAD;
    head(b, type, port, 0, port2);
    if (g_pid && (type == T_BIND || type == T_LISTEN)) {
        WSAPROTOCOL_INFOW info = {0};
        if (WSADuplicateSocketW(s, g_pid, &info)) return SOCKET_ERROR;
        memcpy(b + HEAD, &info, sizeof info);
        n += sizeof info;
    }
    SOCKET u = type == T_LISTEN || type == T_UNLISTEN ? socket(AF_INET, SOCK_DGRAM, 0) : s;
    int r = sendto(u, (char *)b, n, 0, (struct sockaddr *)&g_udp, sizeof g_udp);
    if (u != s) closesocket(u);
    return r == n ? 0 : SOCKET_ERROR;
}

static unsigned short real_port(SOCKET s)
{
    struct sockaddr_in a; int n = sizeof a;
    return getsockname(s, (struct sockaddr *)&a, &n) ? 0 : ntohs(a.sin_port);
}

/* One discovery socket and (host only) one TCP listener per launch. No implicit registration. */
int WSAAPI pl_bind(SOCKET s, const struct sockaddr *a, int n)
{
    if (!pl_on()) return bind(s, a, n);
    if (!pl_ready() || !a || n < (int)sizeof(struct sockaddr_in) || a->sa_family != AF_INET) return deny();
    int udp = is_udp(s);
    unsigned short port = ntohs(((const struct sockaddr_in *)a)->sin_port);
    if (udp ? (port != PL_DISCOVERY || !pin_broker()) : (port != PL_GAME_PORT || g_target)) return deny();
    struct sockaddr_in r = { 0 };
    r.sin_family = AF_INET;
    r.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    BOOL exclusive = TRUE;
    if (setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&exclusive, sizeof exclusive)) return SOCKET_ERROR;
    SOCKET *entry = udp ? &discovery : &listener;
    EnterCriticalSection(&g_cs);
    int result = *entry != INVALID_SOCKET ? deny() : bind(s, (struct sockaddr *)&r, sizeof r);
    if (!result) {
        *entry = s;
        if (udp) {
            BOOL off = FALSE; DWORD got = 0;
            WSAIoctl(s, 0x9800000C /* SIO_UDP_CONNRESET */, &off, sizeof off, NULL, 0, &got, NULL, NULL);
            result = tell(s, T_BIND, port, 0);
        }
    }
    LeaveCriticalSection(&g_cs);
    return result;
}

int WSAAPI pl_listen(SOCKET s, int backlog)
{
    if (!pl_on()) return listen(s, backlog);
    if (!pl_ready() || s != listener || discovery == INVALID_SOCKET) return deny();
    struct sockaddr_in a; int n = sizeof a;
    if (listen(s, backlog) || getsockname(s, (struct sockaddr *)&a, &n)) return SOCKET_ERROR;
    return tell(s, T_LISTEN, PL_GAME_PORT, ntohs(a.sin_port));
}

int WSAAPI pl_connect(SOCKET s, const struct sockaddr *a, int n)
{
    if (!pl_on()) return connect(s, a, n);
    const struct sockaddr_in *t = (const struct sockaddr_in *)a;
    if (!pl_ready() || !g_target || !t || n < (int)sizeof *t || t->sin_family != AF_INET || is_udp(s) ||
        ntohl(t->sin_addr.s_addr) != g_target || ntohs(t->sin_port) != PL_GAME_PORT || discovery == INVALID_SOCKET || !pin_broker()) return deny();
    unsigned char b[HEAD]; char yes = 0;
    head(b, 0, 0, g_target, PL_GAME_PORT);
    memmove(b + 12, b + 15, 6);
    DWORD wait = 15000, none = 0;
    if (connect(s, (struct sockaddr *)&g_tcp, sizeof g_tcp) ||
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&wait, sizeof wait)) return SOCKET_ERROR;
    int ok = send(s, (char *)b + 4, 14, 0) == 14 && recv(s, &yes, 1, 0) == 1 && yes == 1;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&none, sizeof none);
    if (ok) return 0;
    WSASetLastError(WSAECONNREFUSED);
    return SOCKET_ERROR;
}

static int allowed(unsigned long ip)
{
    return slot(ip) && ip != g_ip && (!g_target || ip == g_target);
}

int WSAAPI pl_sendto(SOCKET s, const char *d, int n, int flags, const struct sockaddr *to, int tolen)
{
    if (!pl_on()) return sendto(s, d, n, flags, to, tolen);
    const struct sockaddr_in *t = (const struct sockaddr_in *)to;
    if (!pl_ready() || s != discovery || !t || tolen < (int)sizeof *t || t->sin_family != AF_INET ||
        !allowed(ntohl(t->sin_addr.s_addr)) || ntohs(t->sin_port) != PL_DISCOVERY || !d || n < 0 || n > 2048) return deny();
    unsigned char b[HEAD + 2048];
    head(b, T_OUT, PL_DISCOVERY, ntohl(t->sin_addr.s_addr), PL_DISCOVERY);
    memcpy(b + HEAD, d, (size_t)n);
    return sendto(s, (char *)b, n + HEAD, flags, (struct sockaddr *)&g_udp, sizeof g_udp) < 0 ? SOCKET_ERROR : n;
}

int WSAAPI pl_recvfrom(SOCKET s, char *d, int n, int flags, struct sockaddr *from, int *fromlen)
{
    if (!pl_on()) return recvfrom(s, d, n, flags, from, fromlen);
    struct sockaddr_in f; int fl = sizeof f;
    if (!pl_ready() || s != discovery || !d || n < 0 || !from || !fromlen || *fromlen < fl) return deny();
    unsigned char b[HEAD + 2048];
    int r = recvfrom(s, (char *)b, HEAD + (n < 2048 ? n : 2048), flags, (struct sockaddr *)&f, &fl);
    if (r < 0) return r;
    if (r >= HEAD && f.sin_port == g_udp.sin_port && f.sin_addr.s_addr == g_udp.sin_addr.s_addr &&
        !memcmp(b, "TFL1", 4) && !memcmp(b + 4, g_token, 8) && b[12] == T_IN) {
        memcpy(&f.sin_port, b + 13, 2);
        memcpy(&f.sin_addr, b + 15, 4);
        if (allowed(ntohl(f.sin_addr.s_addr)) && ntohs(f.sin_port) == PL_DISCOVERY && !memcmp(b + 13, b + 19, 2)) {
            memcpy(from, &f, sizeof f); *fromlen = sizeof f;
            memcpy(d, b + HEAD, (size_t)(r - HEAD));
            return r - HEAD;
        }
    }
    WSASetLastError(WSAEWOULDBLOCK);
    return SOCKET_ERROR;
}

int WSAAPI pl_getsockname(SOCKET s, struct sockaddr *a, int *n)
{
    int r = getsockname(s, a, n);
    if (!r && pl_ready() && (s == discovery || s == listener)) {
        ((struct sockaddr_in *)a)->sin_port = htons(s == discovery ? PL_DISCOVERY : PL_GAME_PORT);
        ((struct sockaddr_in *)a)->sin_addr.s_addr = htonl(g_ip);
    }
    return r;
}

int WSAAPI pl_closesocket(SOCKET s)
{
    if (pl_ready() && s != INVALID_SOCKET) {
        EnterCriticalSection(&g_cs);
        if (s == listener) {
            tell(s, T_UNLISTEN, PL_GAME_PORT, real_port(s));
            listener = INVALID_SOCKET;
        }
        if (s == discovery) {
            tell(s, T_UNBIND, PL_DISCOVERY, 0);
            discovery = INVALID_SOCKET;
        }
        LeaveCriticalSection(&g_cs);
    }
    return closesocket(s);
}
