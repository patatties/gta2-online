# Builds dist\GTA2.exe (the whole game in one file, Rockstar's files inside) and puts it in the PRIVATE
# repo patatties/full-games, release "gta2" (replaced each time). Never upload it anywhere public.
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
