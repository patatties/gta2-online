/* Native Winsock harness: no game, no network except this PC. */
#include "../dplay/gta2online.h"
#include "../dplay/partylan.h"
#include <stdio.h>
#include <string.h>
/* Link the actual transport and launch parser. Stand-ins for settings and game callbacks. */
static int conn = -1, vol, score;
static volatile LONG received;
void gl_log(const char *fmt, ...) {}
void portreg_set_volatile(void) { vol = 1; }
DWORD portreg_get_dword(const char *key, const char *name, DWORD def) { return !strcmp(name, "protocol_selected") ? 2 : def; }
void portreg_set_value(const char *key, const char *name, DWORD type, const void *data, DWORD size) {
    if (!strcmp(name, "s_limit")) score = *(const DWORD *)data;
}
void portreg_set_own(const char *name, DWORD value) {}
void online_write_protocol(int c) { conn = c; }
BOOL online_map_lookup(const char *v, DWORD *index) { return FALSE; }
void ses_target_set(const char *target) {}
BOOL ses_target_active(void) { return FALSE; }
int ses_target_found(void) { return 0; }
void passui_notice(const WCHAR *title, const WCHAR *text) {}
void net_on_udp(const struct sockaddr_in *from, const BYTE *data, DWORD len) {}
void net_on_tcp(int peer, const BYTE *data, DWORD len) { InterlockedCompareExchange(&received, len == 1 ? data[0] : -1, 0); }
void net_on_peer_lost(int peer) {}
void net_on_tick(void) {}
BOOL steam_send_peer(int peer, const void *data, DWORD len) { return FALSE; }
DWORD steam_pending(int peer) { return 0; }
void steam_close_peer(int peer) {}
void steam_close_peers(void) {}
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(int argc, char **argv)
{
    WSADATA w;
    CHECK(argc == 2 && !WSAStartup(MAKEWORD(2,2), &w));
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    SOCKET u = socket(AF_INET, SOCK_DGRAM, 0);
    if (!strcmp(argv[1], "plain")) {
        netauto_init();
        CHECK(conn == 2 && !vol && !score);
        CHECK(!pl_on() && !pl_bind(u, (struct sockaddr *)&a, sizeof a));
        return pl_closesocket(u);
    }
    if (!strcmp(argv[1], "invalid")) {
        CHECK(pl_on() && !pl_ready());
        a.sin_port = htons(PL_DISCOVERY);
        CHECK(pl_bind(u, (struct sockaddr *)&a, sizeof a) == SOCKET_ERROR);
        return pl_closesocket(u);
    }
    if (!strcmp(argv[1], "owner")) {
        CHECK(pl_ready());
        a.sin_port = htons(PL_DISCOVERY);
        CHECK(pl_bind(u, (struct sockaddr *)&a, sizeof a) == SOCKET_ERROR && WSAGetLastError() == WSAEACCES);
        return pl_closesocket(u);
    }
    if (!strcmp(argv[1], "lobby")) {
        netauto_init();
        CHECK(conn == 0 && vol && score == 20000);
        CHECK(net_lan_start() && net_tcp_port() == PL_GAME_PORT);
        for (int i = 0; i < 300 && !received; i++) Sleep(10);
        CHECK(received == 'y');
        net_stop();
        CHECK(!net_lan_start());
        return 0;
    }
    if (!strcmp(argv[1], "guest")) {
        netauto_init();
        CHECK(conn == 0 && vol && pl_target() == htonl(0x0a4d0001));
        CHECK(net_lan_start() && net_tcp_port() == 0);
        net_query_ip(pl_target(), "q", 1);
        net_stop();
        return 0;
    }
    CHECK(pl_ready());
    a.sin_port = htons(24680);
    CHECK(!pl_bind(u, (struct sockaddr *)&a, sizeof a));
    int n = sizeof a;
    CHECK(!getsockname(u, (struct sockaddr *)&a, &n) && ntohl(a.sin_addr.s_addr) == INADDR_LOOPBACK);
    CHECK(!pl_getsockname(u, (struct sockaddr *)&a, &n) && a.sin_addr.s_addr == pl_ip() && ntohs(a.sin_port) == 24680);
    DWORD ms = 2000;
    setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, (char *)&ms, sizeof ms);
    struct sockaddr_in peer = a;
    peer.sin_addr.s_addr = htonl(0x0a4d0003);
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (!strcmp(argv[1], "join")) {
        CHECK(net_resolve("127.0.0.1") == 0 && net_resolve("10.77.0.1") == pl_target());
        CHECK(pl_sendto(u, "x", 1, 0, (struct sockaddr *)&peer, n) == SOCKET_ERROR);
        peer.sin_addr.s_addr = pl_target();
        CHECK(pl_sendto(u, "q", 1, 0, (struct sockaddr *)&peer, n) == 1);
        char d[8];
        for (int i = 0; i < 4; i++)
            CHECK(pl_recvfrom(u, d, sizeof d, 0, (struct sockaddr *)&peer, &n) == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK);
        CHECK(pl_recvfrom(u, d, sizeof d, 0, (struct sockaddr *)&peer, &n) == 1 && *d == 'a' && peer.sin_addr.s_addr == pl_target());
        peer.sin_port = htons(445);
        CHECK(pl_connect(s, (struct sockaddr *)&peer, n) == SOCKET_ERROR && WSAGetLastError() == WSAEACCES);
        peer.sin_port = htons(PL_GAME_PORT);
        CHECK(!pl_connect(s, (struct sockaddr *)&peer, n));
        CHECK(recv(s, d, sizeof d, 0) == 0);
    } else {
        CHECK(!pl_target());
        a.sin_port = htons(PL_GAME_PORT);
        CHECK(!pl_bind(s, (struct sockaddr *)&a, n) && !pl_listen(s, 4));
    }
    CHECK(!pl_closesocket(s));
    return pl_closesocket(u);
}