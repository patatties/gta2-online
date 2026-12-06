# Builds dist\GTA2.exe (the whole game in one file, Rockstar's files inside) and puts it in the PRIVATE
# repo patatties/full-games, release "gta2" (replaced each time). Never upload it anywhere public.
# Also publishes the mod alone, dist\gta2-online-<version>.zip (our dplayx.dll + Valve's steam_api.dll, no
# Rockstar files), as PRE-RELEASE v<version> of the public repo patatties/gta2-online: every GTA2.exe out
# there updates itself from it at its next start (mod/launcher/launcher.c). Pre-releases are not "latest",
# so the public mod in players' own folders (mod/dplay/update.c) only follows full releases (mod/release.ps1).
#   .\mod\release-full.ps1          (commit first: the release notes name the commit)
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$target = 'patatties/full-games'
$tag = 'gta2'

$vis = gh repo view $target --json visibility --jq .visibility
if ($vis -ne 'PRIVATE') { throw "$target is $vis, not PRIVATE: not uploading" }
if (git -C $repo status --porcelain) { throw 'Commit your changes first' }

if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'build.ps1') }
$exe = Join-Path $repo 'dist\GTA2.exe'
$version = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
$commit = git -C $repo rev-parse --short HEAD
$notes = "GTA2 $version (gta2-online $commit), built $(Get-Date -Format 'yyyy-MM-dd HH:mm'). Whole game in one exe: start it, saves in Documents\My Games\GTA2."

# ---- the public pre-release with the mod zip (only once per version: raise mod\VERSION for a new one)
$pub = 'patatties/gta2-online'
$zip = Join-Path $repo "dist\gta2-online-$version.zip"
$ErrorActionPreference = 'Continue'
gh release view "v$version" --repo $pub 2>&1 | Out-Null
$pubExists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if ($pubExists) { "public release v$version exists already: GTA2.exe players have this version (raise mod\VERSION for a new update)" }
else {
    if (-not (Test-Path $zip)) { throw "$zip was not built" }
    $head = git -C $repo rev-parse HEAD
    git -C $repo fetch -q origin main
    git -C $repo merge-base --is-ancestor $head origin/main
    if ($LASTEXITCODE -ne 0) { throw 'Push this commit to GitHub (main) first: the public pre-release is tagged on it' }
    $pubNotes = "Pre-release of gta2-online $version ($commit), built $(Get-Date -Format 'yyyy-MM-dd HH:mm'). GTA2.exe (the one-file game) updates itself to it at its next start. The zip is the mod alone (no game files)."
    gh release create "v$version" $zip --repo $pub --prerelease --target $head --title "GTA2 Online $version (pre-release)" --notes $pubNotes
    if ($LASTEXITCODE -ne 0) { throw 'public pre-release failed' }
    "published pre-release v$version on $pub (GTA2.exe update)"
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

# and a copy in the user's OneDrive (Personal) folder Full-games
$od = if ($env:OneDriveConsumer) { $env:OneDriveConsumer } else { Join-Path $env:USERPROFILE 'OneDrive' }
$dest = Join-Path $od 'Full-games'
New-Item -ItemType Directory -Force $dest | Out-Null
$target = Join-Path $dest (Split-Path -Leaf $exe)
Get-ChildItem $dest -Filter '*.old-*' -ErrorAction SilentlyContinue | Remove-Item -ErrorAction SilentlyContinue   # left by earlier runs
try { Copy-Item $exe $target -Force -ErrorAction Stop }
catch {
    # the game is running from it: a running exe can be renamed, then the new one goes in its place
    $old = "$target.old-$(Get-Date -Format yyyyMMddHHmmss)"
    Move-Item $target $old -ErrorAction Stop
    Copy-Item $exe $target -Force -ErrorAction Stop
    "the old exe was in use: renamed to $(Split-Path -Leaf $old) (removed at the next run)"
}
"copied $(Split-Path -Leaf $exe) to $dest"
