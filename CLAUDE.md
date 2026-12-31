# Instructions for Claude (GTA2 Online)

GTA2 as a portable game for Windows 10/11, with multiplayer over LAN and Steam. Rockstar's previously free download was **not freeware**; its official terms prohibited third-party mirrors without written permission. Never describe a full build containing Rockstar assets as freely redistributable.
The user talks to you in Dutch. Answer in Dutch. Code, comments, commits and docs are in English.

**Base rules: `C:\DEV\GamesDev\AGENTS.md`** (GamesDev layout, TwoFly, issues, testing, releases). Read it first; this file only adds what is specific to GTA2. The game's fixed name there is `gta2` (register `C:\DEV\GamesDev\GAMES.md`, tracker label `game:gta2`).

**This repo is PUBLIC.** Never commit Rockstar's game files, the installer, a full build, or personal data
(Steam IDs, names from logs or screenshots). The `.gitignore` is a whitelist.

## The user's programming rules (2026-12-05, the base of this project)

1. **You are the coordinator.** You do not develop or investigate yourself, except very short, quick things.
   All bigger work is done by sub-agents (each in its own git worktree when they build or test, e.g.
   `..\GTA2-<task>` on a branch from `dev`; you merge, test the whole and publish). You stay available to talk
   with the user while the sub-agents work.
2. **The mod's version number is shown small in the game's main menu** (and in GTA2 Manager), for
   troubleshooting and testing.
3. **Mods and exes kept in public repos update themselves at start** (from the latest GitHub release, with an
   opt-out).
4. **A game repacked into one exe is stateless:** its settings and everything stateful go to the user's
   profile, `Documents\My Games\<game>`.
5. **Modern LAN and Steam multiplayer,** in an interface that fits how the game always was, but easy for
   people to play over the internet through Steam. For games that are not on Steam, hard to get there, or not
   Steam-native: use Spacewar (app ID 480). **Add a lobby browser,** so that if a game takes off, people can
   easily find running games.
6. **Test runs that don't involve the user run in the background:** invisible desktop, no sound, never
   grabbing mouse or keyboard, so the user can keep working on the development machine undisturbed.
   (Visible test windows only when the user is involved and asks for them.)

## Start of every session

Read [goal.md](goal.md) and [to-do.md](to-do.md), then continue with the first open item (through sub-agents).

## Task tracker (the user, 2026-12-11)

All tasks for the user's games are issues in the private repo `patatties/gamesdev-tracker`, one label per game
(`cod2`, `cod4`, `generals`, `deathrally`, `tab`, `gta2`, `fifa98`). At the start of every session, look at the
open issues with label `gta2` and pick them up under the rules here. When the work is committed, pushed and
tested on `main`, the task thread reports it ready for release; the project's release thread runs the release when the coordinator
says so. Only after that release is the issue closed with a short comment saying what can be done now (e.g. new
command-line options or environment variables) and in which version.
Never copy private details from the tracker into this public repo.

## Working rules (agreed with the user)

