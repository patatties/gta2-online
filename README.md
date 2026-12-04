# gta2-online

GTA2 (Rockstar's 2004 freeware release) as a portable folder for Windows 10/11, with multiplayer over
LAN and Steam (work in progress, see `to-do.md`).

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

Needs llvm-mingw (portable C compiler) in `mod\tools\llvm-mingw`. dgVoodoo2 is downloaded from its
official GitHub release on the first build.

## What is in the repo

| Path | What |
|------|------|
| `mod/dplay` | our `dplayx.dll`: portable settings, DirectPlay replacement (LAN/Steam), test mode |
| `mod/tools` | installer and InstallShield cabinet extractors |
| `mod/test/gta2.ps1` | test helper: visible test windows that never take focus, mouse or keyboard; in-game screenshots, scripted keys (only touches its own test processes) |
| `goal.md`, `to-do.md` | goals and work list |

Rockstar's game files are never part of this repository. Valve's `mod/steam/steam_api.dll` is included for Steam transport, but is not part of our MIT-licensed code.

## License and credits

Our original code and documentation are available under the [MIT license](LICENSE). Third-party files and branding keep their own terms: see [third-party notices](THIRD-PARTY-NOTICES.md), including the Steamworks DLL, Rockstar game files and dgVoodoo2. Do not copy their files or remove existing copyright/license notices just because this project's code is MIT.
