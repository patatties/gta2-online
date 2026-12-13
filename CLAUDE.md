# Instructions for Claude (GTA2 Online)

GTA2 as a portable game for Windows 10/11, with multiplayer over LAN and Steam. Rockstar's previously free download was **not freeware**; its official terms prohibited third-party mirrors without written permission. Never describe a full build containing Rockstar assets as freely redistributable.
The user talks to you in Dutch. Answer in Dutch. Code, comments, commits and docs are in English.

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
- **Branches:** one branch, `main` (the user, 2026-12-06): no `dev`. Build and test in a worktree under `wt\<task>`, then push to `main`.
- **Commit and push** after each piece of work.
- **Release notes (the user, 2026-12-13):** every release says in English what changed for the player, first: one short line per change, `New:`, `Changed:` or `Fixed:`, plain text, no pictures or links (TwoFly shows them under What's new). Write `mod\release-notes\<version>.txt` in the same commit as the version bump; `release-full.ps1` and `release.ps1` refuse to release without it and put the build details (hash, build time, update text) after it. A task thread that raises `mod\VERSION` writes that file; the release thread checks it. Old releases keep their tags and assets; only the text is edited with `gh release edit --notes-file`.
- **Full build (`dist\GTA2.exe`, the whole game in one exe):** `mod\release-full.ps1` builds it, but only the project's release thread runs it,
  when the coordinator says so; task threads never release (the user, 2026-12-07). It puts the exe in:
  - the GitHub repo `patatties/full-games`, release `gta2`. That repo stays **private forever**;
  - the user's OneDrive, folder `OneDrive\Gamesdev\gta2-online\Full-games`, as ONE plain `GTA2.exe`.
- **Development folder (the user, 2026-12-11):** everything for this project lives in `OneDrive\Gamesdev\gta2-online`
  and nowhere else in OneDrive or the user profile. `GTA2` = this repo (main), `GTA2-release` = clean release worktree,
  `wt\<task>` = temporary test/build worktrees, `screenshots\` and `testlogs\` = test output, `Full-games\` = full build,
  `oud\` = old copies. Never put files in the OneDrive root or in `C:\Users\<name>` directly.

  The full build never goes anywhere public.
  Why: the user plays this exe and takes it to LAN parties, but Rockstar's files must not be shared publicly.
- **Standalone:** only files in the game folder (folder build), or the temporary run folder plus `Documents\My Games\GTA2` (single exe). No registry keys, no system changes.
- **Normal play stays normal:** fullscreen, normal sound, all levels open. Test settings come only from the test helper (`GTA2_TEST=1`).
- **Tests** with `mod\test\gta2.ps1` (background by default: invisible desktop, volume 0; `-Visible` only when the user asks; `-Exe single` for GTA2.exe, saves in `dist\test-saves`, run folder `%TEMP%\GTA2-test-run`, never the user's own).
  - Never test while the user plays; never run test processes from the user's own exe paths (Windows keeps per-app volume per path).
  - Network tests: every parallel run uses its own `-LanPort`; the desync detector (`-Sync`) proves lockstep.
  - The helper only touches processes with a test marker.
