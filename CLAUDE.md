# Instructions for Claude (GTA2 Online)

GTA2 as a portable game for Windows 10/11, with multiplayer over LAN and Steam. Rockstar's previously free download was **not freeware**; its official terms prohibited third-party mirrors without written permission. Never describe a full build containing Rockstar assets as freely redistributable.
The user talks to you in Dutch. Answer in Dutch. Code, comments, commits and docs are in English.

**This repo is PUBLIC.** Never commit Rockstar's game files, the installer, a full build, or personal data
(Steam IDs, names from logs or screenshots). The `.gitignore` is a whitelist.

## Start of every session

Read [goal.md](goal.md) and [to-do.md](to-do.md), then continue with the first open item.

## Working rules (agreed with the user)

- **to-do.md is the single list of open work.** Add every new problem or wish; mark finished items; update it in the same commit as the work.
- **Commit and push** after each piece of work.
- **Full build (`dist\GTA2.exe`, the whole game in one exe):** after every committed change to the game, run `mod\release-full.ps1` without asking. It builds the exe and puts it in:
  - the GitHub repo `patatties/full-games`, release `gta2`. That repo stays **private forever**;
  - the user's personal OneDrive folder `Full-games` (`C:\Users\patatties\OneDrive\Full-games`).

  The full build never goes anywhere public.
  Why: the user plays this exe and takes it to LAN parties, but Rockstar's files must not be shared publicly.
- **Standalone:** only files in the game folder (folder build), or the temporary run folder plus `Documents\My Games\GTA2` (single exe). No registry keys, no system changes.
- **Normal play stays normal:** fullscreen, normal sound, all levels open. Test settings come only from the test helper (`GTA2_TEST=1`).
- **Test yourself** with `mod\test\gta2.ps1` (`-Exe single` for GTA2.exe; its saves go to `dist\test-saves`, never the user's own).
  - Announce before starting test windows. Never test while the user plays.
  - Test windows are visible and windowed, at 10% volume. They never take focus, mouse or keyboard.
  - The helper only touches processes with a test marker.
