# Builds dist\GTA2.exe (the whole game in one file, Rockstar's files inside) and puts it in the PRIVATE
# repo patatties/full-games, release "gta2" (replaced each time). Never upload it anywhere public.
# Also publishes the mod alone, dist\gta2-online-<version>.zip (our dplayx.dll + Valve's steam_api.dll, no
# Rockstar files), as release v<version> ("latest") of the public repo patatties/gta2-online: every GTA2.exe out
# there (mod/launcher/launcher.c) and the public mod in players' own folders (mod/dplay/update.c) updates
# itself from it at its next start.
#   .\mod\release-full.ps1          (commit first: the release notes name the commit)
# The release notes start with what changed for the player, in English: write mod\release-notes\<version>.txt
# first (plain text, one short line per change: "New: ...", "Changed: ...", "Fixed: ..."). No pictures or links:
# TwoFly shows these notes as plain text under What's new. The script puts the build details after them and
# refuses to release without that file.
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'paths.ps1')
$target = 'patatties/full-games'
$tag = 'gta2'

$vis = gh repo view $target --json visibility --jq .visibility
if ($vis -ne 'PRIVATE') { throw "$target is $vis, not PRIVATE: not uploading" }
if (git -C $repo status --porcelain) { throw 'Commit your changes first' }

if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'build.ps1') -Sign }
$exe = Join-Path $Gta2Dist 'GTA2.exe'
$version = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
$commit = git -C $repo rev-parse --short HEAD
$notesFile = Join-Path $PSScriptRoot "release-notes\$version.txt"
if (-not (Test-Path $notesFile)) { throw "Write $notesFile first: one short English line per change for the player (New:/Changed:/Fixed:)" }
$changes = (Get-Content $notesFile -Raw -Encoding UTF8).Trim()
if ($changes -notmatch '(?m)^(New|Changed|Fixed): ') { throw "$notesFile must have lines starting with New: / Changed: / Fixed:" }
$notes = "GTA2 $version (gta2-online $commit), built $(Get-Date -Format 'yyyy-MM-dd HH:mm'). Whole game in one exe: start it, saves in Documents\My Games\GTA2."
$notes = "What's new in $version`n$changes`n`nBuild: " + $notes

# ---- the public release with the mod zip, launcher stub, checksums.txt and twofly.json (only once per
# version: raise mod\VERSION for a new one)
$pub = 'patatties/gta2-online'
& (Join-Path $PSScriptRoot 'tools\stage-release.ps1') -Version $version
$stage = Join-Path $Gta2Work "release-$version"
$zip = Join-Path $stage "gta2-online-$version.zip"
$stub = Join-Path $stage "gta2-repack-stub-$version.exe"
$checksums = Join-Path $stage 'checksums.txt'
$twofly = Join-Path $stage 'twofly.json'
# every asset must match checksums.txt before anything is uploaded
foreach ($line in Get-Content $checksums) {
    if ($line -notmatch '^([0-9a-f]{64})  (.+)$') { throw "Bad checksums.txt line: $line" }
    $want = $Matches[1]; $name = $Matches[2]
    $got = (Get-FileHash (Join-Path $stage $name) -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($got -ne $want) { throw "SHA-256 mismatch for $name" }
}
$ErrorActionPreference = 'Continue'
gh release view "v$version" --repo $pub 2>&1 | Out-Null
$pubExists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if ($pubExists) { "public release v$version exists already: players have this version (raise mod\VERSION for a new update)" }
else {
    if (-not (Test-Path $zip)) { throw "$zip was not built" }
    $head = git -C $repo rev-parse HEAD
    git -C $repo fetch -q origin main
    git -C $repo merge-base --is-ancestor $head origin/main
    if ($LASTEXITCODE -ne 0) { throw 'Push this commit to GitHub (main) first: the public release is tagged on it' }
    $pubNotes = "What's new in $version`n$changes`n`nBuild: gta2-online $version ($commit), built $(Get-Date -Format 'yyyy-MM-dd HH:mm'). GTA2.exe (the one-file game) and the folder mod update themselves to it at their next start. The zip is the mod alone (no game files)."
    gh release create "v$version" $zip $stub $checksums $twofly --repo $pub --latest --target $head --title "GTA2 Online $version" --notes $pubNotes
    if ($LASTEXITCODE -ne 0) { throw 'public release failed' }
    "published release v$version on $pub (zip, stub, checksums.txt, twofly.json)"
}

$ErrorActionPreference = 'Continue'
gh release view $tag --repo $target 2>&1 | Out-Null
$exists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if ($exists) {
    gh release upload $tag $exe --repo $target --clobber
    if ($LASTEXITCODE -ne 0) { throw 'upload failed' }
    gh release edit $tag --repo $target --title "GTA2 $version" --notes $notes | Out-Null
} else {
    gh release create $tag $exe --repo $target --title "GTA2 $version" --notes $notes
    if ($LASTEXITCODE -ne 0) { throw 'release failed' }
}
"uploaded GTA2.exe $version ($commit) to $target release '$tag'"

# and the one copy of the end product next to the other games: OneDrive\Games\Games\GTA2.exe
# (C:\DEV\GamesDev\AGENTS.md 3.1: OneDriveCommercial, else the personal OneDrive; never a copy under C:\DEV\GamesDev)
$od = @($env:OneDriveCommercial, $env:OneDriveConsumer, $env:OneDrive, (Join-Path $env:USERPROFILE 'OneDrive')) | Where-Object { $_ } | Select-Object -First 1
$dest = Join-Path $od 'Games\Games'
New-Item -ItemType Directory -Force $dest | Out-Null
$target = Join-Path $dest (Split-Path -Leaf $exe)
Get-ChildItem $dest -Filter "$(Split-Path -Leaf $exe).old-*" -ErrorAction SilentlyContinue | Remove-Item -ErrorAction SilentlyContinue   # left by earlier runs
try { Copy-Item $exe $target -Force -ErrorAction Stop }
catch {
    # the game is running from it: a running exe can be renamed, then the new one goes in its place
    $old = "$target.old-$(Get-Date -Format yyyyMMddHHmmss)"
    Move-Item $target $old -ErrorAction Stop
    Copy-Item $exe $target -Force -ErrorAction Stop
    "the old exe was in use: renamed to $(Split-Path -Leaf $old) (removed at the next run)"
}
"copied $(Split-Path -Leaf $exe) to $dest"
