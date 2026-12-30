# Publishes a release: builds everything, uploads dist\gta2-online-<version>.zip (the mod for your own GTA2
# folder, no Rockstar files) as GitHub release v<mod\VERSION> of patatties/gta2-online, then puts the full
# one-file GTA2.exe in the private places (mod\release-full.ps1: private repo full-games + OneDrive).
#   .\mod\release.ps1 -NotesFile notes.md     (raise mod\VERSION and commit first)
# When mod\release-full.ps1 published this version already, only the notes are updated (the zip stays).
param([string]$Notes = '', [string]$NotesFile = '')
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'paths.ps1')
$version = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
$tag = "v$version"
if (-not $Notes -and -not $NotesFile) {
    # default: the player-facing notes (English, New:/Changed:/Fixed: lines), see mod\release-full.ps1
    $NotesFile = Join-Path $PSScriptRoot "release-notes\$version.txt"
    if (-not (Test-Path $NotesFile)) { throw "Write $NotesFile first: one short English line per change for the player" }
}

$ErrorActionPreference = 'Continue'
& gh release view $tag --repo patatties/gta2-online 2>&1 | Out-Null
$exists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if (git -C $repo status --porcelain) { throw 'Commit your changes first (the release is built from what is in git)' }

& (Join-Path $PSScriptRoot 'build.ps1') -Sign
& (Join-Path $PSScriptRoot 'tools\stage-release.ps1') -Version $version
$stage = Join-Path $Gta2Work "release-$version"
$zip = Join-Path $stage "gta2-online-$version.zip"
$stub = Join-Path $stage "gta2-repack-stub-$version.exe"
$checksums = Join-Path $stage 'checksums.txt'
$twofly = Join-Path $stage 'twofly.json'
if (-not (Test-Path $zip)) { throw "$zip was not built" }

if ($exists) {
    # keep the published zip (players have it already)
    $ghArgs = @('release', 'edit', $tag, '--repo', 'patatties/gta2-online', '--latest', '--title', "GTA2 Online $version")
    if ($NotesFile) { $ghArgs += @('--notes-file', $NotesFile) } elseif ($Notes) { $ghArgs += @('--notes', $Notes) }
    & gh @ghArgs
    if ($LASTEXITCODE -ne 0) { throw 'gh release edit failed' }
    Write-Host "updated release $tag"
    & (Join-Path $PSScriptRoot 'release-full.ps1') -NoBuild
    return
}
git -C $repo tag $tag
git -C $repo push -q origin $tag
$ghArgs = @('release', 'create', $tag, $zip, $stub, $checksums, $twofly, '--repo', 'patatties/gta2-online', '--title', "GTA2 Online $version")
if ($NotesFile) { $ghArgs += @('--notes-file', $NotesFile) } elseif ($Notes) { $ghArgs += @('--notes', $Notes) } else { $ghArgs += '--generate-notes' }
& gh @ghArgs
if ($LASTEXITCODE -ne 0) { throw 'gh release create failed' }
Write-Host "released $tag"
# the full version (whole game in one exe) goes to the PRIVATE repo full-games and OneDrive
& (Join-Path $PSScriptRoot 'release-full.ps1') -NoBuild
