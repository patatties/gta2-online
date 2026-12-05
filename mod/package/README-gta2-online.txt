gta2-online - multiplayer over LAN and Steam, and fixes for GTA2 9.6 on Windows 10/11
https://github.com/patatties/gta2-online

Install
1. Make sure your GTA2 folder is somewhere you can write to (not "C:\Program Files"): copy it to e.g.
   C:\Games\GTA2 if needed. The mod keeps its settings in that folder, not in the registry.
2. Unzip this zip INTO your GTA2 folder (next to gta2.exe).
3. Double-click install.cmd. It checks your gta2.exe, downloads dgVoodoo2 2.87.6 from its official GitHub
   release and sets it up. Nothing outside the GTA2 folder is changed.
4. Start "gta2 manager.exe" (settings, Network tab for LAN/Steam) or gta2.exe.

Uninstall: double-click uninstall.cmd (your saves and settings stay).
Problems: the log is gta2-online.log in the GTA2 folder.

The mod's own code is MIT licensed (LICENSE). steam_api.dll is Valve's redistributable Steamworks file;
dgVoodoo2 is by Dege (downloaded from its own release). See THIRD-PARTY-NOTICES.md.
GTA2 itself is Rockstar's: this zip contains none of its files.
