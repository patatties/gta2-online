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
- [ ] dgVoodooCpl is not in GTA2.exe (its changes would be lost with the temporary folder)
- [ ] Network lobby from the single exe opens and a host-alone game with an open slot runs (hidden test
      desktop, 2026-12-05). GTA2's network dialog opens the data\*.mmp map files for writing, so vfs.c copies
      them to Documents\My Games\GTA2\data\ (copy-on-write); harmless, but they are then never updated from
      the exe. Check whether the game really writes them

## RTX (optional renderer)

NVIDIA RTX Remix (Remix Plus 1.5.1, x86) + the MIT-licensed "GTA2 RTX Remix Upgraded" mod 1.3
(github.com/kirmm3la/gta2-rtx-remix-upgraded, based on github.com/gebdag/gta2-rtx-remix), as an option
(mod/dplay/rtx.c). Nothing of NVIDIA's or the mod's is in the repo or in GTA2.exe.

- [x] GTA2 Manager > Video: "RTX path tracing (NVIDIA RTX)" and "RTX voices" (the mod's voice pack), greyed
      out without an NVIDIA RTX card (EnumDisplayDevices) and in the folder build. Settings in our own key of
      gta2-settings.ini ("RTX", "RTXVoices"), written at once
- [x] First switch-on: confirmation, then download in the background (progress in the Manager): the two
      release zips from GitHub, URLs + sizes + SHA-256 pinned (Remix 325,979,536 bytes, mod 493,319,485 bytes,
      ~780 MB together), unpacked with Windows' tar.exe into a new folder `rtx.new`, renamed to
      Documents\My Games\GTA2\rtx when complete (~1.5 GB). Only Remix's d3d9.dll + .trex\ (no .pdb, no
      launcher) and the mod without its copies under Rockstar's names (d3ddll/Dmavideo/DMAGlide.dll) and
      without its .reg files. Zips deleted afterwards. GTA2_RTX_CACHE=<folder> uses local zips (tests)
- [x] One GTA2.exe: with RTX on, gta2.exe copies the programs (+ the empty data\ folder tree) into the RTX
      folder and starts itself again there (DllMain, before anything else), because the mod and Remix find
      their files beside gta2.exe. Data still comes from GTA2.exe (vfs.c), saves/settings stay in
      Documents\My Games\GTA2
- [x] Renderer values only for that process (portreg overrides, never written): rendername gta2dx9.dll,
      videoname gta2dx9_vid.dll, lighting 1, start_mode 1 (the mod's video device has no window mode; GTA2
      would otherwise write start_mode=1 into the normal settings), single player max/min_frame_rate 0.
      GTA2 Manager never sees them, so a resolution change cannot reset them; RTX off = the normal renderer,
      unchanged (tested: temp run folder, fps interpolation on, d3ddll/dmavideo stay in the settings)
- [x] In RTX mode: fps.c off (the mod caps at 30 itself), bink.c's movie fixes off (the mod skips or plays the
      intro without DirectDraw; intro= in gta2dx9.ini), zoom.c without Hor+ and block-rows aspect (the mod
      frames the view at the desktop's aspect); the wheel zoom stays
- [x] Network games (-N or [0x673E2C] != 0): spawn_offscreen, blood, gibs, gibs_car, auto-save and the mod's
      frame cap forced off (ini reads hooked in gta2dx9.dll; its gta2dx9_settings.ini is read from a filtered
      copy gta2dx9_settings.net.ini), GTA2's own 30 fps pacing stays on, F4 panel closed. Tested on the hidden
      desktop: host alone with one open slot, "fps_cap=0", "frame limiter: off", "gta2.exe as shipped"
- [x] Tested on the RTX 4080 (test saves): install from the cache and the voices download from GitHub, Manager
      > GTA2 > relaunch > Remix bridge > level 1 loaded and drawn (view @1792), mod log clean apart from its own
      caught first-chance faults (gta2dx9.dll+A1C90, also in single player), never in the foreground (750
      samples), bridge exits by itself ~6 s after the game
- [ ] Re-implement blood pools and gibs as draw-only effects (renderer side, no game objects or debug flag),
      so network games can have them too
- [ ] User test: real fullscreen play with RTX on the 3440x1440 screen (picture, HUD, mouse, F4 panel, intro=1)
- [ ] The intro movie in RTX mode follows the mod's intro= (default off), not "Play Movie" in GTA2 Manager
- [ ] RTX in the folder build (the mod needs its files beside gta2.exe)
- [ ] Network game with one RTX and one normal player (two PCs, or two instances on one PC)
- [ ] Documents may be synced by OneDrive: the RTX folder (~1.5 GB + up to 2 GB of caches) would be uploaded

## Drop-in / drop-out (dev branch, 2026-12-05)

GTA2's in-game protocol (captured with `GTA2_NETLOG=1`): lobby ping `02 01 00 ..`; start: host `08`, every player
`03 <30 same bytes> <own index>` + `04`, then `01 00 00 00 00 00`; in game every player sends `09 <frame & 0xFF>`
every frame, or `01 <frame> <..> <buttons> 00` instead when a key changed (lockstep: everyone waits for everyone).
No world state on the wire: pure input lockstep, so a late joiner can recompute the game from the start.

- [x] Drop-out already works: "X has left the game!" and the game goes on
- [x] Open slots (session.c "open slots"): players our layer plays on the host (start ritual, tick on every host
      frame incl. input frames, never a key). Host lobby (lobbyui.c): Start with fewer players than the map, the free
      places become open slots
- [x] Drop-in (session.c "drop-in", behind GTA2_DROPIN=1): host records every game message from Start; a joiner takes
      over a free slot (its machine number = the slot's, so its player gets the slot's id), gets the recording, its
      GTA2 starts and recomputes at full speed (network frame period 1 ms) with its own messages kept in and local
      input blocked (inputgate.c), then the slot hands over at a frame ~1 s ahead. The joiner's EnumGroupPlayers lists
      only the members before its place, the rest follow its own ADDPLAYERTOGROUP (else GTA2 numbered it twice: NULL
      ped crash at 0x433BA0). Proven with the desync detector: in sync for 15 checkpoints incl. the joiner moving
- [x] Drop-in: the joiner's name replaces "Open slot" on the other machines (netnames.c writes it into GTA2's three name copies: NetPlay player table, Player +0x83C, GameSession end-screen names; host end screen shows it, still in sync)
- [x] Drop-in on by default (GTA2_DROPIN=0 turns it off) after 3-player test: in sync for 18 checkpoints`r`n- [ ] Drop-in over Steam: user test with two accounts
- [ ] A player who leaves becomes an open slot again (bot resumes at the frame they left), so someone can take the place
- [ ] Network tests on one PC must use their own -LanPort (parallel runs saw each other's games)

## To do – other

- [ ] Fullscreen widescreen: user to try (1920x1080, 3440x1440); HUD/view OK?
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
