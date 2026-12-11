gta2-online - multiplayer over LAN and Steam, and fixes for GTA2 9.6 on Windows 10/11
https://github.com/patatties/gta2-online

Install
1. Make sure your GTA2 folder is somewhere you can write to (not "C:\Program Files"): copy it to e.g.
   C:\Games\GTA2 if needed. The mod keeps its settings in that folder, not in the registry.
2. Unzip this zip INTO your GTA2 folder (next to gta2.exe).
3. Double-click install.cmd. It checks your gta2.exe, downloads dgVoodoo2 2.87.6 from its official GitHub
   release and sets it up. Nothing outside the GTA2 folder is changed.
4. Start "gta2 manager.exe" (settings; Online tab to host or join LAN/Steam games, with favourites) or gta2.exe.
   Other launchers can start "gta2.exe -N" with GTA2_NET_* variables to host or join right away (see README.md).

Updates: GTA2 Manager checks for a newer gta2-online release on GitHub at start and installs it for the
next start (it only downloads this mod's own files from its GitHub release). To turn this off, create an
empty file named "no-update" in the GTA2 folder (or set the environment variable GTA2_NOUPDATE=1).
The button at the bottom left of GTA2 Manager shows "Up to date", "Check for updates" (look now) or
"Install update x.y.z": pressed, it downloads with a progress bar, then GTA2 Manager starts again with the new
version. A running game is never updated.

Uninstall: double-click uninstall.cmd (your saves and settings stay).
Feedback, bugs, ideas: GTA2 Manager > Improvements > "Send feedback..." (your log can go along).
Problems: the log is gta2-online.log in the GTA2 folder (kept under 2 MB). For crashes and freezes, tick
"Debug log (crash reports)" in GTA2 Manager > Welcome > Log file: a crash then writes a report into
gta2-online.log, so that one file is all you need to send.

The mod's own code is MIT licensed (LICENSE). steam_api.dll is Valve's redistributable Steamworks file;
dgVoodoo2 is by Dege (downloaded from its own release). See THIRD-PARTY-NOTICES.md.
GTA2 itself is Rockstar's: this zip contains none of its files.
