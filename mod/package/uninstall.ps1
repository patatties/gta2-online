# gta2-online uninstaller: removes the mod's files from this GTA2 folder and puts back what install.ps1 replaced.
# Your saves (player\) and settings (gta2-settings.ini) stay; delete them yourself if you want.
$ErrorActionPreference = 'Stop'
$dir = $PSScriptRoot
function Say($s) { Write-Host $s }

Say "gta2-online uninstaller ($dir)"
foreach ($f in 'dplayx.dll', 'steam_api.dll', 'DDraw.dll', 'D3DImm.dll') {
    $p = Join-Path $dir $f
    $b = "$p.gta2online-backup"
    if (Test-Path $b) { Move-Item $b $p -Force; Say "  restored the old $f" }
    elseif (Test-Path $p) { Remove-Item $p -Force; Say "  removed $f" }
}
foreach ($f in 'dgVoodoo.conf', 'data\attract\attr3.rep') {
    $p = Join-Path $dir $f
    if (Test-Path "$p.gta2online-created") {
        Remove-Item $p -Force -ErrorAction SilentlyContinue
        Remove-Item "$p.gta2online-created" -Force
        Say "  removed $f"
    }
}
foreach ($f in 'gta2-online.log') { $p = Join-Path $dir $f; if (Test-Path $p) { Remove-Item $p -Force } }
Say ''
Say 'Done. gta2-settings.ini and player\ (saves) were kept. install.ps1, uninstall.ps1 and the .cmd files can be deleted.'
