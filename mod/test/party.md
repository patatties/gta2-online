# GTA2 LAN PARTY mod contract (0.4.98+, catalogue disabled)

Require identical stable numeric installed mod versions on both sides, minimum 0.4.98. Check the DLL, not just the starter.

The party code stays in the launcher. Each launch has one role, one fresh TFL1 broker session and a
private environment. Set `TWOFLY_LAN` exactly as supplied by the broker (decimal UDP port, decimal TCP
port, decimal host-order virtual IPv4, 16 lowercase hex characters, comma-separated). Never put this
value in arguments, reports or logs. Also pass `TWOFLY_LAN_PID` (decimal Windows PID of the core).
Both absent = ordinary LAN/Steam; malformed or incomplete = blocked, not ordinary LAN.

* HOST: `-N`, `GTA2_NET_AUTO=host`, `GTA2_NET_PROTO=lan`, normal HOST rule variables from README, e.g.
  `GTA2_NET_TYPE=points`, `GTA2_NET_LIMIT=20000`. No password or Steam visibility; settings are volatile.
* JOIN: `-N`, `GTA2_NET_AUTO=join`, `GTA2_NET_PROTO=lan`, `GTA2_NET_JOIN=lan:10.77.0.<host_slot>`.
  A different slot from our own, canonical decimal 1..254, no DNS, port or Steam ID. Failure never
  broadens discovery. Closing an open session requires a fresh launch. No virtual favourites/recent entries.
* Both executable formats use the same DLL contract. Do not pass launch variables to unrelated children.
  Missing broker state must abort the launch, not omit `TWOFLY_LAN`. Do not enable either side separately.

Only virtual UDP 24680 (guest query, host response) and virtual TCP 24688 (guest to host) are needed.
These are not physical ports: each registration uses a real ephemeral loopback socket. The DLL uses exclusive binds and
`WSADuplicateSocketW` to register each socket with the same process that owns both broker endpoints.
The core holds the actual binding. T_UNLISTEN (6) withdraws the listener using its real port, then
T_UNBIND (5) withdraws discovery. Only the broker may connect to the host listener. The broker,
not the game, authenticates the remote sender and controls roster membership. Always call EndLan
on launch failure or process exit; datagram withdrawal alone is best effort. Do not use the unpinned
prototype. Wine socket ownership and duplication need separate proof.

## Focused Windows checks (no game)

From the repo with an i686 llvm-mingw toolchain and a scratch working output, run the following under
the project build/test guards. `party-check.py` uses a local stand-in, not a party service.

```
i686-w64-mingw32-clang -o probe.exe mod/test/party-probe.c mod/dplay/partylan.c mod/dplay/net.c mod/dplay/netauto.c -lwinmm -lws2_32 -liphlpapi
python mod/test/party-check.py probe.exe
python mod/test/party-game.py --formats single game single
```

## Later, with permission only

The last command is a plan unless `--run --stage DIR --broker EXE` is added. Use Python 3.12+ on Windows,
the exclusive PC lock, game-process preflight and test guard. Supply a local test driver running one
real `party::Core` per player against a fake loopback service. Arguments: scratch root, inherited pipe
handle, count. Write the two launch variables as `name=value` lines for each player to this private pipe
and close it. Read `D` on stdin for EndLan of guest three, `Q` to withdraw the rest and exit. Never use
the old file-based spike. Use new `work/tmp/party-game-N` under the project, one clean staged fixture per number:
`1/GTA2/` for the host, `2/GTA2/` and optionally `3/GTA2/` for guests. For `game`, stage a clean mod folder;
for `single`, leave that directory empty and supply the matching `N/GTA2.exe` beside it. Never use player
folders. Use the same candidate in both, swap host and guest builds in a fresh stage and repeat. The driver
uses a checked kill-on-close job, invisible desktop, muted test mode and isolated saves. It requires the
loaded version, party route, host and guest session markers, progress and matching shared checkpoints.
Delete the scratch stage after review, including transient broker files after any interruption.

Separately exercise stale/wrong version, lobby visibility and rule values, late drop-in, disconnect one
broker while the other two continue, and ordinary LAN/Steam controls. Real two-network direct and relay,
launcher flow and Mac checks remain necessary.