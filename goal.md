# GTA2 – goals

What this project is for. Every change should serve one of these goals; `to-do.md` lists the concrete work.

## Main goals

1. **Runs on modern Windows (11) from one portable folder.** Copy the folder to a USB stick or another PC
   (LAN party), start `gta2.exe` or `gta2 manager.exe`, play. No installer run, no registry keys, no
   DirectPlay Windows feature, no compatibility shims, no files outside the folder.
2. **Multiplayer through the game's own screens.** LAN and Steam appear as protocols in GTA2 Manager's
   original *Network* tab ("Protocols Available"); hosting, finding and joining happen in the game's
   own network screens.
   - **LAN:** games on the local network are found automatically, no IP addresses to type.
   - **Steam:** play with Steam friends over the internet without port forwarding
     (invite/join via Steam, traffic over the Steam relay).
3. **Old network options removed.** IPX, TCP/IP-with-IP-address, modem and serial are replaced by LAN and Steam.
4. **Plays like the original.** Correct speed, image and sound; full network games without desync.

## Ground rules

- Change only files inside the game folder; no registry, no system-wide installs (Windows' DirectPlay
  feature stays off).
- Rockstar's files never go into git; the repo holds only our own work (`.gitignore` whitelist).
- The game folder is built reproducibly from Rockstar's `GTA2INSTALLER.exe` by `mod/build.ps1`,
  without running the installer.
- Tests never disturb the user: they run on an invisible desktop, at 10% volume, without touching the
  real cursor, keyboard or focus (`mod/test/gta2.ps1`).

## How we get there (design decisions)

- `gta2.exe` and `gta2 manager.exe` import `DPLAYX.dll` (DirectPlay). Our own `dplayx.dll` in the game
  folder is loaded instead of Windows' one, so we control everything from there:
  - **portable settings:** the Reg* imports of the game modules are redirected to `gta2-settings.ini`
    in the game folder (`.reg` syntax). Old GTA2 keys in the PC's registry are ignored.
  - **DirectPlay replacement** (to do): the IDirectPlay/IDirectPlayLobby subset GTA2 uses, with two
    service providers, "LAN" (UDP broadcast discovery + UDP) and "Steam" (Steam lobbies +
    `ISteamNetworkingMessages`), as in the FIFA 98 project. `CoCreateInstance(CLSID_DirectPlay)` is
    answered by our DLL too.
- Rendering: dgVoodoo2 (official release, DDraw.dll + D3DImm.dll). Without it GTA2 Manager reports
  "No suitable graphics cards could be found".
- Toolchain: portable llvm-mingw (`mod/tools/llvm-mingw`, or the FIFA 98 copy), not in git.
