/* The party LAN of TwoFly for a game: the same calls as Winsock. Call these instead (net code of our own), or put them in the import table of
 * the game. Without TWOFLY_LAN and TWOFLY_LAN_PID in the environment (a game that TwoFly did not start in a party) every call goes straight to Winsock.
 * With it the game is on 10.77.0.x with the other members, and nothing goes to the real network. See partylan.c. */
#ifndef PARTYLAN_H
#define PARTYLAN_H
#include <winsock2.h>
#ifdef __cplusplus
extern "C" {
#endif
int pl_on(void); /* requested, even when invalid: NEVER fall back to physical LAN */
int pl_ready(void);
void pl_end(void);
int pl_accept_peer(SOCKET s);
unsigned long pl_target(void); /* network order, zero for host */
#define PL_DISCOVERY 24680
#define PL_GAME_PORT 24688 /* virtual only; real TCP port is ephemeral */
unsigned long pl_ip(void);   /* own address, network order; 0 = off */
int WSAAPI pl_bind(SOCKET s, const struct sockaddr *a, int n);
int WSAAPI pl_listen(SOCKET s, int backlog);
int WSAAPI pl_connect(SOCKET s, const struct sockaddr *a, int n);
int WSAAPI pl_sendto(SOCKET s, const char *d, int n, int flags, const struct sockaddr *to, int tolen);
int WSAAPI pl_recvfrom(SOCKET s, char *d, int n, int flags, struct sockaddr *from, int *fromlen);
int WSAAPI pl_getsockname(SOCKET s, struct sockaddr *a, int *n);
int WSAAPI pl_closesocket(SOCKET s);
#ifdef __cplusplus
}
#endif
#endif
