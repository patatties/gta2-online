# GTA2 â€“ to-do

Goal: see `goal.md`. Portable folder on Windows 11, multiplayer over **LAN** and **Steam** in the game's
own screens. Rules: only files inside the game folder, no registry, Rockstar files never in git.

## Done (2026-12-04)

- [x] Installer unpacked without running it: `mod/tools/extract-installer.ps1` (InstallShield 7 setup
      launcher: name/path/version/size + data) and `mod/tools/extract-iscab.ps1` (InstallShield 7 cabinet,
      format as documented by unshield). Only the game files go into `dist/GTA2` (no InstallShield engine,
      no DirectX 8.1 redistributable)
- [x] `mod/build.ps1` builds `dist/GTA2` (game files only the first time or with `-Fresh`)
- [x] Own `dplayx.dll` (mod/dplay) loads in gta2.exe and GTA2 Manager (both import DPLAYX by ordinal:
      1 DirectPlayCreate, 5 DirectPlayLobbyCreateW)
- [x] Portable registry: all settings in `gta2-settings.ini` (the game writes HKLM\SOFTWARE\DMA Design Ltd\GTA2\...,
      which normally needs admin rights). Keys under "DMA Design Ltd" never come from the real registry.
      Verified: HKCU/HKLM/VirtualStore unchanged after manager + game runs
- [x] dgVoodoo2 2.87.6 (official GitHub release, downloaded by build.ps1), config = default + overrides
      (no watermark, aspect ratio kept)
- [x] Fix: `data\attract\attr3.rep` missing in Rockstar's release (game stopped after idling in the menu);
      build adds a copy of attr1.rep
- [x] Singleplayer tested: main menu, level 1 plays (windowed, test desktop)
- [x] Test tooling `mod/test/gta2.ps1`: visible test windows that never take focus, mouse or keyboard (started
      through WMI so they get no foreground rights; focus checked for 8 s, stopped if taken), 10% volume on
      every audio session, in-game screenshots (DirectDraw), scripted DirectInput keyboard, windowed forced
      (a fullscreen request stops the test), own gta2-test-settings.ini. -Hidden: invisible desktop
- [x] Crash log in `gta2-online.log` (faults with module+offset and a stack scan)
- [x] GTA2 Manager tidied (mod/dplay/managerui.c, at runtime, exe untouched): Video keeps Resolution,
      Display Mode, Lighting, Gamma, Exploding Scores, Play Movie; hidden: Frame Rate Limiter (stays on),
      renderer/device choice, "Having video problems?/Special Recognition". Audio: 3D Sound hidden.
      Welcome and Control unchanged
- [x] Widescreen resolutions: dgVoodoo ExtraEnumeratedResolutions (desktop + 16:9/21:9) and an in-memory
      patch of GTA2 Manager's exact-4:3 filter (mod/dplay/patches.c, original bytes checked)

## Multiplayer (LAN + Steam)

How GTA2 does network games: GTA2 Manager > Network lists the protocols (IDirectPlay3::EnumConnections),
stores the chosen one as NetworkSEPROTOCOL / USECONNECTION AND STARTS `GTA2.EXE -N`. THE GAME OPENS ITS
OWN "NETWORK GTA2" DIALOG (GAME LIST, JOIN/CREATE, NAME; HOST LOBBY WITH PLAYERS, CHAT, MAP, GAME TYPE,
FRAGS, TIME LIMIT, COPS, GAME SPEED; JOINER LOBBY), USING IDIRECTPLAY3 (UNICODE) WITH ONE GROUP
("GBH GROUP") WHOSE GROUP DATA (288 BYTES) CARRIES THE GAME SETTINGS.

- [X] OWN DIRECTPLAY (MOD/DPLAY/DPLAY.C + SESSION.C): IDIRECTPLAY 1-4 (A/W) AND IDIRECTPLAYLOBBY 1-3,
      SESSIONS, PLAYERS, GROUPS, GROUP/PLAYER DATA, SESSION DESC, CHAT, SYSTEM MESSAGES, MESSAGE QUEUE,
      PLAYER EVENTS. STAR TOPOLOGY VIA THE HOST; DPIDS (MACHINE << 16) | N
- [X] ONLY "LAN" (AND LATER "STEAM") IN PROTOCOLS AVAILABLE; IPX/TCP/MODEM/SERIAL GONE
- [X] GTA2 NEEDS DPSYS_ADDPLAYERTOGROUP FOR ITS OWN PLAYER TOO (FINDS ITS PLAYER SLOT; HOST COUNTS ITSELF,
      OTHERWISE START STAYS DISABLED)
- [X] LAN TRANSPORT (MOD/DPLAY/NET.C): UDP DISCOVERY (EACH GAME ITS OWN PORT 24680-24687, QUERIES GO TO
      ALL, BROADCAST + LOOPBACK), TCP PER CLIENT TO THE HOST. TESTS STAY ON 127.0.0.1 (NO FIREWALL PROMPT)
- [X] WINDOWED MODE ON A 32-BIT DESKTOP: GTA2 ONLY ALLOWED A WINDOW ON A 16-BIT DESKTOP AND OTHERWISE WENT
      FULLSCREEN; GTA2.EXE NOW SEES 16 BIT (GETDEVICECAPS HOOK)
- [X] TESTED (2026-12-04, TWO INSTANCES ON ONE PC, MOD/TEST/LAN2.PS1): GAME FOUND, JOIN, LOBBY ON BOTH,
      SETTINGS SYNCED, CHAT, START, FRAG GAME RUNS ON BOTH WITH TWO PLAYERS, SCRIPTED MOVEMENT, NO FAULTS
- [x] Steam transport (mod/dplay/steam.c, 2026-12-04): "Steam" in Protocols Available when steam_api.dll is
      in the folder and Steam runs; host = friends-only Steam lobby + rich presence; "find games" goes to
      friends in a lobby of this app and to friends whose invite / "Join game" was accepted; session frames
      reliable over ISteamNetworkingMessages (relay, no port forwarding). Player name = Steam name while
      the name is still the default (computer name)
- [x] AppID: 480 (Spacewar). GTA2 has AppID 12180 but was delisted in May 2013 and the user's account
      does not own it (SteamAPI_Init: "ConnectToGlobalUser failed"); friends could not buy it either.
      steam_appid.txt in the folder can override it (then every player needs the same)
