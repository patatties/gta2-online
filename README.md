# gta2-online

GTA2 as a portable folder for Windows 10/11, with multiplayer over LAN and Steam (work in progress,
see `to-do.md`). Rockstar offered a free download of the game, but [explicitly said it was **not freeware** and prohibited third-party mirrors without written permission](https://web.archive.org/web/20120119105457/www.rockstargames.com/classics/?id=3). You need your own legitimately obtained copy of the installer.

- No installer run, no registry keys, no Windows DirectPlay feature: everything stays in one folder you
  can copy to another PC.
- Settings live in `gta2-settings.ini` in the game folder.

## Build the folder

Put Rockstar's `GTA2INSTALLER.exe` in the repo root, then:

```powershell
powershell -ExecutionPolicy Bypass -File mod\build.ps1
```

The result is `dist\GTA2`. Start `gta2.exe` to play, or `gta2 manager.exe` for settings and network games.
`dgVoodooCpl.exe` in the folder changes the graphics wrapper settings.

The build also makes **`dist\GTA2.exe`**: the whole game in one file (~385 MB). Copy it anywhere and
start it: it opens GTA2 Manager (with arguments, e.g. `GTA2.exe -N`, it starts the game itself). Saves,
settings and the log go to `Documents\My Games\GTA2`; nothing else is written except a temporary folder
with the programs (`%TEMP%\GTA2-run`), removed when the game exits. It contains Rockstar's files, so it is
for your own use and is never part of this repository.

Needs llvm-mingw (portable C compiler) in `mod\tools\llvm-mingw`. dgVoodoo2 is downloaded from its
official GitHub release on the first build.

### Optional: RTX path tracing (NVIDIA RTX cards, `GTA2.exe` only)

GTA2 Manager > Video > "RTX path tracing (NVIDIA RTX)" switches to NVIDIA RTX Remix with the MIT-licensed
[GTA2 RTX Remix Upgraded](https://github.com/kirmm3la/gta2-rtx-remix-upgraded) mod (based on
[gebdag/gta2-rtx-remix](https://github.com/gebdag/gta2-rtx-remix)); "RTX voices" adds the mod's voice pack.
The first time, GTA2 Manager downloads Remix Plus 1.5.1 and the mod 1.3 from their GitHub releases (about
780 MB, checked against pinned SHA-256 hashes) and unpacks them to `Documents\My Games\GTA2\rtx` (about
1.5 GB, plus caches). Nothing of NVIDIA's or the mod's is in this repository or in `GTA2.exe`; their own
licenses apply. In network games the mod's settings that change the game (spawning, blood, gibs,
auto-save, frame cap) are off, so RTX and normal players stay in sync. Delete the `rtx` folder to remove it.

## What is in the repo

| Path | What |
|------|------|
| `mod/dplay` | our `dplayx.dll`: portable settings, DirectPlay replacement (LAN/Steam), test mode |
| `mod/launcher` | `GTA2.exe` launcher (single-file build); the game reads its data from the exe through `mod/dplay/vfs.c` |
| `mod/tools` | installer and InstallShield cabinet extractors, `pack.ps1` (builds `GTA2.exe`) |
| `mod/test/gta2.ps1` | test helper: visible test windows that never take focus, mouse or keyboard; in-game screenshots, scripted keys (only touches its own test processes) |
| `goal.md`, `to-do.md` | goals and work list |

Rockstar's game files are never part of this repository. Valve's `mod/steam/steam_api.dll` is included for Steam transport, but is not part of our MIT-licensed code.

## License and credits

Our original code and documentation are available under the [MIT license](LICENSE). Third-party files and branding keep their own terms: see [third-party notices](THIRD-PARTY-NOTICES.md), including the Steamworks DLL, Rockstar game files and dgVoodoo2. Do not copy their files or remove existing copyright/license notices just because this project's code is MIT.
