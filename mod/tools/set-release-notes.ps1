# Rewrites the TEXT of published GitHub releases of patatties/gta2-online from mod\release-notes\<version>.txt:
# "What's new in <version>", the player-facing lines, then "Build: " and the old text. Tags, assets and the
# latest state are not touched. Skips releases that already start with "What's new".
#   .\mod\tools\set-release-notes.ps1 [-Version 0.4.88]     (without -Version: every release that has a notes file)
param([string]$Version = '')
$ErrorActionPreference = 'Stop'
$dir = Join-Path (Split-Path -Parent $PSScriptRoot) 'release-notes'
$files = if ($Version) { Get-Item (Join-Path $dir "$Version.txt") } else { Get-ChildItem $dir -Filter '*.txt' }
foreach ($f in $files) {
    $v = $f.BaseName
    $old = gh release view "v$v" --repo patatties/gta2-online --json body --jq .body 2>$null
    if ($LASTEXITCODE -ne 0) { "v${v}: no release, skipped"; continue }
    if ($old -like "What's new*") { "v${v}: already has player notes"; continue }
    $changes = (Get-Content $f.FullName -Raw -Encoding UTF8).Trim()
    $tmp = New-TemporaryFile
    Set-Content $tmp "What's new in $v`n$changes`n`nBuild: $old" -Encoding UTF8
    gh release edit "v$v" --repo patatties/gta2-online --notes-file $tmp | Out-Null
    Remove-Item $tmp
    if ($LASTEXITCODE -ne 0) { "v${v}: FAILED" } else { "v${v}: notes updated" }
}