- [x] Lower latency (v0.2.0, 2026-12-04): GTA2 waits each frame until every player's packets are in, so delay per message counts. Steam: sends without Nagle delay (k_nSteamNetworkingSend_NoNagle), receive thread checks every 1 ms with a 1 ms Windows timer while a Steam player is connected (was Sleep(1)/Sleep(10) at 15.6 ms resolution). LAN was already event-driven with TCP_NODELAY. LAN 2-instance test passed, Steam host/lobby OK; effect on a real Steam game still to measure
- [ ] **Steam join between two accounts fails (2026-12-05):** the joiner finds the host (`friend in a lobby`) and sends "find games"; the host gets the session but ~11 s later logs `connection to <friend> failed` (Steam's 10 s connect timeout), so no answer reaches the joiner and the list stays empty. Cause found with the v0.2.1 logs: GTA2 Manager (which stays open) also started Steam networking, so each PC had two processes on one Steam account and the friend's connection landed in the host's Manager (timeout 4001). v0.2.3: only gta2.exe starts Steam. Second cause (v0.2.4 log: "message dropped (identity type 8)"): SteamNetworkingMessage_t is packed to 4 bytes in the 32-bit steam_api, the peer identity is at offset 12, not 16, so every received Steam message was dropped. Fixed in v0.2.5; next: user to test host + join
- [x] Discovery fallback: a host also sets rich presence `gta2=host`; a friend playing the app with that value is a target even when Steam hides the lobby (v0.2.1)
- [x] Default player name: a legendary criminal (mod/dplay/names.c), the same for the whole session (GTA2_SESSION_NAME shared by Manager and game), until the player types a name (v0.2.1)
- [ ] Steam join test: needs a second Steam account / a friend (Steam cannot deliver messages to yourself;
      tested on one PC: Steam start, lobby creation, rich presence, Steam name)
- [ ] Steam invite from inside the game (overlay invite dialog), e.g. on a lobby button
- [ ] Test: two PCs on a real LAN (Windows will ask once to allow gta2.exe through the firewall), then Steam with two accounts
- [ ] Full network game (frag/tag/score) without desync
- [x] Desync detector for tests (2026-12-05, mod/dplay/syncprobe.c + mod/test/synccheck.ps1): GTA2_SYNCPROBE=1 logs every 100 game ticks the tick counter, rand() state, player ped positions, car/ped counts and a hash over all car/ped positions; `lan2.ps1 -Sync` / `dropin.ps1 -Sync` compare the processes by tick. LAN 2 instances with keys: in sync (9 checkpoints); `-Nudge 250` (joiner rand changed once): DESYNC reported at tick 300; drop-in: the joiner recomputes ticks 100..900 identical to the host, in sync for 15 checkpoints. `-LanPort` (GTA2_TEST_LANPORT, test mode only) keeps parallel test runs from joining each other's games

## Single exe (2026-12-04)

- [x] `dist\GTA2.exe` (~385 MB): launcher (mod/launcher) + archive of the whole folder (mod/tools/pack.ps1,
      format mod/dplay/pak.h). Writes only the programs to `%TEMP%\GTA2-run` (fixed path so Windows Firewall
      remembers gta2.exe; a second instance at the same time uses `GTA2-run-<pid>`), starts GTA2 Manager (or
      gta2.exe when arguments are given), waits for every game process (job object) and removes the folder
- [x] dplayx.dll (mod/dplay/vfs.c) hooks the file functions of the game modules: data straight from the exe,
      everything written goes to `Documents\My Games\GTA2` (player saves, gta2-settings.ini, log, test\*.log)
- [x] Tested (test mode, own saves folder dist\test-saves): Manager, GTA2 from the Manager, main menu, level 1,
      saves written, two instances at once, cleanup after exit. Existing saves/settings copied once by hand
- [x] Icon: taken from gta2.exe at build time (not stored in the repo)
- [ ] Network game from the single exe (same dplayx.dll; not run yet)
- [x] "Cannot write ...\GTA2-run\d3dimm.dll (error 32)" at every start (user, 2026-12-06): GTA2 Manager had hung
      and was closed by Windows ("stopped interacting"); the error-report copy of it (a 0-thread "gta2 manager.exe"
      child) kept the Manager's DLLs in GTA2-run mapped, while the lock file was free. The launcher now uses its
      own GTA2-run-<pid> when a program still runs from GTA2-run or a file there cannot be written, and the game
      job ends with the launcher (ending "GTA2.exe" in Task Manager no longer leaves the game running without it). Tested: D3DImm.dll in GTA2-test-run held open -> the game ran from GTA2-test-run-<pid>
- [ ] Why GTA2 Manager hung and why four gta2.exe starts after the failed join did nothing (log: only the start
      lines, no intro movie) is not known yet
- [ ] dgVoodooCpl is not in GTA2.exe (its changes would be lost with the temporary folder)
- [x] Single exe: OPTIONS in the main menu started GTA2 Manager with "No language files could be found". Cause:
      with an 8.3 %TEMP% (C:\Users\LONGNA~1\...) gta2.exe runs from C:\Users\LONGNA~1\...\GTA2-run and starts the
      Manager with ShellExecute; the Manager gets the long module path but inherits that current folder, a mixed
      form vfs.c did not recognise (only all-long or all-8.3), so data\*.gxt was not served. vfs.c now converts
      such paths to the long form. Tested: OPTIONS opens the Manager, its GTA2 button starts the game, both use
      the same settings file; the folder build is unchanged

## Drop-in / drop-out (dev branch, 2026-12-05)

GTA2's in-game protocol (captured with `GTA2_NETLOG=1`): lobby ping `02 01 00 ..`; start: host `08`, every player
`03 <30 same bytes> <own index>` + `04`, then `01 00 00 00 00 00`; in game every player sends `09 <frame & 0xFF>`
every frame, or `01 <frame> <..> <buttons> 00` instead when a key changed (lockstep: everyone waits for everyone).
No world state on the wire: pure input lockstep, so a late joiner can recompute the game from the start.

- [x] Drop-out already works: "X has left the game!" and the game goes on
- [x] Open slots (session.c "open slots"): players our layer plays on the host (start ritual, tick on every host
      frame incl. input frames, never a key). Host lobby (lobbyui.c): Start with fewer players than the map, the free
      places become open slots
- [x] Lobby label "Players Required: N" now reads "Max Players: N" (lobbyui.c), since Start works with fewer
      players, even alone (2026-12-05). To test on Windows: host alone, label shows "Max Players", Start works
- [x] Drop-in (session.c "drop-in", behind GTA2_DROPIN=1): host records every game message from Start; a joiner takes
      over a free slot (its machine number = the slot's, so its player gets the slot's id), gets the recording, its
      GTA2 starts and recomputes at full speed (network frame period 1 ms) with its own messages kept in and local
      input blocked (inputgate.c), then the slot hands over at a frame ~1 s ahead. The joiner's EnumGroupPlayers lists
      only the members before its place, the rest follow its own ADDPLAYERTOGROUP (else GTA2 numbered it twice: NULL
      ped crash at 0x433BA0). Proven with the desync detector: in sync for 15 checkpoints incl. the joiner moving
- [x] Drop-in: the joiner's name replaces "Open slot" on the other machines (netnames.c writes it into GTA2's three name copies: NetPlay player table, Player +0x83C, GameSession end-screen names; host end screen shows it, still in sync)
- [ ] Drop-in catch-up screen (2026-12-05, catchup.c): a Steam joiner saw the whole match so far fast-forwarded (that is the recompute from the recording, with sound). While catching up the joiner now sees a black "Joining the game" screen with progress (painted on the DirectDraw back buffer just before Blt/Flip, testmode.c hooks, also outside test mode), the game draws at most 5 times per second (faster recompute) and this program's audio sessions are muted until the handover. JOIN_OK carries the host's frame for the progress. Compiles; still to test: dropin.ps1 -Sync (in sync, screen shown, sound back) and Steam with two accounts
- [x] Drop-in on by default (GTA2_DROPIN=0 turns it off) after 3-player test: in sync for 18 checkpoints
- [x] Drop-in over Steam into a long game failed (user, 2026-12-06, ~3.5 min game, 29658 recorded messages): the
      host sent the whole recording in two bursts, one reliable Steam message per game message, without checking
      the result. ISteamNetworkingMessages keeps at most 512 KB per connection ("Connection already has 524287 bytes
      pending, cannot queue any more messages"): the rest of the recording and the handover were lost, the joiner
      replayed up to the gap and hung; the host waited for it at the handover frame (set 1 s after feeding, not
      after catching up) and dropped it 4 s later. Fixed (session.c dropin_pump, net.c/steam.c net_pending): the
      recording goes in batches (M_RECS, 8 KB, ~13 bytes per game message), only while the connection has under
      64 KB waiting (Steam: GetSessionConnectionInfo pending + unacked reliable bytes), a refused batch is sent
      again; the joiner reports its catch-up frame (M_PROGRESS, 4x/s) and the handover is chosen only when it is
      within 1 s of the host; a joiner without reports for 20 s or not caught up after 3 min is given up (slot open
      again). Joiner: leaves the game (session lost) when the host is silent for 15 s after the feed began, and
      stops waiting 15 s per frame for missing recorded input (that froze the game). Test: GTA2_TEST_SENDCAP=<bytes/s>
      makes LAN connections behave like a Steam connection on a slow link (512 KB buffer, refused = lost);
      GTA2_TEST_FEED_UNPACED=1 runs the old feed for comparison
- [x] Drop-in feed pacing tested (2026-12-06, laptop): `dropin.ps1 -Sync -Wait 150` with GTA2_TEST_SENDCAP=50000 (Steam-like 512 KB buffer, 50 KB/s): 10999 messages / 161 KB fed in 1.9 s in 8 KB batches, the host waited for the joiner's catch-up reports, handover at frame 1854, in sync for 18 checkpoints. The joiner's 15 s "host silent" exit only applies before the handover
- [ ] Drop-in over Steam: user test with two accounts (let the host play a few minutes before the join)
- [x] A player who leaves becomes an open slot again (2026-12-06, dynamic player slots below)
- [x] No sound in the user's game (2026-12-05): test runs of the single exe ran from the same %TEMP%\GTA2-run\gta2.exe and set its session volume to 0%; Windows keeps that per exe path. Test runs now use %TEMP%\GTA2-test-run, and a normal start sets the game's own session back to 100% when it is below 5% or muted
- [x] 60 fps drawing in network games too (2026-12-05, mod/dplay/fps.c): the network part of RunGameFrame runs the same calls in the same order, with blended extra draws between ticks and while the blocking receive waits for the other players (hooks at 0x46278F, 0x462794, 0x40C255); ticks stay at the game's rate (25/s at Normal), no extra draws during drop-in catch-up. LAN 2 instances with keys: 25.0 ticks/s, ~60 draws/s on both, in sync; drop-in: in sync for 14 checkpoints (host waiting 90% of each tick for the joiner, still 60 draws/s)
- [ ] 60 fps in network games over Steam: user test (with latency the ticks come late; blending follows the measured tick interval, up to 2x the frame period)
- [ ] Network tests on one PC must use their own -LanPort (parallel runs saw each other's games)

## Host-paced lockstep (2026-12-06, 0.4.1)

GTA2's classic lockstep waits every frame for every player, so the game ran at the pace of the slowest connection
(LAN test with a 120 ms round trip: 16.4 ticks/s instead of 25, everyone waiting ~1 s per second). Now the host is the
clock (session.c "host-paced lockstep", slots.c read_input_hook, fps.c fps_net_wait): a client sends its input to the
host (M_INPUT) instead of in its own frame, the host makes every live place's frame message from the newest input when
its own frame goes out (key events never lost or repeated; last buttons kept for 500 ms, then 0), and every machine,
the place's own client included, uses that. Fully server-authoritative state sync was rejected: GTA2's world lives
in a closed-source exe. GTA2_HOSTPACE=0 on the host plays classic lockstep; GTA2_TEST_LAG=<ms> (test) delays every
session message one way.

- [x] Host never waits: 120 ms round trip (GTA2_TEST_LAG=60): 25.0 ticks/s on both, client's input 3 frames late, in
      sync 7 checkpoints; same lag classic: 16.4 ticks/s. No lag: in sync 8. Drop-in -Sync: in sync 15; drop-in
      kill + rejoin: in sync 15 + 18; frozen joiner: given up after 10 s without input (host plays on), in sync 15;
      lan2 quit + rejoin: in sync 5 + 16
- [x] A client more than 3 frames behind the host runs its ticks a third faster until it is close again
- [ ] Steam: user test with two accounts (feel of the round-trip input delay over the relay)

## Rollback / prediction (2026-12-07, Peter: "implementeer de rollback-netcode")

Measured first (LAN, 2 instances, tick 40 ms): ExecuteGame 0.5-0.65 ms avg (p95 < 1 ms); one tick writes 0.7-1.0 MB
of pages (36-63 KB of bytes really change). Input (key change sampled -> used): host 39 ms (next tick), client
lag 0: 39 ms, lag 20: 114 ms avg, lag 60: 193 ms avg. Peter's Steam games: his PC hosted, ping 8-14 ms via ams.
mod/dplay/rollback.c saves gta2.exe's own memory only (its .data/.bss, the heap(s) it creates and its VirtualAlloc
blocks, found through hooks in gta2.exe's import table) plus our RB_STATE variables: 11.7 MB, save 0.8 ms,
restore 1.8 ms (only pages that differ are written). Predicted ticks: no sound calls into mss32, no network
sends, no slot events, no sync probe.

- [x] Proof (GTA2_RB_PROOF=<k>, GTA2_RB_PROOF_CLIENT=1 = clients only): every tick k made-up ticks run and are
      undone before the real tick. Both sides k=4: in sync 13 checkpoints; client only k=8 at lag 60: in sync 13
- [x] Late input step (fps.c, GTA2_LATEINPUT: 1 default, 0 off, 2 clients only): the input step right before the
      tick instead of 40 ms earlier, same call order (the first tick of a game has none). Key read -> used, lag 20:
      host 39 -> 0.3 ms, client 99 -> 86 ms; lag 0 client 8 ms. Drop-in, rejoin, 3 players: in sync
- [x] Client prediction (GTA2_ROLLBACK / switch "Instant controls", Network tab since 0.4.53, off by default): M_INPUT
      carries a target frame (client lead D, adapts 1..8 to the late inputs it sees); after each confirmed tick the
      state is saved and P = D + run-ahead (1) ticks are predicted with the own input and the others' last input
      (key events stripped); the next tick restores first. Host: P = 1 (run-ahead only). Cost per tick: host
      ~1.2 ms + 2 ms restore; client lag 60: ~2.7 ms + 2 ms, lag 120 (D 6-7): ~4 ms + 2 ms
- [x] A client waits for the host's frame BEFORE the restore (ses_input_ready, also a drop-in joiner since 0.4.51), so the predicted picture keeps
      being drawn: lag 60/120 back from 25 to 52-55 draws/s
- [x] Tests (LAN, scripted keys, -Sync): prediction lag 0/20/60/120, clients only, drop-in, leave+rejoin,
      3 players: all in sync. Own ped predicted vs confirmed: ~95% exact (lag 60/120); other players 55-80%
- [x] 21 min drop-in run, lag 60, prediction on: 322 checkpoints in sync, 25 ticks/s, memory +4-8 MB, host 51 draws/s
- [x] Jitter (GTA2_TEST_JITTER=<ms>, test mode: each message up to that much later, order kept): lag 40 + jitter 50,
      prediction on: in sync, client lead settles at 6, 55 draws/s; off: in sync
- [x] Enter-car and fire keys in the key script (buttons 010/020 read; a car nearby not verified), lag 60, prediction
      on: in sync, screenshots normal. Other players mispredicted by up to half a block while moving
- [ ] Edge cases on screen (explosions, really in and out of a car,
      dying/respawn)
- [x] 0.4.82: Snapping of mispredicted players (smooth.c, draw only): when a rollback moves another player, the jump is
      spread over ~2 ticks (a draw offset that fades out, rotation too). Snaps at once for big jumps (> 1.5 blocks,
      teleport/respawn), entering/leaving a car (other sprite), a new game, drop-in; never the own player or a car
      you sit in. Bookkeeping lives outside the rolled-back memory, the game state is not touched. GTA2_RB_SMOOTH=0
      measures only (A/B). Log line every 10 s: "rollback: smoothing on ...: corrections, snaps, largest offset,
      draw steps, step change". Drop-in test next to each other, both walking/turning/firing, the joiner's view
      of the host (A = GTA2_RB_SMOOTH=0, B = on): lag 60 largest jump per draw 4768 -> 3260, largest change of
      step between draws 4188 -> 2465, steps changing by more than 1/8 block 28 -> 16; lag 120: 7262 -> 4670,
      6620 -> 3286, 35 -> 26. In sync. Corrections up to ~0.8 block (lag 120) still give some visible steps
      spread over 2 ticks; a longer smear (3-4 ticks) would hide more but lags further behind
- [x] 0.4.83: Better guess of the other players' keys (rbinput.c): gta2.exe zeroes Player+4 after use, so the old guess
      (read after the confirmed tick) predicted other players with no keys pressed at all. Now the last two
      confirmed inputs are kept (outside the rolled-back memory, reset on a new game / other player slot):
      forward/back carried, steering and handbrake only if held in both, one-shot buttons (fire, enter, weapon
      switch, special) only while already held (never a new press, never a made-up release). Client, others
      predicted exactly (lan2, turn + fire keys): lag 60 ~62% -> 84-93% (avg error 1200-1540 -> 170-510),
      lag 120 ~60% -> 79-93% (avg 1680-2450 -> 180-800); host ~62% -> ~97%. GTA2_RB_GUESS=0 old guess, 2 = last
      input as is. Log line "rollback: input guess ..."
- [x] 0.4.84: Sounds at the right time (soundlog.c): a one-shot 2D sound started in a predicted tick now plays at once on
      its own mss32 voice (16 extra 2D handles, gta2's own channel is untouched) and is not started again when the
      confirmed tick reaches it (same entity + sample, a frame or two off or another random variant counts as the
      same). Predicted again on the next ticks -> still one play. Never confirmed -> it just ends, not cut off.
      Loops stay on the confirmed tick. Tests (fire, car enter/leave, explosion every 200 ticks, both players):
      client lag 120: 33 early starts, 32 confirmed and not repeated, 0 started twice, 0 never confirmed (before
      the dedupe: 43 never confirmed), avg 313 ms earlier (max 361); lag 60: 32/32, avg 185 ms (max 202);
      host ~38 ms earlier. In sync. GTA2_RB_SOUND=0 off, GTA2_TEST_SNDLOG=1 one line per decision.
- [ ] Sounds: the 3D sample path (gta2 sets Set3DSound(0), so not used in practice) and streams keep the
      confirmed-tick timing; an early one-shot that is never confirmed plays to its end (a missed shot can be
      heard). Not checked by ear (tests run muted)
- [x] 0.4.55 (Peter: "niet optioneel, schakel hem gewoon in, houd de oude netcode beschikbaar"): rollback is always on,
      no switch in GTA2 Manager. Fallback to the old netcode: "ClassicNetcode"=dword:00000001 in the gta2-online
      section of gta2-settings.ini, or GTA2_ROLLBACK=0 (log: "rollback: off, classic netcode"). The 0.4.50-0.4.53
      "Rollback" setting is ignored. Test modes GTA2_ROLLBACK=2 clients only, 3 host only (mixed games)
- [x] Test events at fixed ticks (gameplay.c g_ok, explo.c g_ctick) are rollback state now: GTA2_TEST_EXPLODE /
      _BURN / _CAR fire on the confirmed tick too, so death, fire and cars can be tested with prediction on
- [x] 0.4.67 (Peter: car radio heard twice as an echo, one copy played on after leaving the car): predicted ticks
      made gta2.exe's mss32 stream calls (radio/music, AIL_open/close/start_stream...). Every predicted tick that
      changed the station closed the real stream and opened + started a new one whose handle the restore lost: on
      a client with lead 3-4 five copies of the radio played, and the next real close freed an already freed
      handle (mss32 crash in the old-behaviour test). Now a predicted tick gets a made-up stream handle (all calls
      on it are no-ops, also from draws), does not close/start/change real streams, and also skips the sample data
      setters (address, type, loop block, 3D info/distances) and AIL_delay. Log: "sound: stream ... opened/closed",
      rollback line "sound calls skipped N (stream opens M), real streams open K". Tests (lag 60, GTA2_TEST_CAR_ALL=1
      = a car next to every player, keys enter/leave twice): one real open per station change, real streams always
      2 (voice + music slot), in sync; drop-in + car: in sync, catch-up stream closed at the handover.
      GTA2_TEST_OLDSTREAMS=1 brings the old behaviour back for comparison. Not checked by ear (tests run muted)
- [x] 0.4.55: the Steam entries are always in "Protocols Available"; when Steam cannot work they read e.g.
      "Steam (everyone) - start Steam first" / "- steam_api.dll missing" (they used to be left out, which looked
      like the mod had no Steam: Peter saw only LAN on 0.4.53, most likely with the Steam client not running)
- [ ] Steam user test with two PCs (feel, other players jumping); prediction for a drop-in joiner only starts after
      its catch-up

## Dynamic player slots (branch dynplayers, 2026-12-06)

Every network game runs with 6 places; a place without a human has no ped. Files: mod/dplay/slots.c (game side),
tick.c (one shared per-tick hook at 0x461937, also used by syncprobe.c), session.c "dynamic slots" (host side),
lobbyui.c "maps for 6". GTA2_DYNSLOTS=0 turns it off (old behaviour: map variants, standing open slots).

- [x] Lobby: the map list shows each map once (its 6-player variant, item data = GTA2's map number); Start with 1..6
      players, the rest become open slots (transport only: the bots tick for GTA2's lockstep, which keeps waiting for
      6 inputs the whole game)
- [x] Slot events (tick, place, empty/occupied) from the host, in-band right before its own frame message for its
      tick T, applied at T+2 in the tick hook on every machine, recorded for drop-in at the same position. Open slots
      empty from tick 0 (sent before the host's 08)
- [x] Empty: weapons like Wasted, the player's own weapon objects back to the pool, Player::Disconnect,
      Ped::Deallocate on ped and corpse, TagGame fugitive/quit flag. Not in the HUD score list; end screen "(QUITTER)"
- [x] Occupied (drop-in handover): the place's PLAYER_PED command (copied while the map script loads) runs again ->
      new ped at the place's start point, cameras, state fields, score/frag values 0, HUD colour. Not the score reset
      0x4B7D50: it registers HUD digit textures again and the next draw crashed
- [x] A joiner's view follows another player while its own place has no ped (Game +0x38/+0x1C, display only)
- [x] A joiner recomputes its place with the place's recorded input (whoever played it before; key events stripped:
      a quitter's Esc+Enter made the re-joiner quit itself) instead of its blocked local input (call at 0x462778)
- [x] Leave: connection lost, PlayerQuit 05, or 4 s without input while the host waits (watchdog, before GTA2's 6 s
      timeout): the bot takes over from the last relayed frame (explicit 01 with buttons 0 first), empty event, place
      free; GiveUp 06 / PlayerQuit 05 never reach the games, the leaver's entity stays as the place's player. A joiner
      takes the lowest free place (a lobby player's place too: it gets that machine number)
- [x] Tests (all background, desync detector): host alone, 6 places: peds only for player 0 ("1:none .. 5:none");
      lan2 host + lobby joiner with keys: in sync; drop-in: ped appears at the agreed tick, in sync 18 checkpoints;
      drop-in joiner killed -> empty at tick 1512 ~0.1 s later, host plays on, new joiner takes the place and
      replays the first joiner's join/input/leave: in sync 26-27 checkpoints; lobby joiner killed/quit + rejoin: in
      sync 17; frozen joiner (suspended): given up after 4 s, no GiveUp; GTA2_DYNSLOTS=0: old drop-in still in sync.
      Test options: dropin.ps1 -Leave kill|quit|freeze -Rejoin, lan2.ps1 -Leave kill|quit -Rejoin
- [ ] The host leaving still ends the game for everyone (vanilla); host migration would need a new host to take over
      the relay, the recording and the bots
- [x] All machines must run the same mod version (an older client ignores M_SLOT and desyncs): version check
      (branch vercheck, 2026-12-06, session.c "mod version check"). M_INFO answers end with "VER1" + the host's
      version (older versions stop reading before it); the game list marks other versions `Host's Game (version
      0.3.0)` / `(older version)`, and Join shows "Other version" (passui_notice, GTA2's dialog style): "... runs
      gta2-online X, you have Y. Everyone needs the same version." + "updates itself the next time you start it" /
      "Install gta2-online X" (other newer, self-update on/off) or "The host needs to update gta2-online". M_JOIN
      ends with "VER1" + the joiner's version (the password hash is now always sent, empty without a password, so
      the version can follow); the host refuses another or a missing version (pre-check clients) with
      DPERR_ACCESSDENIED before the password and any slot (drop-in too), plus its version for the joiner's message;
      an old client returns it to GTA2 like any refusal. Log lines on both sides. Test-only env:
      GTA2_TEST_FAKEVERSION=<x>|old, GTA2_TEST_NOLISTCHECK=1 (exercises the host's check). Tested (hidden, own LAN
      ports): lan2 -Sync in sync, dropin -Sync in sync 14 checkpoints, password.ps1 and password.ps1 -DropIn pass;
      fake 0.2.9 listed "(version 0.3.0)" and refused with the message; fake 0.3.1 and "old" with the list check
      skipped refused by the host
- [ ] Version check over Steam: user test with two accounts (friend's game of another version marked/refused)
- [x] A joiner spawned at its place's start point (0.4.47): now like a respawn, Player::RespawnPlayer 0x4A6050
      (network game: the map's next restart zone, round robin 0x464DA0, map state; Ped::RespawnPed 0x43E140 with
      50 ticks of invulnerability), in make_occupied, the same tick on every machine. GTA2_JOINSPAWN=0: start point.
      Verified: dropin.ps1 -Sync -Third -Leave quit -Rejoin, the same restart zone logged on every machine, all
      joiners in sync (36/36/24 checkpoints). Test hook GTA2_TEST_JOINNEAR=1: joiners spawn next to player 0
- [x] No line when a player joins or leaves a running game (0.4.47): GTA2 never says it (a leaver's player stays in
      the session, played by a bot). slots.c shows "<name> joined the game" / "<name> left the game" as a chat
      notice on every other machine (not while catching up, once per place and tick: rollback-safe). Seen on
      screenshots: host and early joiner "Third joined the game", host and Third "Late left the game"
- [x] Name labels of drop-in players checked on screenshots (0.4.47, GTA2_TEST_JOINNEAR=1): host shows "Late",
      Late shows "Host" and "Third", Third shows "Host" and "Late"; end screens of host and both joiners list
      HOST / LATE / THIRD (0.4.39). An unplayed place between played ones on the end screen does not happen in
      practice: a joiner always takes the lowest free place
- [x] No HUD arrow to players who drop in (the user, 0.4.39): GTA2 makes the arrows to the other players once, at
      the start (Hud::Init 0x4CAC30 -> CreatePlayerArrows 0x4CAAD0: AllocArrow 0x4CA8E0, SetTargetPlayer 0x4820A0,
      colour 0x4C83D0; skipped in tag games). An arrow targets the Player (follows respawns); once the player is not
      in use its target turns to "nothing" for good and the arrow stays allocated, so open slots emptied at tick 0
      and leavers kept dead arrows and later joiners never got one (and leave/rejoin cycles would have filled the
      17-arrow pool: AllocArrow has no full check). slots.c sync_player_arrows (every tick, local HUD only): an
      arrow for every other in-use player with a ped, released for empty places. Log "slots: player N arrow on/off".
      Verified (dropin.ps1 -Sync -Third -Leave quit -Rejoin, own LAN port): host, early joiner, second joiner and
      rejoiner each show arrows to all others in screenshots; all joiners in sync with the host (up to 63 checkpoints)
- [x] Drop-in joiner shown as "Open slot" (name label above the ped, kill messages, end screen; the user, 0.4.34):
      the name arrives while the place is still empty (occupied two ticks later) and netnames.c skipped players not
      in use. netnames_refresh writes the NetPlay name into the label and end screen row whenever the name arrives
      and again when the place gets its ped (slots.c make_occupied), on the host and on every joiner (log
      "netnames: player N label and end screen row N: '<name>'")
- [x] End screen listed every never-played place as "Open slot (QUITTER)" (0.4.39): both GetMaxPlayers calls of the
      network end screen (rows 0x458B9E, values 0x455CAE) end the list after the last place anybody played this
      game; a place played and left keeps "(QUITTER)". Still listed: an unplayed place BETWEEN played ones (rare:
      joiners take the lowest free place)
- [ ] Test helper: movement keys in background drop-in tests (-HostKeys 'up*2000 ...', -JoinKeys 'left*1500') do not
      move the players (the host stays on its start point in every sync log); Esc/Enter do arrive. Needed to test
      kills/frags and kill messages with drop-in players' names (not verified on screen; they read the same name
      buffer as the label, Player +0x83C, which is)
- [ ] The host's player arrow is dark blue (its remap) and hard to see on dark roofs (original GTA2 colours)
- [ ] Steam: user test with two accounts (join, leave, rejoin over the relay)
- [x] 2026-12-06 user test (Steam, same account rejoining): a second rejoin crashed the joiner at 0x416B83 while it
      replayed the previous player's leave of its own place (the sound listener read the camera's deallocated ped;
      slots.c now clears both cameras' ped when a place empties), and a new game on the same Steam connection got a
      second slot while the crashed one's slot was still fed: both were handed over and the host froze waiting for the
      dead place (session.c: a join on a connection still in the game lets the old game go first). dropin.ps1
      -Leave quit -Rejoin -Sync: no crash, in sync. User test over Steam still open.

## Release for your own GTA2 (2026-12-05)

- [x] dist\gta2-online-<version>.zip (build step 7): dplayx.dll, steam_api.dll, install.cmd/.ps1 (checks gta2.exe 9.6 by SHA-256, downloads dgVoodoo2 2.87.6 with a pinned SHA-256, writes dgVoodoo.conf, adds attr3.rep, backups as *.gta2online-backup), uninstall.cmd/.ps1, readme; tested on a bare Rockstar folder: install, level 1 runs, uninstall restores
- [x] README rewritten for GitHub visitors (features, install on your own GTA2, playing online, problems, build)
- [x] mod\release.ps1: builds, uploads the zip as public release v<version>, then release-full.ps1 (first: v0.3.0)

## From the user's programming rules (2026-12-05, see CLAUDE.md)

- [x] Mod version small in the game's main menu (GTA2 Manager has it already): "GTA2 V9.6   GTA2 ONLINE 0.3.0"
      at the bottom of the start page, the game's own format string swapped in memory (patches.c; upper case:
      the menu font has no lower case or "-"). Tested folder build + single exe (-Hidden)
- [x] Public mod auto-updates at start (2026-12-05, mod/dplay/update.c): GTA2 Manager (or gta2.exe started on its own; GTA2_UPDATE_CHECKED keeps the game the Manager starts from checking again; a lock file keeps two processes apart) asks api.github.com for the latest release in a background thread, downloads gta2-online-<version>.zip, checks GitHub's SHA-256 digest, every entry's CRC (own inflate, no extra DLLs) and the marker GTA2ONLINE-VERSION=<version> in its dplayx.dll, then swaps in the changed files (loaded DLLs renamed to *.<pid>.gta2online-old, deleted at a later start; rollback on failure). Takes effect at the next start; GTA2 Manager's version label shows "next start: x", Improvements tab has an "Updates itself" row. Off: `no-update` file, GTA2_NOUPDATE=1, test mode (unless GTA2_UPDATE_URL points at a test server), the one-file GTA2.exe, and dist\GTA2 (build.ps1 writes no-update there). Tested with a local server: update + next start, bad digest, no digest, wrong-version zip, corrupted/truncated zips, offline, lock, opt-outs, single exe; plus a read-only check against the real v0.3.0 release (https, redirect, digest OK, rejected for lacking the marker)
- [x] One-file GTA2.exe updates itself at start (2026-12-06, mod/launcher/launcher.c + mod/dplay/updcore.c, shared
      with update.c): the launcher asks GitHub for the public repo's releases (pre-releases too), downloads a newer
      gta2-online-<version>.zip (checks: GitHub SHA-256 digest, CRCs, version marker in dplayx.dll), keeps its
      dplayx.dll + steam_api.dll in Documents\My Games\GTA2\update\<version> and puts them over the run folder's
      before the game starts: applied at once, offline too once kept. Window "Updating GTA2 Online to x" during the
      download; 4 s API timeout, then the game starts as it is. Rockstar's files never come from the internet.
      mod\release-full.ps1 publishes every new version as public release v<version> (mod zip only; since
      2026-12-08 no longer a pre-release, so the folder mod (update.c) follows every version too).
      Off: no-update file in Documents\My Games\GTA2, GTA2_NOUPDATE=1, test mode unless GTA2_UPDATE_URL. Log:
      Documents\My Games\GTA2\update\update.log. Never mid-game: only at launcher start or via the button.
- [x] "Install update <version>" button at the bottom left of GTA2 Manager (user's wish, 2026-12-06): appears when a
      newer version is ready (folder mod: installed by update.c; GTA2.exe: GTA2 Manager looks again every 15 min,
      1 min after a failed start check). It closes GTA2 Manager and starts again with the new version (GTA2.exe: the
      file gta2-restart in the run folder makes the launcher start itself again)
      Tested 0.4.38 on the laptop (local test server, fake 9.9.9 zip): download + apply (game and Manager log
      9.9.9, "On (updated to 9.9.9)"), wrong digest not applied (game starts on its own version), refused port
      2 s / silent server 4 s then start ("no answer"; the 4 s are now one deadline for the launcher, WinHTTP's
      separate timeouts had made it 8 s), no-update file -> Off, kept 9.9.9 applied offline and not downloaded
      again, Manager shows "Install update 9.9.9" after GTA2_TEST_UPDATE_WAIT, pressing it closes the Manager and
      the restarted GTA2.exe runs 9.9.9; lan2 -Sync in sync after the change.
- [x] 0.4.40: version-only release, so the user sees a 0.4.39 GTA2.exe update itself (2026-12-06)
- [x] 0.4.41: GTA2 Manager's update button is always there (user's wish, 2026-12-06): "Check for updates" (one
      look now), "Checking...", "Up to date", "Updates off", or "Install update <version>"; our version stays next to it
- [x] 0.4.42: README, package README and the Improvements tab describe the self-update and the update button (user's wish: keep READMEs and Improvements tab up to date with new features)
- [x] 0.4.46: update button downloads with a progress bar (0-100%) in its place, then GTA2 Manager closes and the
      new version starts (user's wish, 2026-12-06); GTA2 Manager's 15-minute look no longer downloads, it only finds
      ("Install update x"). GTA2.exe rewrites itself in place with the new dplayx.dll/steam_api.dll (rewrite_exe:
      GTA2.exe.gta2online-new, read back and checked, then swapped in by renaming; the old one is deleted at a later
      start); its version is the marker in its own dplayx.dll. Read-only folder: runs from the cache as before.
      GTA2_UPDATE_INPLACE=0 turns the rewrite off (tests)
- [ ] Updates of the launcher itself, dgVoodoo or Rockstar's files cannot reach an existing GTA2.exe (only
      dplayx.dll and steam_api.dll are updated); a new launcher needs the new exe from OneDrive
- [ ] Auto-update: installs of v0.3.0 and older have no updater; players must install the first release with update.c by hand once (say so in its release notes)
- [x] Test helper: background (invisible desktop, volume 0) by default in gta2.ps1/lan2/dropin/bots; `-Visible` only on request
- [ ] Game passwords: optional password per network game (host sets it, list shows it as protected, joiner is asked; LAN, Steam and drop-in) (sub-agent building)
- [x] Dynamic players: join and leave any time without AFK placeholder peds, player limit not bound to the map variant (2026-12-06, see "Dynamic player slots")
- [x] 60 fps drawing in network games too (fps.c net_run_frame, extra frames also while waiting for other players; LAN 25 ticks/s with ~60 draws/s, in sync incl. drop-in)
- [x] Lobby browser (branch lobbybrowser, 2026-12-05): GTA2 Manager > Network lists "Steam (everyone)" (old
      "Steam" GUID, so the default is public) and "Steam (friends only)" (new GUID). Hosting creates a public or
      friends-only Steam lobby whose data (game, ver, host, name, hostname, inst, app, flags, players, cur, max,
      open, state, map, mode) follows the game every second; the lobby is joinable while the game can take a
      player (lobby, or running with a free open slot). Both Steam protocols look for games the same way:
      Steam's public lobby list every 3 s (filters game=gta2-online, ver=<mod version>, worldwide), each lobby
      listed straight from its data and its host asked "find games" like a friend; plus friends' games as
      before. Steam entries in "Network GTA2" show players, map and "running" (`Host's Game  1/5 running,
      Downtown 5Player`); LAN entries unchanged. M_INFO answers carry the same details (older versions ignore
      them). Tested on one PC/account (hidden): public lobby with data, second instance finds and lists it
      (lobby and running with 4 open slots), friends-only lobby not listed, LAN 2-instance test still passes
- [x] GTA2 Manager > "Online" tab (user's wish, 2026-12-11, mod/dplay/onlineui.c + netauto.c): host and join
      straight from the launcher. Host: connection, name, map, game type, frags/points, time limit, speed, bots,
      cops, password; written where GTA2 keeps its host lobby choices (Network\map_index, game_type, f_limit,
      s_limit, game_time_limit, game_speed, police; our Bots), protocol written as the Network tab does, then
      "gta2.exe -N" with GTA2_NET_AUTO=host: netauto.c presses Create. Join: list of LAN games found by the Manager
      (own UDP socket, ses_browse_lan), favourites (Favorite1..20 = "<target>|<name>", target lan:<ip/name> or
      steam:<id>) and recent games (Recent1..8, written on every join); Join starts the game with
      GTA2_NET_JOIN=<target>: the game list shows only that host's games (a typed address is asked directly, so
      VPNs work) and the first is joined; not found in 20 s: a notice and the full list. "All games..." = the
      Network tab's Start Network Game
- [ ] Online tab: user test (host + join from the Manager on two PCs, LAN and Steam; favourite by address over a VPN)
- [ ] Lobby browser: user test with two Steam accounts (public game found by a non-friend, join, drop-in into
      a running public game; friends-only game not visible to a non-friend)
- [x] Game password (branch gamepass, 2026-12-05, mod/dplay/passui.c + session.c): GTA2 has no password support
      (it opens sessions without one), so "Network GTA2" gets a "Password" field under Name at runtime (system
      font and edit style of the dialog, game list page only). Create: the game gets that password (empty = none).
      Password games stay listed (LAN and Steam), marked "Name (password)"; lobby data key `pass`=1 (plus the old
      flag in `flags`). Join on such a game opens a small "Password" dialog (Join / Cancel; a password already in
      the Password field is tried first); a wrong one is refused by the host ("Wrong password for ... Try again."),
      Cancel = no join, GTA2 stays on its list. The JOIN carries only SHA-256(tag | session instance GUID |
      password); the host checks it before any slot is taken, so drop-in needs it too (before, the drop-in path
      skipped the check). The password is never in the log, settings or lobby data. Tested (hidden, own LAN
      ports, mod/test/password.ps1): listed marked, wrong refused + asked again, right joins, field join, cancel;
      drop-in into a running password game: wrong refused, right takes the open slot and catches up; Steam
      (everyone) host with password: second instance lists it marked
- [ ] Game password over Steam: user test with two accounts (wrong/right password, drop-in into a running
      password game)

## Open from 2026-12-06 (development paused by the user)

- [ ] Public release 0.4.0 (dynamic players, lobby browser, passwords, version check, 60 fps in MP, menu version, auto-update) after the Steam drop-in fix; release notes: 0.3.0 users update by hand once
- [x] Tests on a second PC (laptop, 2026-12-06): build.ps1 finds llvm-mingw through LLVM_MINGW without failing on a
      missing drive; the test helper waits up to 10 s for a dialog window (slow first start); in test mode GTA2
      Manager's ShellExecute of gta2.exe was refused on the invisible desktop (SE_ERR_ACCESSDENIED), testmode.c now
      logs it and starts the game with CreateProcess instead
- [x] Smoother textures (2026-12-06, mod/dplay/texup.c): every texture d3ddll uploads is scaled up with Scale2x (EPX)
      twice (4x; 128x128 textures 2x: 4x of those, 512x512, made the lights draw wrong) before it reaches the card.
      CreateSurface makes texture surfaces bigger, Lock hands d3ddll a buffer of the original size, Unlock scales it
      into the real surface; only original colours (transparency stays exact). ~20 us per upload, +80 MB address
      space. 1080p before/after: sharper instead of bilinear-blurred, no stair steps; noisy tiles look a bit blockier
- [x] GTA2 Manager > Video > "gta2-online" box with switches "60 fps drawing" and "Smoother textures" (user,
      2026-12-06: some players want the original): Smooth60fps / SmoothTextures in our key of the settings file,
      on by default, saved at once, used by the next game start. GTA2_FPS / GTA2_TEXTURES still override for tests.
      Test helper: gta2.ps1 press (BM_CLICK on a control in any page)
- [ ] Smoother textures: try an xBR-style scaler that blends edges (smoother than Scale2x) and compare with the user

## To do – other

- [x] 0.4.88 Starting from other launchers (TwoFly, tracker issue gta2): host settings for one start as
      GTA2_NET_NAME/MAP/TYPE/LIMIT/TIME/SPEED/COPS/BOTS/PROTO/WHO next to GTA2_NET_AUTO (netauto.c, written like the
      Online tab writes them), and `GTA2.exe --update-only` (launcher: self-update, then exit 0/1/2, no message boxes,
      one line in update.log). Documented in README.md

- [ ] Fullscreen widescreen: user to try (1920x1080, 3440x1440); HUD/view OK? (HUD: height / 480 since 0.4.26/0.4.30)
- [x] Peds and cars popped in and out at the edges on ultrawide / zoomed out: spawning and removal follow the game
      camera's 4:3 rectangle. That rectangle (and the scripts' on-screen check) now grows with the view, the ped
      limits with its area (mod/dplay/zoom.c, simulation range); network games use one fixed size (x 2.5, y 1.4),
      LAN sync test in sync. User to check on 3440x1440, single player and network
- [x] Traffic density on wide views: the 16-car traffic limit (all players together) now grows with the range
      (16 x area, at most 40; network games 40), zoom.c. Peter saw empty streets after racing into a new area.
      Single player 21:9: 27-40 traffic cars instead of 16; LAN test in sync. User to check traffic after a fast drive
- [x] A city that stays (2026-12-06, mod/dplay/persist.c): cars the game would remove off screen (traffic, empty
      cars, wrecks) become an uncounted car kind and are kept, up to 80, the farthest goes first; pedestrians and
      bodies on foot keep their off-screen counter below the game's limit and no longer count against the
      pedestrian limit (zoom.c adds them), the farthest go when fewer than 24 of the 200 ped places are free.
      Same on every machine (tick hook, game state only). User to check how it feels; possible next steps: keep
      driving traffic parked (AI off) far away, objects/blood/burnt-out marks
- [x] Police from afar (2026-12-06, mod/dplay/police.c): pursuit crews, SWAT, ambulances, fire engines and cop cars
      called by cops spawn 12 (8 for ambulance / fire) blocks outside every view instead of at its edge; patrol cop
      cars and roadblocks come from a second traffic pass 17 blocks out (the normal pass makes no police); police and
      roadblock cars count as seen within 24 blocks; police search for threats in a 2x larger square (0.4.6: 4/3, see below)
- [x] Spawn & aggro inventory (2026-12-06, 0.4.6, police.c): chasing cars that fell behind are put back 8 blocks
      out instead of just past the screen edge (SnapCarToGreenArrow); buses start at a stop just outside the picture
      instead of one on screen; army tanks / APCs / jeeps only from the far traffic pass; police aggro view fixed to
      1920x1080 at the original zoom (IsSpriteInView in the target search) for everyone. Checked and left alone:
      weapon / object generators (no distance rule), trains (always kept), crime reports (only in view), 1-star decay.
      0.4.7: cars that gang members call for come from 8 blocks out too (Ped 0x43C87D / 0x43CA13)
- [x] Chase pressure without anything appearing in sight (2026-12-06, 0.4.24, police.c, 2027 gameplay): a chasing car
      that fell behind comes back in front of the player or on a street beside their route, just outside the largest
      picture anyone could have (21:9 at zoom-out 2.0; closer and every 50-100 ticks by wanted level); three police
      crews at 3-4 stars; roadblocks on the side the player drives towards. Every police / emergency / gang placement
      is outside every player's largest picture, never "just past the edge" (test check "placed in sight" = 0).
      Note: the game turns police off in network games (bSkip_police 0x5EAD5E = 1); cops online would be a new option
- [x] Traffic jams around a waiting player (2026-12-07, persist.c, user report): kept traffic cars were not counted, so
      the game kept adding traffic. Traffic now also goes once 5 blocks outside every largest picture (kept cars: 0).
- [x] Empty cars and wrecks despawn again (2026-12-06, persist.c, user's wish): as in the original, but only 5 blocks
      outside every player's largest picture (police_seen_by_any), single player and network; test check "in sight" = 0.
- [x] Police pressure low on wide screens (Industrial most of all) (2026-12-06, police.c): a chasing car that fell
      behind was almost never put back (3500 failed tries in 3 minutes on 21:9): the game searches only a few blocks
      from the player (its search raises z by one per block and stops above 7). Now placed
      behind or beside the player just outside the largest picture, retry after a second. A wanted player is "seen"
      across the whole picture, not only the 1080p middle, so the chase no longer fades while cops are in view.
- [ ] Windowed mode stays 640x480 whatever resolution is chosen: gta2.exe calls Vid_SetMode(-2) with the
      window size, Dmavideo fails for anything but 640x480 and the game falls back to 640x480 (and to
      fullscreen when that fails too: that is how start_mode once flipped to 1). Find out why (Dmavideo
      Vid_SetMode windowed path) or check on the real desktop
- [x] Intro movie crashed (binkw32.dll+E7C8, user's fullscreen 1920x1080, 2026-12-04): Bink draws into the
      DirectDraw primary surface and centered the movie with the desktop size from GetSystemMetrics/
      GetDeviceCaps (3440x1440), past the end of the 1920x1080 surface. Bink now gets the primary surface's
      size and depth (mod/dplay/bink.c). Window: movie plays, right colors. Fullscreen: works (user, 2026-12-04; frame kept inside the screen in BinkBufferLock)
- [ ] Check fullscreen play with dgVoodoo on the user's screen (resolution, aspect, mouse)
- [ ] Decide what `gta2 manager.exe` / `gta2.exe` start defaults should be in a fresh folder
      (fullscreen, resolution, language)
- [ ] Single-file release / patch release like FIFA 98 (later)
- [x] GTA2 Manager > "Improvements" tab (2026-12-05, mod/dplay/improvements.c): last page of the sheet, added at
      runtime (in-memory template, PSM_ADDPAGE). Lists what this mod adds to GTA2, grouped, with the status
      gta2.exe will have (60 fps from GTA2_FPS, drop-in from GTA2_DROPIN, Steam running, single exe or folder,
      widescreen patches); a selected line shows a short explanation. Read-only. Tested on the hidden desktop:
      folder build and GTA2.exe, other tabs unchanged, Quit and GTA2 work from the new tab

## 2027 edition (2026-12-06): GTA2 as you remember it

Looks like GTA2, plays smooth, big and great. Research of the whole game logic (decompilation, 9.6f addresses) gave
this roadmap. Phase 1 is local only (drawing, sound, input: lockstep-safe). Phase 2 changes the simulation, behind one
"2027 gameplay" switch (off in demo replays; network games must use the host's value on every machine).

- [x] Xbox controller (XInput, mod/dplay/pad.c): ORed into get_input_bits 0x45FD10 (entry detour), so single player
      and network games get it as normal control bits. On foot the ped walks where the left stick points (turns
      towards it without overshoot, then walks), right stick aims; in a car RT/LT gas/brake, analog steering pulsed
      through the digital bit. Rumble on damage, crashes, explosion. Menus: d-pad/stick = arrows, A = Enter,
      B = Escape (keyboard state injected in inputgate.c); Start = Escape in game. Tested with the test pad file
      (menus, walking 4 directions, aiming). To test with a real pad: driving feel, rumble strength, Start/pause
- [x] Crash shake (zoom.c, view camera): removed again in 0.4.16 with the look-ahead (the camera is as it was)
- [x] 2027 gameplay: busier streets, ped limits (zoom.c: peds per screen, dummy peds) x 1.35. LAN in sync
- [x] (checked, left as is) Sound: output is already 22 kHz stereo (OpenDigitalDriver always opens 2 channels; the "mono" flag is a
      Miles preference only); pan table clamps to 10..117: full pan is a small gain, low priority
- [x] Camera look-ahead: removed in 0.4.16. The user: the camera looked too far ahead in a car, keep the camera as
      it was. Also suspected for a crash he had when stopping a car (zoom back in): it grew single player's
      simulation range x 1.3. Not reproduced after the removal: drive / brake / stand still x 6 with a spawned car
      (GTA2_TEST_CAR=<model + 1>, test mode), no fault, 60 draws/s. Needs the user's log if it happens again
- [x] HUD, exploding scores, arrows interpolated per draw (0.4.80; arrows already per frame since 0.4.26, arrows.c)
- [x] 60 fps leftovers found in reG2 (0.4.80, perdraw.c + fps.c): (1) the light transition (ambient fade step 0x46C1A0,
      called from the map draw at 0x47213A) and the exploding scores' pull towards the screen middle (in their draw
      0x4B94B0) stepped once per DRAWN frame, so twice as fast at 60 fps: now once per tick. (2) Exploding scores
      (call 0x45A614 -> perdraw.c scores_draw, own draw with the game's sprite call 0x4CBA50): position, spread, size
      and fade blended between ticks; middle-half band, digit offsets and "on screen" test for the real screen (the
      original's 640x480 numbers pulled scores to the top left and hid them past x 640 on HD screens), digits at the
      HUD's scale. (3) Vsync frame pacing (fps.c due_in): with vsync and a known refresh rate every picture stays N =
      refresh / 60 refreshes (rounded down, min 1: 144 Hz -> 72 fps), the blend taken for the moment the flip shows
      it; stats line "fps: vsync ... pictures shown that long X, other Y". GTA2_PERDRAW=0 for A/B; test mode
      GTA2_TEST_SCORE=<n> pushes a score above the player every n ticks
- [ ] Test point for the user (0.4.80): score pop-ups fly out round the player at 60 fps (not top left, not too fast);
      on a 120/144 Hz screen with vsync: motion even (log "fps: vsync ... pictures shown that long X, other Y")
- [x] Light glow: headlights and explosions (explo.c draws both: fire lights, headlight beams)
- [x] Lower input lag (single player, fps.c): the pending input step runs right before ExecuteGame instead of right
      after the draw (same calls, same order), so a key pressed while waiting for the tick counts a tick sooner
- [x] "2027 gameplay" switch (mod/dplay/gameplay.c, GTA2 Manager Video tab, setting Gameplay2027, default on): cars
      slide longer (ground damping sideways 0.90 -> 0.94, spin 0.88 -> 0.91, via the pushes in 0x49EA70), player
      pistol 20 -> 13, dual pistols 10 -> 7, shotgun 40 -> 28 ticks. Single player: the setting, off in demo replays;
      network games: always on (same mod version everywhere). LAN 2-instance test in sync. User to judge the feel
- [x] 2027 gameplay: wanted level fades out of sight, one star per 600 ticks while no crew chases the player
      (Police::IsBeingPursued 0x4A9590), the last star the game's own way (900 ticks). Tested 4 -> 1 star
      (GTA2_TEST_FADE=<points> in test mode); LAN test in sync
- [x] Wanted level lasts longer per star (user, 2026-12-06): a star goes after 30 s per star of calm (no crew
      chasing, no new crime): 1 star 30 s, 2 = 60, 3 = 90, 4 = 120, 5 = 150; 6 stars (not specified) 180 s. Also
      the last star. 30 ticks/s single player, 25 in network games (lockstep). Behind "2027 gameplay"
- [x] 2027 gameplay: aim assist for pistol, dual pistols and shotgun: their Ped::GetRotation calls (0x4CE0F5,
      0x4CE2E3, 0x4CDDF2) ask the SMG's ComputeAimAngle 0x43E3A0 (16 degree cone) for a player on foot, at most
      20 degrees off where he faces; single player only (the user: no stronger aim assist online). Tested (GTA2_TEST_AIM=<weapon kind + 1>): shots pulled 30-40 units to peds; LAN in sync
- [ ] Phase 2, next: handling (handbrake ramp 128 ticks, arrow snap 0x4A17C0, wall restitution 0.25), denser crowds and street
      panic, gangs keep fighting with cops around, per-player gang weapons in multiplayer, traffic: no handbrake
      stop at amber, drive on after a bump, lights not all in phase
- [ ] Cops that shoot sooner: left as is. Police on foot only shoot with 2+ cops close (Ped::ChooseAttackWeapon
      0x434E60), one at a time; a lone cop arrests you. That arrest is part of the game, and police behaviour belongs
      to the police work (police.c)
- [x] Crash after a while driving / when stopping (0.4.17, the user's logs: 4x FAULT at 0x403896 in the ped pool pop,
      from PedManager::SpawnDummies 0x441144 -> 0x4404F0): with the wider simulation range (3440x1440, zoom 2.0) and
      persist.c's kept peds the dummy spawns emptied the 200-ped pool. zoom.c now skips a dummy spawn while fewer than
      16 pool places are free (game state only, lockstep-safe)
- [x] 60 fps with vsync (0.4.17): the user's PC drew 30/s with no extra draws ever: dgVoodoo's ForceVerticalSync makes
      the flip wait for the refresh, and that wait counted as draw cost (20+ ms). fps.c measures the flip apart (call
      0x461971), decides on the drawing time without it and paces draws by their start; back to the full cost for
      10 s when ticks fall a whole tick behind. GTA2_TEST_VSYNC=<Hz> (test mode) fakes the wait: 60 and 144 Hz now
      60 draws/s at 30 ticks/s (was 31 draws/s). The fps stats line logs flip wait and both costs
- [x] No mission briefing (text and face) at a mission phone on 3440x1440 (0.4.26, the user at "Deconstruction
      Yard"). The HUD is laid out on 640x480 and drawn at screen width / 640, so on wide screens everything low
      on the layout fell below the picture (y 443 = pixel 2380 at 3440 wide). widehud.c: on screens wider than
      4:3 the HUD's sprite, text and digit draws use height / 480 for size and y, and x is anchored to the left
      edge, the centre or the right edge (texts by their own centre). Checked in a 1720x720 window with
      GTA2_TEST_BRIEF=nespray (face and text at the bottom left, as on 4:3); GTA2_WIDEHUD=0 for A/B;
      GTA2_TEST_WINDOW=<w>x<h> sets the test window size
- [x] The area name sign ("JESUS SAVES") fell apart in three on wide screens (0.4.30, the user: left end, gap,
      name, gap, right end). widehud.c anchored every sprite by its own x, so the sign's ends went to the screen
      edges. The pieces of the area name sign (0x4C9890) and of the centred message box (0x4C94F0) and their texts
      now all share the centre anchor (by call site). Checked the rest of the HUD at a real 3440x1440 (test
      windows may now be larger than the screen): gang respect bars, wanted heads, multiplier, lives, hearts,
      score, weapon icon + ammo, briefing face and text, multiplayer scores and timer box: original proportions
      at height / 480, anchored to their edge; 640x480 pixel-identical with and without; LAN 2-instance test in
      sync. Log line "wide hud: WxH, HUD scale ..."; GTA2_HUDSCALE=0 works like GTA2_WIDEHUD=0
- [x] Player names above the peds in multiplayer too big on wide screens, and far below their ped (0.4.36, the
      user). The names loop (0x4C78A0, setting show_player_names) placed them with the game camera and a fixed
      640x480 projection (0x40CFC0, centre 320,240), drawn at width / 640: on 3440x1440 a label was 1.8x too big
      and about 570 px under its ped, and with the zoom-out off its ped on every screen. widehud.c: the loop
      gets the view camera and the arrows' projection (0x4B90E0, screen pixels), the text is drawn at the HUD's
      scale. LAN 2-instance tests at 3440x1440 and 640x480 in sync; GTA2_TEST_OWNNAME=1 (test mode) also
      labels the local player, as the players start far apart
- [x] Main menu cut into strips in windowed mode (0.4.45, the user: photo only in a narrow strip on the left, logo
      in pieces). Windowed on a 32-bit desktop the frontend's two pictures (278 and 362 wide, Blt to the back
      buffer) were created in the desktop's 32-bit format but written with 16-bit pixels, so only the left half
      of each held them. testmode.c's CreateSurface hook (now always on in gta2.exe) gives plain off-screen
      surfaces without a pixel format the game's 16-bit 565 format. Not the wide HUD (same with GTA2_WIDEHUD=0,
      also in 0.4.1). Checked windowed 640x480 and 1720x720; HUD in game unchanged at 3440x1440 and 640x480
- [x] Mission markers jittered while moving, and the purple "you are under a roof" arrow was still too big
      (0.4.26). The targets' and the player's positions are now blended like the sprites in 60 fps frames
      (arrows.c), and the roof arrow is placed every frame with the drawn camera at the world's scale
- [x] Headlights of a stolen car stayed off (the user: Noon and Dusk may differ, but never fully off). In GTA2 they
      go on when the engine starts (Car+0xA4 bit 1); the glow is only the lamp pixels in a second pass with Dusk
      lighting (0x595011), with Noon only the lamp graphic. explo.c now draws a cone of light ahead of each front
      lamp of every car with its headlights on, right after the car (roofs drawn later cover it): full with Dusk,
      soft with Noon, none from a smashed front corner, sized by the car (a bus by its width). GTA2_HEADLIGHTS=0
      turns it off; test: GTA2_TEST_HEADLIGHTS=1 lights every car, GTA2_TEST_LIGHTING=0/1, GTA2_TEST_CAR_ANG
- [x] Headlight beams came out of the back of the car (the user, on 0.4.48: GTA2 car sprites face down, the beam
      assumed up). Now the lamps sit where the car's own lamp graphics are: the centre of the sprite's delta 6
      (right headlight) and delta 5 (right brake light), mirrored for the left (gtx::get_delta 0x4BF230), and the
      front is the end the headlights are on, per model. Rear lamps glow soft red while the lights are on and
      brighter while braking (Car+0xA4 bit 0). The log names the first car sprites' lamp positions
- [x] Reversing light (the user: one weak white lamp a little off the middle of the rear while reversing). A car
      in reverse (CarPhysics+0x94 backward gas, set by HandleUserInputs only when moving backwards, not when the
      brake is held while still rolling forward) shows it at the brake lights' height. Test: GTA2_TEST_REVERSE=1
- [x] Mission markers far too big at a high resolution (0.4.21, the user on 3440x1440: "the proportion with the
      original is lost"). The arrow sprite was drawn at screen width / 640, while the world shrinks with the
      zoom-out and Hor+. arrows.c gives the arrow draw (and its placement offsets) the drawn world's scale
      (zoom.c zoom_world_scale), so markers keep their original size next to cars and peds; the log says
      "arrows: marker size". Checked: zoom 2 -> x0.50, original view -> x1.00; LAN sync unchanged
- [x] All pools that can run empty (0.4.21, the user: look for more lists that can fill up). Every unchecked
      free-list pop in gta2.exe (pattern "mov r,[ecx]; mov x,[r+next]; mov [ecx],x"): 25 pop functions, 19 pools
      (peds 200, ped objects, cars 306, car parts x2, sprites 5031, grid nodes / cells, objects and smaller ones).
      pools.c samples them all once a second (read only, nodes checked to lie in the pool's own block) and logs
      the fewest free per minute. Stress test at the user's shape (GTA2_TEST_ASPECT=3440x1440, zoom 2, 6 stars,
      rockets into traffic, 5 min): only peds came close (15 free); now 32 kept free from dummies (zoom.c) and
      40 by persist.c's evictions, so police, drivers and missions always find room. Others: grid nodes 13.4k of
      16k, sprites 3.4k of 5k, cars 177 of 306 free
- [x] Crash after a car bomb set off several cars (0.4.19, the user's log: FAULT at 0x447352, sprite grid node pool
      pop 0x447350 from 0x4479D0 / 0x447BA0, called from the explosion code): the sprite grid pools (0x5E6684, 4096
      8-byte nodes; 0x5E6688, 6000 12-byte cells; never checked by the game) ran empty with kept wrecks, the wide
      range and a chain of explosions. pools.c makes both 4x larger where they are built (0x4471B0, constructors
      0x4468C0 / 0x4468F0) and logs the fewest free per minute (test drive at zoom 2: 13.4k of 16k nodes free).
      Also confirmed by the same log: 60 draws/s at 30 ticks/s on the user's PC since 0.4.17
- [x] Someone set alight (flamethrower, molotov) should give off light for the seconds they still run (0.4.34, the
      user). The flames on a burning person are not a type-8 fire sprite: Ped::SetOnFire (0x435E90) makes a fire
      object (model 197) and attaches it to the ped's sprite; it is drawn as a type-4 (code_obj1) sprite, half
      transparent (flags 0x2180), so the fire lights skipped it. explo.c now adds a light source for every sprite
      whose object (Sprite+0x08) is model 197: warm flickering light, about 2 blocks around the person, drawn with
      the other fire lights, so a running burning ped lights the street like a small torch. Drawing only. Follows
      "Smoother textures" / GTA2_FIRELIGHT. Test: GTA2_TEST_BURN=<ticks> sets player 0 on fire (log "explo: burning
      ped light in N frames"); GTA2_TEST_EXPLODE_DX moves the test explosion.
      0.4.35 (the user: it may be bright, understated does not fit GTA2): a burning person is now a bright torch of
      its own: the fire light twice at full strength (what is under it up to about 3x brighter, warm), plus an
      additive orange halo (about 2.6 flame sizes) that also shows on light surfaces by day
- [x] The cigarette glow came with the smoke, not with the red tip (0.4.61, the user: "Rook geeft natuurlijk geen
      gloed"; the glow must be on exactly while the bright red pixel shows). Test logs (GTA2_TEST_SPRLOG=1): base+3
      (solid, pure red, drawn over the ped) is the tip, drawn about 2.3 s per puff; base+17 (white, fading while it
      rises) is the smoke. At 640x480 the tip is about 0.7 px: during the inhale its box holds no pixel centre, so no
      red pixel is drawn, yet 0.4.57 lit it. Now the tip lights the ground only while at least one pixel centre in its
      box (integer coordinates, top-left rule) is not under a dense smoke puff drawn after it (explo.c ember_hidden).
      Tested 640x480 and 1280x720 (GTA2_TEST_WINDOW): glow and red pixel agree in 401 of 402 burst shots; the one
      miss (smoke drawn before the tip counted as covering it) is fixed by the draw order check
- [x] The cigarette glow was too small to see (0.4.57, the user: "Ik zag het niet"): radius 20 texels (was 7, at
      least 18 px), softer falloff, up to twice as red at the centre (was +45%)
- [x] The cigarette of the idling player should cast a little red light on the ground, with the glowing tip
      (0.4.33, the user). Found with the test probe GTA2_TEST_SPRLOG=1 (explo.c logs every sprite first drawn after
      tick 300): the tip is a 1x1 red type-8 sprite, object definition 112 base +3, drawn solid next to the head
      while the idle animation (ped sprites 211-222) shows it. Every frame it is drawn, explo.c adds a small soft red
      light (radius 7 texels, DESTCOLOR/ONE, about +45% red at the centre) drawn with the fire lights before the
      HUD, so the glow comes and goes exactly with the tip. Follows "Smoother textures" / GTA2_FIRELIGHT
- [x] Fire light had a dark ring: no light in the middle, only around it (0.4.43, the user). The light picture
      (explo.c make_light_tex) is now brightest at the fire and fades out softly
- [x] Explosions still looked pixelly, and all fire should give light (0.4.28, the user; no ray tracing). explo.c
      now draws its own fireballs: every original frame is redrawn once on a worker thread as a 512x512 32-bit
      texture (Catmull-Rom upscale, light blur, domain-warped noise for flame detail, energy-neutral white-hot
      core) and drawn with the same corners, fades and blending; until they are made, the 0.4.20 path is used.
      Fire lights: every glowing type-8 sprite (explosions, car fires, molotov, flamethrower, flash) is a light
      source; nearby sources merge (max 24), each drawn as a flickering warm spot with DESTCOLOR/ONE (multiplies
      the scene, dark stays dark), before the first fire sprite of the next frame so the fire itself is not lit.
      Drawing only. GTA2_FIRELIGHT=0 switches the light off; GTA2_TEST_SHOTS=<folder> saves frames after each
      GTA2_TEST_EXPLODE explosion
- [x] Smooth explosions (0.4.20, explo.c + texup.c; the user: explosions looked very low-res, keep their brightness
      and size): explosion particles are 16-frame sprites (type 8, object def 112 base +20..35 / +56..71, 32x32 and
      128x128, drawn 1.5-2x), flipping at 15-30 frames/s. The gbh_DrawQuad call in Sprite::Draw (0x4BE458, ebx = sprite)
      goes to explo.c: the next frame (TextureCache::GetSpriteTexture 0x4C2AC0) fades in while the current one fades
      out, weights adding up to one (additive frames: diffuse grey, solid frames: alpha), using fps.c's draw alpha;
      texup.c scales explosion frames with separable Catmull-Rom instead of EPX (solid frames keep their outline).
      Drawing only, lockstep untouched. Follows "Smoother textures"; GTA2_EXPLO=0/1 for A/B, GTA2_TEST_EXPLODE=<type>
      (test mode) sets one off next to player 0 every 200 ticks. Upload cost about 0.4 ms per 128x128 frame
- [x] FPS / tick counter (0.4.18, fpscounter.c): black box top right under the score and hearts, white 3x5 pixel
      font "FPS: 60" / "TICK: 30" (frames through Hud::DrawGui, ticks through tick.c, per second). Video tab
      "FPS counter" (setting FpsCounter, default off), GTA2_FPSCOUNTER=1/0
- [x] FPS / tick counter smaller and in the bottom right corner (0.4.25, fpscounter.c; the user: it was very large
      on a high-res ultrawide): one line "FPS: 60  TICK: 30", font pixel = screen height / 480 (min 1, was / 240),
      light grey text in a small black box, bottom right. The box is opaque: gbh_DrawFlatRect ignores the alpha
      byte (checked at 1840x1000: box pixels 0,0,0 over a 17-28 grey background)
- [x] Mission markers off their target (0.4.18, arrows.c): HUD arrows got their screen position per tick from the
      game camera; the world is drawn with the zoomed, blended view camera. Every drawn frame, right before the
      arrows draw (call 0x4CA4D8), the game's own 0x4C7FC0 places each shown arrow again with the view camera
      (its camera call 0x4C813C answered with it); only x, y, direction are kept, the arrow's easing state is put
      back. GTA2_ARROWFIX=0 turns it off. Still per tick: the target's position itself (a fast target car can be
      up to one tick ahead of its blended sprite). User to judge in a mission
- [ ] Test points for the user (2027 edition, 0.4.16): (1) driving: do cars slide/drift nicely, or too much?
      (2) stopping a car (the camera zooms back in): no crash any more? If it does, send
      Documents\My Games\GTA2\gta2-online.log (3) 60 fps again, fullscreen at your resolution? (4) pistol/shotgun:
      do shots pull a little to the nearest target (single player)? (5) busier streets: more people, no slowdown?
      (6) stars fade after 30 s calm per star (5 stars 150 s, 1 star 30 s)? (7) Xbox pad: walking, driving, rumble, menus,
      Start = pause. (8) radio: d-pad right / left changes the station in a car. (9) GTA2 Manager Video tab
      "2027 gameplay" off = the original game. Done: controls feel more direct (the user, 0.4.15)
- [ ] Left as is, with reasons: traffic lights all switch together (one global phase that every car reads;
      staggering would confuse traffic); traffic braking with the handbrake and freezing after a bump (AI changes
      that can't be judged without play); road arrow steer assist (CarPhysics::ApplyArrowSteerAssist 0x4A17C0,
      snaps a car with gas and no steering to the lane within 25 degrees: helps keyboard players); HUD 60 fps
- [x] Minimap: removed in 0.4.16, switch too (the user doesn't want one; don't add it again). It drew a few
      hundred flat rectangles per frame after Hud::DrawGui (call 0x45A61F): a suspect for the lower frame rate
- [x] Radio on the controller: d-pad right / left = F1 / F2 (next / previous station, the Player key handler), sent
      as one key press like Start = Escape (pad.c)
- [ ] Left as is: quicksave / mission checkpoints (GTA2 saves only at churches, between missions; the save format
      has no mid-mission state), debris and sparks (more objects in the simulation take slots missions need), light
      glow (explosions and headlights already light the map)
- [x] In-game chat (0.4.22, chat.c): T or F10 opens a line at the bottom left, Enter sends, Esc cancels; lines show
      10 s with the sender's name (last 5). Controller: left stick click, d-pad up/down picks a quick message, A sends,
      B cancels. GTA2's own F10 chat sends typed keys inside the lockstep word and the text vanishes on Enter; ours is
      its own session message (M_GCHAT, via the host), never in a frame. While typing, chat.c eats the keyboard
      events (after a release for every key the game thinks is held) and the control word is 0; F10 never reaches
      the game in network games. Drawn with the game's chat font after DrawChatMessages (call 0x4CA504). LAN test:
      lines both ways, pad quick message, Esc without quit prompt, -Sync in sync. GTA2_CHAT=0 turns it off
- [ ] Test point for the user (0.4.22): chat in a Steam game; a key bound to T in GTA2 Manager would open the chat
- [x] Log folder setting (0.4.23, the user: so the development laptop can read his logs through OneDrive). GTA2
      Manager > Video > "Log file": Change... picks a folder (Windows folder picker), Default goes back. Saved as
      LogFolder (text) in our key of the settings file, so it stays across updates; the manager and every game start
      log there (main.c gl_log_folder_apply, right after portreg_init). A folder that cannot be made keeps the log in
      the default place. Test runs ignore it unless GTA2_TEST_LOGFOLDER=1. The GTA2 picture at the bottom of the
      Video tab is hidden: the boxes need the room (the FPS counter switch was already under it)
- [ ] Test point for the user (0.4.23): set the log folder on your own PC to a OneDrive folder, start a game, and
      check that gta2-online.log shows up there
- [x] Weapon pickups that never come back (the user, 0.4.29 / 0.4.31). Not a mod bug. Single player Downtown (wil.scr,
      player start 159.5,139.5) has 48 generators (respawning: 46 active, 15 machine guns, most next to health and
      armour) and 60+ one-off pickups. The machine gun right of the start (166.5,140.5) and the rocket launcher near
      it (154.5,129.5) are OBJ_DECSET_3D_INT in wil.scr: placed once when the level starts; the engine creates such
      objects again only on a level start or a loaded save (RestoreObjects 0x52A590), never during play, original
      included. Background tests on Downtown: one-off machine gun taken, 2700 ticks later nothing on the spot, with
      GTA2_PERSIST=0 the same; generator machine guns (4 walked onto) all back after 452-455 ticks (15 s), 0 failed
      tries, limited objects 0/360. (The 0.4.29 test said "Downtown" but ran area 3.) pickups.c logs the generators,
      every failed spawn with what stands there, respawns after a gap, generators switched off, the one-off pickups
      and when one is taken. Tests: GTA2_TEST_PICKUP=<s>, _TYPE=201, _WALK=1 (generator), _LOOSE=1 (one-off).
      tick.c: room for 16 tick functions (0.4.29: normal play has 9 before-functions, the 9th was dropped silently)
- [x] Idea (not asked): one-off weapon pickups in single player could come back after a while (a 2027 option).
      Declined by the user (2026-12-06): keep the original behaviour (they come back only on level start / loading a save)
- [ ] Test point for the user (0.4.29): if a weapon does not come back, send gta2-online.log; the "pickups:" lines
      show whether that spot is a generator and why it failed
- [ ] Network map (LAN test, 112 generators): generator 30 (type 231 at 55.5,204.5,5) never spawns, nothing of
      ours stands there (blocked from tick 4 on, probably a map object; check against the original)
- [x] Debug log with crash reports (0.4.54, the user: "a real debug logger that can be switched on and off; game
      crashes in it"). debuglog.c. Always: an unhandled exception gets a "CRASH" line in gta2-online.log (our
      unhandled-exception filter; the game's own SetUnhandledExceptionFilter call is hooked and chained behind it).
      GTA2 Manager > Welcome (Video until 0.4.55) > Log file > "Debug log (crash reports)" (setting DebugLog, GTA2_DEBUGLOG=1; from the next
      start): crash report .txt (exception, registers, frame-pointer call chain, stack scan, modules, last 48 log
      lines) and a minidump (System32 dbghelp) in "crashes" next to the log, newest 5 kept; freeze watchdog in
      gta2.exe (window not answering for 15 s: HANG line with the main thread's place, report + dump, "hang over"); exit check
      (marker per process, a run without a clean exit is noted at the next start); system info at start, health line
      (memory, handles) every minute; up to 500 FAULT lines instead of 20. Tests: GTA2_TEST_CRASH=<s>,
      GTA2_TEST_HANG=<s> (seconds after the first game tick)
- [x] 0.4.56 (Peter: "die log-file instellingen beter op het welcome stukje"): the "Log file" box (folder, Change...,
      Default, "Debug log (crash reports)") moved from the Video tab to the Welcome tab (managerui.c welcome_layout:
      the mostly empty Language box shrinks to its flags, Text Speed moves up under it, Log file beside Text Speed,
      the GTA2 picture stays). Video tab: the gta2-online check boxes no longer cut the box's right border.
- [x] Crash in the intro movie (a friend's crash report, 0.4.56, 2026-12-07: access violation at 0 inside DDraw.dll,
      called from BinkBufferLock): gta2.exe sets the video mode up again (sub_4CC5C0: Vid_CloseScreen + Vid_SetMode)
      when a screen setting changes in the settings file (read every frame: start_mode, tripple_buffer, sizes), on
      maximize and on Alt+Enter, without stopping the movie; Bink then locks the freed primary surface. bink.c: the
      movie is stopped first (as the game does on WM_KILLFOCUS). What changed the setting on his PC is not proven
      (likely: window mode not available there, the game falls back to fullscreen and writes start_mode=1, the open
      GTA2 Manager writes 0 back). The intro movie is also off by default now (portreg.c movie_default_off, once per
      settings file; "Play Movie" on the Video tab switches it on again). Test: GTA2_TEST_MOVIE=1, maximize the
      window (WM_SYSCOMMAND SC_MAXIMIZE) during the movie: "movie stopped first" in the log, menu follows.
- [ ] If the friend's gta2-online.log / gta2-settings.ini confirm it: stop GTA2 Manager and gta2.exe from writing
      start_mode back and forth (Manager open while the game falls back to fullscreen)
- [x] 0.4.59 (Peter: "alle logs in 1 bestand ... max 2 Mb"): everything in the one gta2-online.log. Crash and hang
      reports are blocks in the log ("CRASH REPORT" ... "END CRASH REPORT": exception, registers, call chain,
      stack scan, modules); no .txt reports any more. The minidump stays (crashes\, newest 3, its path in the log).
      Debug log on: the settings at every start (gta2-settings.ini per key, passwords masked, binary values left
      out; the main dgVoodoo.conf keys). Size: past 2 MB the log is cut in place to its newest ~1 MB from a whole
      line ("(older lines removed to keep the log under 2 MB)"), at start and every 64 lines while running (main.c
      log_trim, shared file access: manager + game); before, a log over 2 MB was deleted at start.
- [ ] Test point for the user (0.4.54, 0.4.59): tick the debug log; if the game crashes or freezes, send
      gta2-online.log (the report is in it since 0.4.59)
- [x] 0.4.64: GTA2 Manager > Improvements: "Send feedback..." (feedback.c) posts the player's text, the version and
      optionally gta2-online.log (last 2 MB) to the developer's Discord webhook (payload_json + files[0], mentions
      off; test: GTA2_TEST_FEEDBACK_FAIL=1 for the failure message). The "Found a bug? Mail ..." line of 0.4.62 is
      gone and the Manager window has its old size again. The Improvements list is now one long player-facing list
      with every feature (lights, chat, drop-in, rollback, self-update, crash reports...): keep it current with
      every new feature (the user's wish).
- [x] 0.4.65 (Peter on 1920x1080: the arrow to the objective / other player was very small): target arrows had the
      drawn world's scale since 0.4.21, so with the zoom-out they shrank with the world. They now get the HUD's
      scale (screen height / 480 on screens wider than 4:3, width / 640 else; sprite and placement offsets), the
      same size on the screen at every resolution and zoom; at the original zoom nothing changes. The roof arrow
      (points at the own ped) keeps the world's scale. Log: "arrows: marker size"
- [x] 0.4.69 (Peter: a cop bribe from the Downtown crusher, Zaibatsu mission, rode past on the belt and could not
      be picked up): not a mod bug but GTA2 itself. Player::CollectPowerUp (0x4A5780, called from
      Ped::HandlePickupCollision at 0x43E60D) refuses a cop bribe when the player's wanted points (Ped +0x20A) are
      0, at every crusher and anywhere else; other rewards are not affected. A test proved it: refused at 0,
      collected with a star. 0.4.68 kept such a bribe for later (HUD icon, paid at the next star); the user chose
      the original behaviour, so 0.4.69 takes that out again: the game code is the same as 0.4.67.
- [x] 0.4.71 (Peter: "replay previous area" crashed to the desktop): every new game in the same process crashed at
      its first tick (FAULT at DPLAYX.dll+1CA4, arrows.c after_tick, called from tick.c). arrows.c kept the HUD
      arrow manager the first draw passed in (Hud + 0x1F18), but gta2.exe deletes the Hud at a game's end and
      makes a new one for the next game, so the first tick of the replayed area read the arrows' target pointers
      out of the freed Hud. Same for every second game without leaving gta2.exe (next area, Back to Main Menu and
      Play again). The arrow manager is now read from the live Hud pointer (0x672F40) at every tick and the
      tracked positions are cleared when the Hud changes. Tests: 0.4.70 crashed on the Player Quit page's REPLAY
      PREVIOUS AREA; 0.4.71: area 1, quit + replay three times, Back to Main Menu + Play: 5 games in one process,
      no fault, arrows logged; LAN -Sync test in sync for 10 checkpoints
- [x] 0.4.72 crash fixes in gta2.exe itself (mod/dplay/crashfix.c), found by reading reG2's reverse engineered code
      (github.com/reG2-project/reG2: ideas and addresses only, its port/ code is AGPL and not used). Always on, same
      on every machine:
      1. Respawn leak: Ped::Reset (0x435720, called by ResetForPlayerRespawn at 0x435FBF) cleared the ped's ped
         reference slot (+0x267) and every respawn took a new one; after ~254 respawns bullets hit nobody. The slot
         is kept (Reset keeps the ped id).
      2. CollisionSoundQueue (80 events, +0xC84): AddCollision 0x410210, AddBlockCollision 0x4102A0,
         AddFloorCollision 0x410370 never checked the count (heap overwrite, crash much later). Past 80 a tick the
         rest is not heard.
      3. Station count 0x66BB49 never reset by SetupTrainAndBusStops 0x4B08A0 (crash after ~10 level loads in one
         process, GetBusStopOnScreen read past the array): cleared at its start.
      4. sound_obj +0x54F5 ("in a radio car") not cleared by InitMusicAndCopRadio 0x4B2F20: a game that ended in a
         car made the next game write into the freed car. Cleared with +0x54F4 (in place at 0x4B2F6A).
      5. Car::FireCarBomb 0x4295C0: a bomb in a truck goes off in the trailer (no driver, NULL read): the bomber is
         the cab's driver.
      6. Flamethrower + getting into a car: the flame particle (ped case at 0x4901CE) read the ped's freed Char;
         it ends when the ped's Char is another.
      7. Network games: two players entering one car by the same door in one tick left the first in the car as
         neither driver nor passenger (crash when the wreck is driven): after every tick such a player is put out
         beside the car (SetObjective/SetObjective2 0, StartPedWalking 0x43AD50).
      8. Map block list overflow on 21:9 (MapRenderer 1500 entries): already capped by zoom.c since 0.4.x.
- [x] 0.4.73 keys stuck after Alt+Tab (idea from reG2): the game keeps its own "held" table from the buffered
      DirectInput key events; with the window in the background its foreground keyboard is not acquired, so the
      release of a key let go after Alt+Tab never arrived and the player walked or drove on (in a network game, which
      keeps running, until the key was pressed again). inputgate.c tracks every key event the game gets and, when the
      window loses the focus (WM_ACTIVATEAPP / WM_ACTIVATE / WM_KILLFOCUS, thread hook WH_CALLWNDPROC on the game's
      window thread), hands the game a release for every key it still holds. Log "inputgate: window lost the focus".
      Test: `gta2.ps1 cmd -Id 0x1001C` sends WM_ACTIVATEAPP(FALSE) (0x2001C = back). LAN -Sync test with the joiner
      holding Up: its player stops at the focus loss, in sync for 13 checkpoints.
- [ ] Test point for the user (0.4.73): hold a key (e.g. walk), Alt+Tab away, let go, come back: the player stands still
- [x] 0.4.74 cops in network games (coordinator, from the reG2 research; Peter: "pak ze allemaal"): GTA2's own host
      lobby already has a "Cops" check box (network setting "police", off by default, sent to every machine with the
      game settings; the game sets bSkip_police 0x5EAD5E from it). With it on, police.c now gives network games up to
      six stars (Police+0x660; the original allowed one) and fixes three bugs with several wanted players (ideas from
      reG2's Police.cpp, own code): UpdatePursuitTargets 0x4AA030 stopped at the first empty pursuit (others no longer
      updated), the pursuit timer 0x4A9E80 only counted down the first pursuit (stars of the others never timed out),
      the "have criminals" flag 0x66B7A4 was decremented per ended pursuit (all police work stopped while another
      pursuit went on). All decided in Police::Service from game state; with cops off or in single player the
      original code runs. Tests (LAN, -Sync): cops on + GTA2_TEST_WANTED: 3 stars, cops around the player, far patrol
      cars / roadblocks, in sync 14 checkpoints; two wanted players (GTA2_TEST_WANTED2=<tick>): in sync; cops off: police
      skipped, in sync; single player police unchanged. lan2.ps1 -Cops ticks the box (starts unticked).
- [ ] Test point for the user (0.4.74): host a network game with "Cops" ticked, get wanted with two players at once:
      both get chased, stars fade, no desync. (0.4.85: at most 4 stars online.)
- [x] 0.4.75 scoreboard (idea from reG2, own code, scoreboard.c): hold Tab (controller: Back) in a network game for a
      panel with every player: name in the player's HUD colour, the game's score (frags; money in a points game; time
      "it" in a tag game), frags, deaths and ping, best first, the own row marked, "dead" / "IT" notes. Scores are
      GTA2's own game state (GameSession frags/points, FragsByVictim for deaths, TagGame "it" seconds), so every
      machine shows the same; the ping is new (session.c M_PING/M_PONG/M_PINGS once a second, beside the lockstep:
      the host measures each connection and sends everyone the table). Tab still reaches the game (it is GTA2's
      Special 1). Test: GTA2_TEST_SCOREBOARD=1 shows it all the time; LAN -Sync frag and tag games with
      GTA2_TEST_LAG=60 (ping ~110 ms shown), deaths counted, in sync for 9 / 12 checkpoints.
- [ ] Test point for the user (0.4.75): hold Tab in a network game with friends; are the pings plausible over Steam?
- [x] 0.4.76 a second key set next to GTA2 Manager's (keys2.c): W A S D walk and drive, F gets in and out (each only
      when GTA2 Manager does not bind that key to a control; Control "0".."11" in the settings file), and the mouse:
      on foot moving it turns the character towards an aim direction built from the movement (started from the way
      it faces, like the controller's right stick); turning with the keys or getting in a car hands back to the keys.
      Left button Attack, right Next weapon, middle Previous weapon; the wheel stays the zoom. The mouse is the game's
      own DirectInput mouse (zoom.c reads it once a frame, keys2_mouse); without it (a window) the cursor over the
      game's window in front. All of it becomes the normal control bits (pad.c's get_input_bits detour, which is now
      installed with or without a controller), so lockstep is untouched. GTA2 Manager > Control > "gta2-online": "W A
      S D keys too" (WasdKeys) and "Mouse aims, shoots" (MouseControls), on by default, from the next game start;
      GTA2_KEYS2=<1 keys | 2 mouse> overrides. Tests: test file gta2-test-<pid>.mouse ("dx dy buttons"); single
      player: W/D give the bits, mouse right/up turns the ped onto the aim, left button = Attack, the arrow key turn
      hands back; W bound in the Manager is left to it; LAN -Sync with WASD + mouse on the joiner: in sync for 12
      checkpoints.
- [ ] Test points for the user (0.4.76): walk and drive with W A S D, F into a car; on foot aim with the mouse and
      shoot with the left button, fullscreen and in a window; check that the mouse feels right (speed of the aim)
      and that a keyboard-only player is not bothered by it (switch: Control tab)
- [x] 0.4.77 (reG2 ideas, Peter: "pak ze allemaal"): gunfire and breaking lamps light the night (explo.c, drawing only,
      own code; ideas and sprite numbers checked against reG2's port/src/lights.cpp). A muzzle flash (object definition
      112 sprites base+197..200, additive) lights the street around the shooter in warm white for its three steps;
      electro gun arcs (base+175..190) glow violet blue with a crackle; a rocket in flight (object model 128, type-4
      sprite) carries a warm light along. Sources of one colour close together merge into one light. Headlights: a
      newly smashed corner (Car+0x08 bits 0-3) sputters for 0.7 s, then stays dark (before: the beam just vanished);
      lamps of a car with a damaged engine (Car+0x8C level 3 smoking, 4 burning) flicker now and then, often while it
      burns. Same switches as the fire lights (Smoother textures, GTA2_FIRELIGHT=0) and headlights (GTA2_HEADLIGHTS=0).
      Tests (1280x720, area 1, Dusk): pistol 72 flash sprites lit, rocket launcher 18 rocket + 9 flash sprites, electro
      gun (car target in reach) 518 arc sprites lit, screenshots show the flash and the lit car; GTA2_TEST_SMASH=<tick>
      (test hook: car nearest the screen middle loses its front right lamp, 60 ticks later the left one, level 3 / 4
      after 120 / 240): sputter in 44 frames, one beam left between the smashes, none after; LAN -Sync with player 0
      firing: in sync for 9 checkpoints. Log line "explo: coloured lights: ..." every 300 ticks while any is drawn
- [ ] Test point for the user (0.4.77): shoot at night (pistol, machine gun, electro gun, rocket launcher): does the
      flash look right, not too bright? Ram a car's front: does the lamp sputter out? Is the flicker of a smoking car OK?
- [x] 0.4.78 tag games without a time limit (idea from reG2, own code, tagtime.c): the "it" seconds were counted only
      while the network time limit ran (0x6626E4), so a tag game without a limit stayed at 0:00 for everyone and had
      no winner. The test at 0x482202 now also counts when the lobby time limit (GameSession +0x444) is 0; timed games
      count exactly as before. Game state, same on every machine. Test: LAN -Sync tag game, time limit 0: before
      0:00 / 0:00, now 0:25 / 0:08 on both, in sync for 10 checkpoints. GTA2_TAGTIME=0 = original.
- [ ] Test point for the user (0.4.78): a tag game without a time limit: the "it" times on the HUD and the scoreboard go up
- [x] 0.4.79 desync prevention (block 2 of the reG2 comparison; ideas only, own code):
      1. Game file check at join (datacheck.c, session.c "game file check"): CRC-32 of every data\*.mmp, the
         gmp/sty/scr each names, data\nyc.gci and gta2.exe (71 files of 30 maps, ~80 ms, hashed in the background when
         networking starts; read through vfs.c so the single exe hashes what it plays). A JOIN ends with DATA_TAG + the
         table; the host refuses a joiner who has a same-named file with other contents (DPERR_ACCESSDENIED + the file
         names; the joiner sees "Different game files"). Lobby joins and drop-in. A file only one side has is no
         difference. Our freeware res-2p..6p.scr have the CRCs reG2 lists for the freeware; the CD's differ.
         Test: `lan2.ps1 -FakeData res-6p.scr` (GTA2_TEST_FAKEDATA, joiner only): PASS.
      2. Rand draw log (randlog.c, GTA2_RANDLOG=1): every rand() draw (0x4D71F7 jumps to our copy) with the rand state
         before it and three return addresses, per real tick, in gta2-randlog-<pid>.txt (~10 KB per tick).
         `mod\test\randdiff.ps1 -Pids a,b` names the first tick and draw that differ and the callers;
         `lan2.ps1` / `dropin.ps1 -RandLog` run it at the end. Tests: LAN 756 ticks and drop-in 1310 ticks the same
         draws; `-Nudge 250`: "DIFFERENT at tick 249", state changed after the last draw (what the nudge does).
      3. Rollback set compared with reG2's list of memory a restore must skip. Ours restores between every tick, so
         the question here is: what is written between two ticks and then undone?
         - Window messages: gta2.exe's window procedure 0x4D0A00 releases/reacquires the mouse device and the sound
           driver, sets the video mode and the minimized state on focus, size and Alt+Enter messages, in game memory,
           while that holds a predicted state: the next tick start undid half of it (a released device pointer came
           back). Now such a message first gets the confirmed state back (rollback.c my_wndproc, registered by
           patching WNDCLASS.lpfnWndProc at 0x4D1245); the picture waits for the next tick. Test GTA2_TEST_FOCUS=5:
           9 focus losses per machine, in sync, no fault. The old behaviour (GTA2_TEST_OLDFOCUS=1) also survived
           this windowed background test: what it breaks needs a real fullscreen Alt+Tab.
         - Sprite mask cache ([0x5E85C0], 0x3CC bytes + 256 KB pixels): drawing-only state naming which texture holds
           which car with its damage and lights; restored, an entry could name a car whose texture was drawn over
           since. The restore now leaves it as it is (keep_frame_state; GTA2_TEST_NOKEEP=1 = before).
         - Frame-write check (GTA2_RB_FRAMEWRITES=1): lists every dword written between prediction and restore, and
           whether ticks write it too. 70 s LAN game: ~11000 dwords on the host, 145 in .data. All of it is per-draw
           scratch (vertex buffers 0x6632A0/0x66FE18/0x6733F0, map renderer rows, the draw list nodes with their
           0x3C stride, sprite counters 0x5E8B78) or the next-tick time 0x662748 that fps.c sets again every tick:
           nothing else that has to survive a restore. reG2's other entries (keyboard recorder, police radio, the
           loader's file, stream handles) do not apply: our input step runs after the restore, predicted ticks make
           no sound calls and streams get made-up handles (0.4.67).
- [ ] Test point for the user (0.4.79): Alt+Tab out of and back into a fullscreen online game a few times (host and
      joiner): no crash, sound comes back, the game stays in sync
- [ ] Sprite mask cache kept across restores (0.4.79): in sync in every test, but no test screenshot had a car in it.
      Check in a real online game that damaged cars, police lights and open doors look right
- [x] Game file check: a player with the CD version is refused everywhere (only Residential differs). The user decided
      (2026-12-11) this stays as it is: no per-map comparison, no patching of the CD scripts
- [x] 0.4.81 bots: computer players fill the empty places of a network game, a host option (idea from reG2: a bot
      only presses buttons; all code our own). Host lobby: "Bots" list 0..5 right of "Max Players" (lobbyui.c, own
      setting "Bots"; GTA2_AIBOTS=<n> for tests). mod/dplay/bots.c decides every bot's buttons on the host once per
      real tick (read-only on the game: peds, pickups, map), botnav.c holds the walk map (highest non-air block per
      cell, wall faces, ramps, one-way drops of up to 2 levels, water out) and A*; session.c "bots" sends them in
      the place's own frame messages (01 <frame> <buttons>), so every other machine sees a normal player. Places
      start empty and bots are occupied from frame 10 on like joiners (restart zone: Downtown's place 3 start
      point is a fenced planter a bot never left). A joiner takes an empty place first, else a bot makes room
      (place empties, joiner's at the handover); a place a player left is a bot's again 3 s later. Names "Bot
      Zaibatsu/Loonie/Yakuza/Redneck/Krishna"; no join/leave chat lines in the first 2 s. Tested on the laptop
      (background): 5 bots on Downtown walk routes, pick up guns, kill the host and each other, die and respawn,
      no faults; rotation convention and Left direction measured as guessed, turn 27-37 units per tick. Desync
      detector: lan2 -Sync 3 bots in sync 14 checkpoints; dropin -Sync 5 bots (bot makes room) 13; dropin -Sync
      -Leave quit -Rejoin 5 bots 23. Test: mod\test\bots.ps1 -Bots 0 -Ai <n>
- [ ] Bots: they stay on foot (no driving, they leave a car they end up in), know one walking surface per cell
      (no tunnels, roads under bridges), do not dodge traffic and have one skill level. Only Downtown was played
- [ ] Test point for the user (0.4.81): host a game with Bots 3 in the lobby: do they feel fair (aim, reaction),
      and does a friend joining a full game take a bot's place over Steam?
- [x] 0.4.85 cops online: at most 4 stars (police and SWAT, no FBI or army); Peter: no six stars online. Police+0x660
      = 4 in network games with Cops ticked (the game clamps wanted points to it in Ped::AddWanted); single player
      unchanged. Test: LAN -Sync, Cops, GTA2_TEST_WANTED=12000 (hook now clamps like the game): level 4, in sync (map 1).
- [x] Desync with Cops on and a wanted player on map 0 / map 4 of the network list (0.4.74; solved by the 4-star cap, 0.4.86): lan2.ps1 -Cops
      -Sync, GTA2_TEST_WANTED=12000: DESYNC at frame 800; in sync with GTA2_POLICEFAR=0, without a wanted player, and on
      map 1. Not the rollback (also with GTA2_ROLLBACK=0) and not the three pursuit fixes (also with
      GTA2_TEST_NETCOPS_OLD=1): something in police.c's far placement / aggro code. -RandLog: first different draw at
      tick 706 (an impact, Object::HandleImpactNoSprite, on one machine only); the state differs earlier without rand.
- [x] 0.4.86 the Cops-on desync found: GTA2 itself is not lockstep-safe at 6 stars (army) in a network game. With all of
      police.c's patches left out (GTA2_TEST_POLSKIP=511) a 6-star test still desyncs at frame 200; 5 stars and 4 stars stay
      in sync. The desync of 0.4.74 came from its 6-star cap (the test hook held 12000 points = 6 stars); the 4-star cap
      of 0.4.85 never lets a network game get there (the game clamps wanted points in Ped::AddWanted). Proof, LAN -Sync,
      GTA2_TEST_WANTED=12000: maps 0, 1, 4 with Cops on and maps 0, 4 with Cops off all in sync (9 checkpoints each).
      New test switches: GTA2_TEST_NETSTARS=<1..6> (online cap, default 4), GTA2_TEST_POLSKIP=<bits> (leave police.c
      parts out: 1 traffic spawner, 2 on-screen test, 4 crew spawns, 8 chase snap, 16 crew count, 32 bus stop,
      64 aggro view, 128 search range, 256 despawn margin). Never raise the online cap above 5 without finding the
      army code's machine-dependent input first.
- [x] 0.4.89: GTA2.exe version info resource; project moved to C:\DEV\GamesDev\gta2 (mod/repack/work); twofly.json in mod and repack; OneDrive copy rebuilt from the same release.
- [x] 0.4.90 GTA2.exe self-update: downloads the release's gta2-repack-stub-<version>.exe (verified SHA-256 against
      checksums.txt or GitHub's digest, small 32-bit GUI PE of that version, never a full repack) and uses it as the
      new launcher prefix; without a stub the old prefix is kept and its PE version resource is set to the new
      version (Win32 resource API), so FileVersion/ProductVersion show the update. The zip and stub need a SHA-256
      from checksums.txt or GitHub's digest (refused when neither, or when they disagree); drafts and prereleases
      are skipped. Release pipeline stages the zip, stub, checksums.txt and twofly.json in work\release-<version>.
      Tests (work\scratch\fix-gta2\test_update.py, 34 checks against a 0.4.89 build with the new launcher): stub
      rewrite (prefix = stub hash, PE 0.4.90, .old cleanup, second run up to date), prefix-kept fallback with PE
      0.4.90, bad checksum / missing digest / conflict refused, prerelease and draft skipped, invalid stub rejected,
      --update-only exit 0/1/2, GTA2_UPDATE_INPLACE=0 and read-only folder cache fallback. Note: the already
      installed 0.4.89 exe still carries the old updater, so its own update to 0.4.90 keeps the old prefix and
      skips these checks; the new updater takes effect in builds from 0.4.90 on.

- [x] 0.4.91 no army soldiers on foot at six stars (user, 2026-12-18): the game turns every new pavement
      pedestrian into a walking army guard while the army is the highest crew type in pursuit (SpawnPedestrianAt
      0x4404F0, default branch 0x440A94 -> Police::SpawnWalkingGuard 0x4AA710: occupation 31, army remap, SMG), but
      from four stars on PedManager::Dummies (0x4415E0) spawned nobody. The game halves its dummy limit (50; up
      to 100 with the wider simulation range) above three stars (shrw ax at 0x4415FC) AFTER zoom.c had added
      persist.c's kept pedestrians to it (g_persist_extra_dummies), while the game's dummy count (0x5E5BEA, Ped::
      StateMachineTick 0x445548: every active ped of type 3, 4 and 6, on foot or in a car) counts kept pedestrians
      fully: the count sat at or above the limit, so no new pedestrian came to be turned into a soldier. With the
      far traffic (40 cars) there can also be dozens of taxi customers (type 6, occupation 7) waiting around; they
      filled the halved limit as well. zoom.c zoom_dummy_limit now halves the game's own limit first (the game's
      shrw is a NOP), gives every type 4/6 ped a place of its own and adds only the kept pedestrians on foot
      (g_persist_kept_walking, persist.c), so new pedestrians spawn while fewer than 25 (50 with the wider view)
      walking pedestrians are around the players. Test (GTA2_TEST_WANTED=12000, GTA2_TEST_ZOOM=1.25,
      GTA2_TEST_ASPECT=1920x1080, new GTA2_TEST_WANTED_AT=<tick>: play 90 s without a wanted level, then six
      stars): old code 0 walking army guards for minutes (dummy count 157 of a limit of 99); now 25 after 30 s
      and 50 after 90 s (160 peds). Six stars from the start: 108 guards. Original game in the same test (no
      persist, original range): 19 guards of 24 peds. LAN -Sync: in sync for 4 checkpoints. Test log line:
      "police: test: peds ..., walking army guards N, dummy count X of Y".
- [x] 0.4.92 six-star army soldiers on foot did not attack (user, 2026-12-18): 0.4.91 made the walking army guards
      (occupation 31) spawn, but police.c's FindBestTargetPed search range patch (0x437BE0, max_x_check 3 -> 6
      with a wanted level, 3 -> 4 without) listed police/SWAT/FBI/army occupations 24..27, 29, 30 and 37, not
      occupation 31. A walking army guard therefore only searched its original 3-block sprite grid square; the
      game's 4-block fallback in FindBestTargetPed never reached the soldiers either, because the module's wider
      view spawns them on the pavement further from the player (test: nearest 4.0-4.4 blocks, 0 within 4). So
      they walked around without ever noticing the player. Occupation 31 is now in the same list (4/3 normally,
      2x once wanted; game state only, lockstep-safe). Test log line "police: test: army guards N, targeting
      player X, panicking Y, attacking Z; player health H". Six stars single player: guards spawn as before and
      now target the player; LAN with Cops on and GTA2_TEST_NETSTARS=6 (two players, GTA2_TEST_WANTED=12000): host
      and joiner show soldiers targeting and attacking, player health 100 -> 50 -> 40 (0.4.91: 0 targeting, 0
      attacking, health 100). LAN -Sync, Cops, GTA2_TEST_WANTED=12000, map 1 (4-star online cap): in sync for 11
      checkpoints (frames 100..1200).
- [x] 0.4.93 six-star army soldiers on foot only attacked for a moment (user, 2026-12-18): Ped::Threat_Reaction_AI
      (0x43F340) refreshes a line_of_sight ped's target only through the shared single line-of-sight slot
      (gLosCheckSlotFree 0x591E8A: one ped per tick, cleared at 0x43F8AD / 0x43FC1C); every tick without it counts
      as "target unseen" (mTargetUnseenCounter +0x20C incremented at 0x43FBF3) and after 15 ticks the ped gives
      up (bAttacking cleared, SetObjective2(no_obj) at 0x43FCA4). With the mod's dozens of line_of_sight peds at
      six stars (walking army guards 31 and crew soldiers 27 across the wide simulation range) they starved each
      other, and they only acquired a target when the guard was in the player's camera view and the player in its
      90-degree view cone (IsThreatToSearchingPed 0x437670, mode 5). While mHighestCrewTypeInPursuit is 6,
      police.c army_hunt gives every army soldier on foot the nearest wanted player as kill_char_on_foot_20 target
      (the game's own Ped::SetObjective2 0x436920) and keeps its unseen counter at 0, so all of them hunt and attack
      persistently (game state only, lockstep-safe). All of them pathfinding at once overflowed the shared
      Ped_List node pool (0x5E5FBC, 99 nodes, pop 0x445EF0 unchecked -> FAULT at 0x445EF2); pools.c makes it x4
      (396 nodes: 0x44177F / 0x4355E5 / 0x4355FF). Tests: single player six stars: 71/71 then 101/101 walking
      guards target the player, the player is killed repeatedly (lowest health 0, 4 deaths, wasted.wav), no fault;
      LAN Cops on, GTA2_TEST_NETSTARS=6, GTA2_TEST_WANTED=12000, map 1: 45/45 guards target, player killed;
      LAN -Sync Cops, GTA2_TEST_WANTED=12000, map 1 (4-star online cap), in sync for 11 checkpoints; plain
      LAN -Sync in sync for 6; single player 5 stars (no army): unchanged, no fault. Crew soldiers (occupation 27)
      are handled the same once on foot, but in the test they stayed in their vehicles (0 on foot), so that half
      was not exercised on foot. Test log line: "police: test: army guards N, crew soldiers M (K on foot),
      targeting player X (guards G, crew C), panicking P, attacking A (guards AG, crew AC); player health H,
      lowest L, deaths D".
