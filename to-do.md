# GTA2 – to-do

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
- [x] Test tooling `mod/test/gta2.ps1`: invisible desktop, 10% volume on every audio session of the
      process, in-game screenshots (DirectDraw Blt/Flip), scripted DirectInput keyboard, windowed forced,
      cursor never clipped/moved (also not by dgVoodoo), settings file not written during tests
- [x] Crash log in `gta2-online.log` (faults with module+offset and a stack scan)
- [x] GTA2 Manager tidied (mod/dplay/managerui.c, at runtime, exe untouched): Video keeps Resolution,
      Display Mode, Lighting, Gamma, Exploding Scores, Play Movie; hidden: Frame Rate Limiter (stays on),
      renderer/device choice, "Having video problems?/Special Recognition". Audio: 3D Sound hidden.
      Welcome and Control unchanged
- [x] Widescreen resolutions: dgVoodoo ExtraEnumeratedResolutions (desktop + 16:9/21:9) and an in-memory
      patch of GTA2 Manager's exact-4:3 filter (mod/dplay/patches.c, original bytes checked)

## To do – multiplayer (LAN + Steam)

- [ ] Map DirectPlay use: GTA2 Manager (`CoCreateInstance(CLSID_DirectPlay, IID_IDirectPlay3)` (Unicode),
      EnumConnections for "Protocols Available", connection blob stored as Network\UseConnection /
      UseProtocol) and gta2.exe (DirectPlayCreate, DirectPlayLobbyCreateW, sessions, players, messages)
- [ ] Implement IDirectPlay4(A/W) + IDirectPlayLobby3(A/W) subset in our dplayx.dll, logging every call
- [ ] Service providers "LAN" and "Steam" only (IPX/TCP/modem/serial removed); "Protocol Connection Data"
      panel needs no input for either
- [ ] LAN transport: UDP broadcast discovery + direct UDP (reuse the FIFA 98 design)
- [ ] Steam transport: steam_api.dll (32-bit), friends lobby + invite, `ISteamNetworkingMessages`
- [ ] Test: two instances on one PC (test desktop), then two PCs, then Steam with two accounts
- [ ] Full network game (frag/tag/score) without desync

## To do – other

- [ ] Fullscreen widescreen: user to try (1920x1080, 3440x1440); HUD/view OK?
- [ ] Windowed mode stays 640x480 whatever resolution is chosen: gta2.exe calls Vid_SetMode(-2) with the
      window size, Dmavideo fails for anything but 640x480 and the game falls back to 640x480 (and to
      fullscreen when that fails too: that is how start_mode once flipped to 1). Find out why (Dmavideo
      Vid_SetMode windowed path) or check on the real desktop
- [ ] Intro movie crashes in windowed mode (binkw32.dll+E7C8, write past a buffer); tests skip the movie.
      Check fullscreen, then fix windowed
- [ ] Check fullscreen play with dgVoodoo on the user's screen (resolution, aspect, mouse)
- [ ] Decide what `gta2 manager.exe` / `gta2.exe` start defaults should be in a fresh folder
      (fullscreen, resolution, language)
- [ ] Single-file release / patch release like FIFA 98 (later)
