# Stages the release assets of <version> in work\release-<version>\: the mod zip, the repack stub,
# checksums.txt (SHA-256 of every asset) and twofly.json. release-full.ps1 and release.ps1 upload these
# to patatties/gta2-online; GTA2.exe reads the zip, the stub and checksums.txt from the release.
param([string]$Version)
$ErrorActionPreference = 'Stop'
$mod = Split-Path -Parent $PSScriptRoot
if (-not $Version) { $Version = (Get-Content (Join-Path $mod 'VERSION') -Raw).Trim() }
. (Join-Path $mod 'paths.ps1')
$repo = Split-Path -Parent $mod
$stage = Join-Path $Gta2Work "release-$Version"
$zip = Join-Path $Gta2Dist "gta2-online-$Version.zip"
$stub = Join-Path $Gta2Dist "gta2-repack-stub-$Version.exe"
$twofly = Join-Path $repo 'twofly.json'
foreach ($f in $zip, $stub, $twofly) {
    if (-not (Test-Path -LiteralPath $f)) { throw "Missing release asset $f (run mod\build.ps1 first)" }
}
$manifest = Get-Content $twofly -Raw | ConvertFrom-Json
if ($manifest.version -ne $Version) { throw "twofly.json says $($manifest.version), not ${Version}: update mod\twofly.json" }
# the stub must be the small launcher exe, never a full repack
if ((Get-Item $stub).Length -gt 8MB) { throw "$stub is too large to be a launcher stub" }
$head = [IO.File]::ReadAllBytes($stub)[0..1]
if ($head[0] -ne 0x4D -or $head[1] -ne 0x5A) { throw "$stub is not a PE exe" }

Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
foreach ($f in $zip, $stub, $twofly) { Copy-Item $f $stage -Force }

$lines = foreach ($name in "gta2-online-$Version.zip", "gta2-repack-stub-$Version.exe", 'twofly.json') {
    $h = (Get-FileHash (Join-Path $stage $name) -Algorithm SHA256).Hash.ToLowerInvariant()
    "$h  $name"
}
[IO.File]::WriteAllText((Join-Path $stage 'checksums.txt'), (($lines -join "`n") + "`n"), [Text.Encoding]::ASCII)
"staged $Version in $stage"
Get-ChildItem $stage | ForEach-Object { "  $($_.Name) ($('{0:N0}' -f ($_.Length / 1KB)) KB)" }
