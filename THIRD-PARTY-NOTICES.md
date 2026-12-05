# Third-party material and credits

The root [MIT license](LICENSE) covers original project code and documentation by patatties. It does **not** relicense third-party software, game files, names or trademarks. Keep existing copyright notices and license texts intact when incorporating code licensed by others, including MIT-licensed code.

| Material | Owner / source | Scope and terms |
|---|---|---|
| `mod/steam/steam_api.dll` | Valve Corporation; Steamworks SDK `redistributable_bin` (source and agreement confirmed by project owner) | Valve's binary, **not MIT**. Its redistribution is governed by the [Steamworks SDK Access Agreement](https://partner.steamgames.com/documentation/sdk_access_agreement). Do not treat this file as freely redistributable apart from applicable Steamworks terms. |
| GTA2 game files and trademarks | Rockstar Games / relevant rights holders | Not included in this repository; obtained from the game installer supplied by the user when building. Not MIT. |
| NVIDIA RTX Remix (Remix Plus 1.5.1, x86) | NVIDIA / RemixProjGroup ([dxvk-remix release](https://github.com/RemixProjGroup/dxvk-remix/releases/tag/remix-plus-1.5.1)) | Optional (RTX path tracing). Not included in this repository or in `GTA2.exe`: GTA2 Manager downloads the release zip only when the user switches RTX on (pinned SHA-256) into `Documents\My Games\GTA2\rtx`. Its own licenses apply. |
| GTA2 RTX Remix Upgraded 1.3 | kirmm3la ([repository](https://github.com/kirmm3la/gta2-rtx-remix-upgraded)), based on gebdag's [gta2-rtx-remix](https://github.com/gebdag/gta2-rtx-remix) | MIT (its `gta2dx9_LICENSE.txt` and `gta2dx9_THIRD_PARTY.txt` are unpacked with it). Downloaded the same way as RTX Remix; not part of this repository. |
| dgVoodoo2 | Dege / dgVoodoo2 contributors | Downloaded separately during the build from its [official releases](https://github.com/dege-diosg/dgVoodoo2/releases). Not part of this repository's MIT grant. Check the version's terms before redistribution. |

A local build may combine these separately licensed files with the mod. This project's MIT license does not grant distribution rights for third-party binaries, game files or branding. Distribute them only where their own terms allow it.
