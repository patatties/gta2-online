# Where builds, the vanilla installer and the compiler live. Dot-source it: . (Join-Path <mod folder> 'paths.ps1')
# Layout (C:\DEV\GamesDev\AGENTS.md, section 3):
#   C:\DEV\GamesDev\gta2\mod\      this repo (main checkout)
#   C:\DEV\GamesDev\gta2\repack\   local repack repo; dist\ holds the built GTA2.exe (outside git)
#   C:\DEV\GamesDev\gta2\work\     build intermediates (build\), test logs, temporary worktrees (wt\<task>)
#   C:\DEV\vanilla\gta2\           Rockstar's GTA2INSTALLER.exe (read only)
#   C:\DEV\GamesDev\_tools\        shared tools (llvm-mingw)
# A checkout inside work\ (a worktree) keeps its own dist\ so tests there don't touch the main build.
# Without the layout (a plain clone somewhere else) everything stays in the repo as before.
# Overrides: GTA2_DIST, GTA2_INSTALLER, LLVM_MINGW.
$Gta2Mod = $PSScriptRoot
$Gta2Repo = Split-Path -Parent $Gta2Mod
$Gta2Root = Split-Path -Parent $Gta2Repo   # C:\DEV\GamesDev\gta2 for the main checkout

$Gta2Work = $null
$p = $Gta2Repo
while ($p) {
    if ((Split-Path -Leaf $p) -eq 'work') { $Gta2Work = $p; break }
    $p = Split-Path -Parent $p
}
if ($Gta2Work) {                                   # a worktree in work\: own dist\ inside it
    $Gta2Dist = Join-Path $Gta2Repo 'dist'
    $Gta2Build = Join-Path $Gta2Mod 'build'
} elseif (Test-Path -LiteralPath (Join-Path $Gta2Root 'work')) {
    $Gta2Work = Join-Path $Gta2Root 'work'
    $Gta2Dist = Join-Path $Gta2Root 'repack\dist'
    $Gta2Build = Join-Path $Gta2Work 'build'
} else {
    $Gta2Work = $Gta2Repo
    $Gta2Dist = Join-Path $Gta2Repo 'dist'
    $Gta2Build = Join-Path $Gta2Mod 'build'
}
if ($env:GTA2_DIST) { $Gta2Dist = $env:GTA2_DIST }

$Gta2Installer = $env:GTA2_INSTALLER
if (-not $Gta2Installer) {
    foreach ($i in 'C:\DEV\vanilla\gta2\GTA2INSTALLER.exe', (Join-Path $Gta2Repo 'GTA2INSTALLER.exe')) {
        if (Test-Path -LiteralPath $i) { $Gta2Installer = $i; break }
    }
    if (-not $Gta2Installer) { $Gta2Installer = 'C:\DEV\vanilla\gta2\GTA2INSTALLER.exe' }
}

# Shared tools: C:\DEV\GamesDev\_tools (found from any checkout under C:\DEV\GamesDev)
$Gta2Tools = $null
$p = $Gta2Repo
while ($p) {
    if (Test-Path -LiteralPath (Join-Path $p '_tools')) { $Gta2Tools = Join-Path $p '_tools'; break }
    $p = Split-Path -Parent $p
}
