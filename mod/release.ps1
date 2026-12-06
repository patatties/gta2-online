# Publishes a release: builds everything, uploads dist\gta2-online-<version>.zip (the mod for your own GTA2
# folder, no Rockstar files) as GitHub release v<mod\VERSION> of patatties/gta2-online, then puts the full
# one-file GTA2.exe in the private places (mod\release-full.ps1: private repo full-games + OneDrive).
#   .\mod\release.ps1 -NotesFile notes.md     (raise mod\VERSION and commit first; an existing tag is refused)
param([string]$Notes = '', [string]$NotesFile = '')
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$version = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
$tag = "v$version"

$ErrorActionPreference = 'Continue'
$pre = & gh release view $tag --repo patatties/gta2-online --json isPrerelease --jq .isPrerelease 2>$null
$exists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
# mod\release-full.ps1 publishes every build as a pre-release (GTA2.exe updates); that one becomes the release
if ($exists -and $pre -ne 'true') { throw "Release $tag exists already: raise mod\VERSION first" }
if (git -C $repo status --porcelain) { throw 'Commit your changes first (the release is built from what is in git)' }

& (Join-Path $PSScriptRoot 'build.ps1')
$zip = Join-Path $repo "dist\gta2-online-$version.zip"
if (-not (Test-Path $zip)) { throw "$zip was not built" }

if ($exists) {
    # keep the pre-release's zip (GTA2.exe players have it already; same commit), make it the latest release
    $ghArgs = @('release', 'edit', $tag, '--repo', 'patatties/gta2-online', '--prerelease=false', '--latest', '--title', "GTA2 Online $version")
    if ($NotesFile) { $ghArgs += @('--notes-file', $NotesFile) } elseif ($Notes) { $ghArgs += @('--notes', $Notes) }
    & gh @ghArgs
    if ($LASTEXITCODE -ne 0) { throw 'gh release edit failed' }
    Write-Host "released $tag (was a pre-release)"
    & (Join-Path $PSScriptRoot 'release-full.ps1') -NoBuild
    return
}
git -C $repo tag $tag
git -C $repo push -q origin $tag
$ghArgs = @('release', 'create', $tag, $zip, '--repo', 'patatties/gta2-online', '--title', "GTA2 Online $version")
if ($NotesFile) { $ghArgs += @('--notes-file', $NotesFile) } elseif ($Notes) { $ghArgs += @('--notes', $Notes) } else { $ghArgs += '--generate-notes' }
& gh @ghArgs
if ($LASTEXITCODE -ne 0) { throw 'gh release create failed' }
Write-Host "released $tag"
# the full version (whole game in one exe) goes to the PRIVATE repo full-games and OneDrive
& (Join-Path $PSScriptRoot 'release-full.ps1') -NoBuild