- **to-do.md is the single list of open work.** Add every new problem or wish; mark finished items; update it in the same commit as the work.
- **Branches:** one branch, `main` (the user, 2026-12-06): no `dev`. Build and test in a worktree under `C:\DEV\GamesDev\gta2\work\wt\<task>`, then push to `main`.
- **Commit and push** after each piece of work.
- **Release notes (the user, 2026-12-13):** every release says in English what changed for the player, first: one short line per change, `New:`, `Changed:` or `Fixed:`, plain text, no pictures or links (TwoFly shows them under What's new). Write `mod\release-notes\<version>.txt` in the same commit as the version bump; `release-full.ps1` and `release.ps1` refuse to release without it and put the build details (hash, build time, update text) after it. A task thread that raises `mod\VERSION` writes that file; the release thread checks it. Old releases keep their tags and assets; only the text is edited with `gh release edit --notes-file`.
- **Update list:** After the release is on GitHub, never before it, put it on the signed update list as well:
  `python C:\DEV\GamesDev\_tools\r2\updates.py publish gta2-online`. The game asks that list first and GitHub second.
  Test: `mod\test\update-list-test.py` (a server on this PC; its first lines say how).
- **Full build (`dist\GTA2.exe`, the whole game in one exe):** `mod\release-full.ps1` builds it, but only the project's release thread runs it,
  when the coordinator says so; task threads never release (the user, 2026-12-07). It puts the exe in:
  - the GitHub repo `patatties/full-games`, release `gta2`. That repo stays **private forever**;
  - `OneDrive\Games\Games\GTA2.exe` (next to the other games; `$env:OneDriveCommercial`, else the personal OneDrive), as ONE plain `GTA2.exe`. No other copy is kept.
- **Development folder (the user, 2026-12-13, replaces the OneDrive folder):** everything lives in `C:\DEV\GamesDev\gta2\` and nowhere else:
  `mod\` = this repo (main checkout), `work\` = everything else: `work\dist\` and `work\build\` (build output, see `mod\paths.ps1`),
  `work\wt\<task>` = temporary test/build worktrees (each keeps its own `dist\`), `work\release-wt\` = clean release worktree,
  `work\testlogs\`, `work\screenshots\`, `work\logs\` (logs of the user's gaming PC), `work\ref\` (reGTA2 reference).
  Vanilla: `W:\vanilla\gta2\GTA2INSTALLER.exe` (read only). Compiler: `C:\DEV\GamesDev\_tools\llvm-mingw`.
  Saves and settings: `Documents\My Games\GTA2\`. Old copies: `C:\DEV\GamesDev\_oud\gta2\`. Never put GTA2 files anywhere else.

  The full build never goes anywhere public.
  Why: the user plays this exe and takes it to LAN parties, but Rockstar's files must not be shared publicly.
- **Standalone:** only files in the game folder (folder build), or the temporary run folder plus `Documents\My Games\GTA2` (single exe). No registry keys, no system changes.
- **Normal play stays normal:** fullscreen, normal sound, all levels open. Test settings come only from the test helper (`GTA2_TEST=1`).
- **Tests** with `mod\test\gta2.ps1` (background by default: invisible desktop, volume 0; `-Visible` only when the user asks; `-Exe single` for GTA2.exe, saves in `work\dist\test-saves`, run folder `%TEMP%\GTA2-test-run`, never the user's own).
  - Never test while the user plays; never run test processes from the user's own exe paths (Windows keeps per-app volume per path).
  - Network tests: every parallel run uses its own `-LanPort`; the desync detector (`-Sync`) proves lockstep.
  - The helper only touches processes with a test marker.

## Every change: goal, test and proof

Applies to every change to this game, big or small (full text: `C:\DEV\GamesDev\AGENTS.md` §8b). Write it down before you start (in the sub-agent brief and `work\notes\<topic>.md` or the commit/PR body) and carry it out afterwards:

1. **Goal** — what observable result must demonstrably get better for the user or player (behaviour and feel, not "improve X"), and which goal of this session and of the game does it serve? State the metric that improves, what existing behaviour must not change, and what is out of scope. Add nothing the user did not ask for that cannot show why the game gets better: a new option, button or screen usually makes the game worse.
2. **Test** — the concrete check(s) with expected result (measurement, log line, screenshot, test command, exe/repack test, self-update proof or a real click sequence on the build), plus the regression test for the core the change can touch (startup, main menu, host/join, saves, updater, existing tests). "Works" or "looks good" without an observation is not a test.
3. **Proof** — run the test on the real product (not just a unit test or mock), record the result (before/after, commands, logs, screenshot paths) and judge honestly whether the game or UI got worse. Test failed or it got busier, slower or needlessly complex: do not ship — revert or redesign, and say so.

**Done = written goal + executed test + delivered proof.** Without those three a change is not done, even if it compiles and the tests are green.

## Performance: high fps, no stutter, low latency

Core requirement for every game, on Windows and on the Mac (full rule, limits and method: `C:\DEV\GamesDev\AGENTS.md` 5.5).

- Frame budget = 1000 / refresh rate of the display. p99 frame time stays inside it; no frame over 50 ms once loading is done; at most 1 picture queued.
- Never slower than the original or the previous release. When a change touches rendering, input, sound, loading, hooks or the runtime, measure before and after on the same fixed route: 1% low, p95, p99 and the longest frame, not only average fps.
- The mod picks the right settings itself; the player sets nothing. Measure the cause first, then fix it.
- Record the result in this game's `work\notes\prestaties.md`.
