# gta2-online

A mod for **GTA2 9.6** (Rockstar's PC version) that makes it run well on Windows 10/11 and brings its
multiplayer back: **LAN and Steam** in the game's own screens, games that start with fewer players, and
**joining a game that is already running**.

You need your own copy of GTA2. Rockstar offered a free download of the game, but
[explicitly said it was **not freeware** and prohibited third-party mirrors without written permission](https://web.archive.org/web/20120119105457/www.rockstargames.com/classics/?id=3).
This project contains none of Rockstar's files.

## What it changes

**Runs on Windows 10 and 11**
- Renderer through [dgVoodoo2](https://github.com/dege-diosg/dgVoodoo2) (GTA2's DirectDraw/Direct3D path finds no device on modern Windows).
- Widescreen resolutions up to 3840x2160, window mode on a 32-bit desktop, no crash in the intro movie (off by default: "Play Movie" on GTA2 Manager's Video tab switches it on).
- Steady frame timing (1 ms timer) and the attract-mode demo that stopped the game after idling in the menu.
- Fixes for crashes in GTA2 itself: shots that stopped hitting anyone after about 254 respawns in a long deathmatch, a crash after many cars collide at once, a crash after about 10 level loads, a car bomb in a truck with a trailer, getting into a car while using the flamethrower, and two players getting into one car by the same door at once.

**Smoother play**
- 60 fps drawing, in single player and network games: the game still runs at its own tick rate (30 per second in single player, 20/25/30 in network games by Game Speed); the frames in between are drawn with interpolated positions. Score pop-ups and light fades keep their original speed at 60 fps, score pop-ups fly out smoothly and are placed for the real screen size (no longer stuck in the top left on HD screens), and with vertical sync every picture stays on the screen for the same number of refreshes (even motion on 120/144 Hz screens).
- **W A S D and the mouse** next to your own keys (GTA2 Manager, Control tab): W A S D walk and drive, F gets in and out; on foot the mouse turns you where you point it, the left button shoots, the right and middle buttons change weapon.
- Zoom out with the **mouse wheel** or **PageUp / PageDown** (up to 2x). Wide screens show more to the sides instead of less on top and bottom, and people and cars appear and disappear outside the picture, not at its edges.

**Looks**
- Sharper textures (4x upscaled), high-res fireballs that roll out smoothly, and fire that lights up the street around it (a burning person is a torch, also by day).
- Headlight beams from each car's own lamps (full at Dusk, soft at Noon), red rear lamps that brighten when a car brakes, a soft white reversing lamp, and the red glow of your idling character's cigarette.
- Gunfire lights up the street: a flash at every shot, violet glow from the electro gun's arcs, a light that flies with every rocket. A smashed lamp sputters and goes out; a car with a smoking or burning engine has flickering lights.

**Single player**
- All levels and bonus stages are open from the start.

**2027 gameplay** (GTA2 Manager, Video tab; always on in network games)
- Cars slide and drift a little longer, pistol, dual pistols and shotgun fire faster (with a gentle aim pull in single player only), busier streets.
- The police cut you off and keep coming, but the **wanted level fades** once you shake them: a star goes after 30 seconds of calm per star (no cop chasing you, no new crime): 1 star 30 s, 2 stars 60 s, 3 stars 90 s, 4 stars 120 s, 5 stars 150 s, 6 stars 180 s.

**Multiplayer**
- *Protocols Available* in GTA2 Manager lists **LAN**, **Steam (everyone)** and **Steam (friends only)** (IPX, modem and serial are gone; no Windows DirectPlay feature needed).
- **Steam with a game browser:** the game list shows the public games of everyone running the same mod version, plus your Steam friends' games, with players, map and whether the game is already running. Everything goes through Steam's relay (no port forwarding). It uses Steam's test app ID 480, so friends see you "playing Spacewar".
- **Players come and go:** every network game has 6 places (the map list shows each map once; its 6-player variant is used), whatever the number of people in the lobby: Start works with 1 to 6 players. A place without a player has **no character in the world** and is not in the score list; on the end screen it shows as having quit.
- **Join a running game:** while a game has a free place it stays in the game list. A late joiner's game catches up with the match in a few seconds (keys do nothing until then), then the new player's character appears at the place's start point, with the player's own name.
- **Leave any time:** a player who quits, closes the game or loses the connection is taken out of the game a moment later on every PC (a hanging PC after 4 seconds without input); the others play on and the place is free for the next joiner. Only the host leaving still ends the game for everyone.
- **Bots:** the host picks 0 to 5 **Bots** in the lobby (next to *Max Players*) and computer players take the places nobody plays, appearing at a respawn point right after the start: they look for a gun, hunt the nearest player, human or bot, shoot, punch when they have nothing better, and count on the score list like anyone else. A human who joins a full game takes a bot's place; when a player leaves, a bot is back in that place a few seconds later. The host's PC presses the bots' buttons, so to every other PC they are just players (on foot for now: they do not drive).
- **Same game files for everyone:** when you join, your map, style and script files, the car file and `gta2.exe` are compared with the host's (the 1999 CD and Rockstar's later download differ in the Residential scripts). A game that would have gone out of sync is refused with a message naming the files, also when joining a running game.
- **Alt+Tab during an online game** no longer leaves the game with a half-restored state: losing or getting the window focus, resizing and Alt+Enter are applied to the confirmed game, not to the predicted one.
- **Game password:** a *Password* field in *Network GTA2* keeps a game (also a public Steam game) to the friends who know it.
- **Less lag:** every PC reads the keys right before each game tick instead of a whole tick (40 ms) earlier. **Instant controls** (rollback netcode, always on) go further: your own game runs a few ticks ahead with a guess of the other players' keys, so your character and car react at once, also far from the host, and it corrects itself quietly when their real keys arrive (rollback netcode): other players glide to the right spot instead of jumping, and their shots and explosions are heard right away, once. The match itself stays the same on every PC.
- **In-game chat:** press T, type, Enter (controller: click the left stick for quick messages).
- **Scoreboard:** hold Tab (controller: Back) for every player's score, frags, deaths and ping.
- **Tag without a time limit:** the time each player is "it" now counts in tag games without a time limit too (the original stayed at 0:00, so nobody won).
- Random legendary criminal as your player name until you type your own.

**Tidy and portable**
- **Alt+Tab** without stuck keys: a key you held when you switched away is let go, so your character does not walk or drive on by itself.
- No registry: all settings go to `gta2-settings.ini` in the game folder.
- GTA2 Manager shows only settings that matter today and has an **Improvements** tab listing all of the above. Its
  **Send feedback...** button (also on the Welcome tab: "Let Patatties know something went wrong.") sends a message (and, if you tick it, your `gta2-online.log`) straight to the developer.

## Install on your own GTA2

Requirements: Windows 10 or 11, GTA2 **9.6** (the version of Rockstar's 2004 PC download), an internet
connection for the first install (dgVoodoo2 is downloaded from its official release).

1. Put your GTA2 folder somewhere you can write to, e.g. `C:\Games\GTA2` (not `C:\Program Files`: the mod
   keeps its settings in the game folder).
2. Download `gta2-online-<version>.zip` from [Releases](https://github.com/patatties/gta2-online/releases)
   and unzip it **into** your GTA2 folder, next to `gta2.exe`.
3. Double-click **`install.cmd`**. It checks that `gta2.exe` is version 9.6, downloads dgVoodoo2 2.87.6
   (checked against a fixed SHA-256), writes a `dgVoodoo.conf` for GTA2 and adds the missing attract-mode
   file. Files it replaces are kept as `*.gta2online-backup`. Nothing outside the folder is changed.
4. Start **`gta2 manager.exe`**: Video for the resolution, Online to host or join LAN/Steam games, then GTA2.

**Updates:** at start, GTA2 Manager (or `gta2.exe` when started on its own) checks the latest release here
in the background and installs a newer version for the next start. It downloads only this mod's zip from
its GitHub release, checks GitHub's SHA-256 digest and that the zip's `dplayx.dll` is that version, and
replaces only the mod's own files (the old ones stay as `*.gta2online-old` until the next start). Offline,
the game simply starts. To turn it off, create an empty file named **`no-update`** in the GTA2 folder (or
set `GTA2_NOUPDATE=1`).

GTA2 Manager has an update button at the bottom left, next to the version: **Up to date** / **Check for
updates** (look now) or **Install update x.y.z**. Pressed, it downloads with a progress bar (0-100%) in its
place, then GTA2 Manager closes and starts again with the new version. A running game is never updated.

The one-file `GTA2.exe` (built with `mod\build.ps1`, for your own use) updates itself before the game
starts: it looks at the releases here, downloads a newer `gta2-online-<version>.zip`,
checks it the same way and writes its `dplayx.dll` and `steam_api.dll` into the exe itself, so the exe is the
new version from then on (also when you copy it to a USB stick). The download is also kept in
`Documents\My Games\GTA2\update`; where the exe cannot be changed (read-only folder), it runs from there.
Rockstar's files inside the exe are never downloaded or changed. Off: an empty file `no-update` in
`Documents\My Games\GTA2`. Log: `Documents\My Games\GTA2\update\update.log`.

To remove the mod, double-click **`uninstall.cmd`**: it puts back what was replaced. Your saves (`player\`)
and `gta2-settings.ini` stay.

## Playing online

- **Online tab (easiest):** GTA2 Manager → *Online*. Pick the connection (LAN, Steam everyone, Steam friends
  only) and your name, then:
  - **Host a game:** choose map, game type, frags/points, time limit, speed, bots, cops and an optional
    password, press *Host game*. GTA2 starts straight in your host lobby with those settings; press *Start*
    when everyone is in.
  - **Join a game:** the list shows LAN games found right now (players, map), your favourites and the games you
    joined before. Select one and press *Join* (or double-click): GTA2 starts and joins that game by itself.
    *All games...* opens the full game list (all public Steam games and your friends' games).
  - **Favourites:** *Favourite* keeps a game from the list; *Add address...* adds a host by IP address or
    computer name (also over a VPN such as Tailscale or Radmin VPN: the game asks that address directly);
    *Rename...* and *Remove* tidy the list. A favourite shows whether that host is hosting right now.
    Steam games you joined before can be made favourites too: joining them asks that host directly.
- **Starting from another launcher (command line, e.g. TwoFly):** start `GTA2.exe -N` with environment variables;
  each is read once and removed, so a game started from that one does not inherit it.

  | Variable | Value |
  |---|---|
  | `GTA2_NET_AUTO` | `host`: straight into your host lobby; `join`: join `GTA2_NET_JOIN` |
  | `GTA2_NET_JOIN` | `lan:<IP address or computer name>` or `steam:<Steam ID>` (join). Not found within 20 s: the full game list |
  | `GTA2_NET_PASS` | game password (host); never written to the log |
  | `GTA2_NET_NAME` | player name (= the game's name in the list), at most 15 characters (host and join) |
  | `GTA2_NET_PROTO` | `lan` or `steam` (host and join; a join without it takes the connection from its target; a host without it keeps the last one, LAN on a fresh profile) |
  | `GTA2_NET_WHO` | `all` or `friends`: who sees your Steam game |
  | `GTA2_NET_MAP` | `1` Downtown, `2` Face Off, `3` Hidden surprise, `4` Industrial, `5` Residential, `6` Tiny Town (or the name) |
  | `GTA2_NET_TYPE` | `frags`, `points` or `tag` |
  | `GTA2_NET_LIMIT` | frag target 1–999 or points target 1–999999 (points up to 999 before 0.4.96); ignored for tag |
  | `GTA2_NET_TIME` | time limit in minutes, `0` = none |
  | `GTA2_NET_SPEED` | game speed `0`-`2` (the order of GTA2's lobby list) |
  | `GTA2_NET_COPS` | `0` / `1` |
  | `GTA2_NET_BOTS` | `0`-`5` |

  The host settings only count with `GTA2_NET_AUTO=host`. Like the Online tab, they are saved as the next
  defaults (in `gta2-settings.ini`). A wrong value is skipped and noted in `gta2-online.log`.
- **LAN PARTY (mod support from 0.4.98; catalogue disabled):** Requires a compatible launcher.
  Both sides need the same complete numeric mod version, at least 0.4.98, and matching game data.
  Check the actual DLL or embedded mod version, not just the starter. Never offer an unknown or older build:
  it might ignore the environment and advertise on physical LAN. Use `gta2.exe -N` in a mod folder or
  `GTA2.exe -N` in the single-file build. The latter forwards arguments and inherits the environment in
  the game process. Pass both `TWOFLY_LAN` and `TWOFLY_LAN_PID` privately. Do not start Manager. See [the broker contract and tests](mod/test/party.md).
- **Update only:** `GTA2.exe --update-only` (the one-file exe) runs the normal self-update and exits without
  starting the game. No message box waits for a click; a small window shows only while a download runs.
  Exit code `0` = up to date or updated, `1` = update failed (offline, bad download), `2` = updates are off
  (the `no-update` file or `GTA2_NOUPDATE=1`). One line `update-only: exit <code> (...)` goes to
  `Documents\My Games\GTA2\update\update.log`. After an update `GTA2.exe` itself is the new version.
- **LAN:** Network tab → *LAN* → *Start Network Game*. One player clicks *Create*, the others see the game
  in the list and click *Join*. Windows asks once to let `gta2.exe` through the firewall.
- **Steam:** Steam must be running. Network tab → *Steam (everyone)* or *Steam (friends only)* →
  *Start Network Game*. The list shows every public game of the same mod version, from anyone, and your
  friends' games, e.g. `Bob's Game  2/6, Downtown` (`running` = already playing, with a free open
  slot you can take over). Click a game and *Join*.
- **Hosting over Steam:** click *Create*. With *Steam (everyone)* your game is public: everyone with the same
  mod version sees it in their list. With *Steam (friends only)* only your Steam friends see it. The list
  entry follows your lobby (players, map) and disappears when the game is full or has started without free
  open slots. Everyone needs the same version of the mod.
- **Same version:** LAN and friends' games of another mod version are listed as e.g. `Host's Game (version 0.3.0)`
  and can't be joined; a message says which version each side has (the mod updates itself at the next start).
- **Password:** type a password in the *Password* field under *Name* before you click *Create* (empty = no
  password). The game is still listed for everyone, marked `(password)`. Clicking *Join* on such a game asks for
  the password (or uses the one already typed in the *Password* field); a wrong one is refused with a message and
  you can try again or cancel. This also applies to joining a game that is already running. The password is
  not stored, not written to the log and not put in the Steam lobby data; only a hash of it is sent when joining.
- **Any number of players:** with one to six people in the lobby, press Start: the free places stay empty
  (no character) until someone joins the running game. Anyone can leave at any time; their place becomes
  free again. If the host leaves, the game ends for everyone.
- **Cops:** tick *Cops* in the host lobby for police in a network game (off by default; the host's choice counts for
  everyone). The police then chase every wanted player at once, up to four stars, police and SWAT, no FBI or army (the original
  allowed one star online and lost track of a second wanted player).
- GTA2 multiplayer is lockstep: every PC computes the whole game. The host sets the pace: it never waits
  for a slow player (host-paced lockstep, since 0.4.1). On top of that every PC predicts: your own keys show
  at once and the game rolls back quietly when another player's keys differ from its guess (rollback, 0.4.55).
  Other players are guessed from their last two inputs (steering only if they held it, never a new shot), a
  correction is spread over two ticks instead of a jump, and their sounds (shots, doors, explosions) play at
  the predicted moment, once, instead of a round trip late.
  **Back to the old netcode** (no prediction, keys react a round trip later): add `"ClassicNetcode"=dword:00000001`
  under `[HKEY_LOCAL_MACHINE\SOFTWARE\DMA Design Ltd\gta2-online]` in `gta2-settings.ini`, or set the environment
  variable `GTA2_ROLLBACK=0`. Players with and without it can play together.

## Problems

- **"gta2.exe is not the GTA2 9.6 version"**: the mod's fixes are made for 9.6. `install.ps1 -Force`
  installs anyway; the parts that don't match switch themselves off.
- **"Cannot write to ..."**: move the GTA2 folder out of `C:\Program Files` (or run `install.cmd` as administrator).
- **"Steam (everyone) - start Steam first"** in *Protocols Available*: the Steam client is not running. Start
  Steam (and log in), then choose the Steam entry again.
- **Anything else**: the mod writes `gta2-online.log` in the game folder (single `GTA2.exe`: in
  `Documents\My Games\GTA2`, or the folder chosen in GTA2 Manager > Welcome > Log file); please attach it to an issue.
- **Crashes and freezes**: tick *Debug log (crash reports)* in GTA2 Manager > Welcome > Log file and play until it
  happens again. A crash or a freeze of 15 s then writes a report into `gta2-online.log` itself (exception, call
  chain, modules), so that one file is all you need to send. The debug log also writes your settings at every start
  (passwords left out), notes a run that ended without a clean exit and adds a health line (memory, handles) every
  minute. A minidump (`.dmp`, for a developer's debugger) goes into the `crashes` folder; send it only if asked.
  The log stays under 2 MB: past that the oldest half is cut off.

## Build from source

You need Rockstar's `GTA2INSTALLER.exe` and [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (portable C compiler)
in `mod\tools\llvm-mingw`. Put the installer in the repo root, then:

```powershell
powershell -ExecutionPolicy Bypass -File mod\build.ps1
```

The installer is unpacked without running it. The build makes:

| Output | What |
|--------|------|
| `dist\gta2-online-<version>.zip` | the mod for your own GTA2 folder (what Releases contains; no Rockstar files) |
| `dist\GTA2\` | a complete portable GTA2 folder with the mod |
| `dist\GTA2.exe` | the whole game in one file (saves in `Documents\My Games\GTA2`); contains Rockstar's files, so it is for your own use only and never published |

## What is in the repo

| Path | What |
|------|------|
| `mod/dplay` | the mod: our `dplayx.dll` (DirectPlay replacement with LAN/Steam, dynamic player slots and drop-in, portable settings, renderer and Manager fixes, zoom, 60 fps, self-update, test mode) |
| `mod/package` | install and uninstall scripts and the readme of the release zip |
| `mod/launcher` | launcher of the one-file `GTA2.exe` (`mod/dplay/vfs.c` serves the game data from the exe; self-update with `mod/dplay/updcore.c`) |
| `mod/tools` | installer and InstallShield cabinet extractors, `pack.ps1` (builds `GTA2.exe`) |
| `mod/test` | test helpers: run in the background (invisible desktop, no sound) or with `-Visible`; LAN, drop-in and desync tests |
| `goal.md`, `to-do.md` | goals and work list |

## License and credits

Our original code and documentation are available under the [MIT license](LICENSE). Third-party files and branding keep their own terms: see [third-party notices](THIRD-PARTY-NOTICES.md), including the Steamworks DLL (`mod/steam/steam_api.dll`, Valve), Rockstar's game files and dgVoodoo2 (Dege). Do not copy their files or remove existing copyright/license notices just because this project's code is MIT.

The structure of GTA2's code was worked out with help from the [gta2_re](https://github.com/CriminalRETeam/gta2_re) decompilation project.