# gta2-online installer: adds the mod to YOUR OWN GTA2 folder. Run it from that folder (install.cmd does).
# What it does, all inside this folder (no registry, nothing elsewhere):
#   - checks that this is GTA2 9.6 (the version the mod is made for)
#   - downloads dgVoodoo2 2.87.6 from its official GitHub release (fixed SHA-256) and puts DDraw.dll and
#     D3DImm.dll here, with a dgVoodoo.conf for GTA2
#   - adds the missing attract-mode file data\attract\attr3.rep (a copy of attr1.rep)
#   - dplayx.dll and steam_api.dll came with the zip, next to this script
# Files it replaces are kept as <name>.gta2online-backup; uninstall.cmd puts them back.
param([switch]$Force)
$ErrorActionPreference = 'Stop'
$dir = $PSScriptRoot
function Say($s) { Write-Host $s }
function Fail($s) { Write-Host ''; Write-Host "ERROR: $s" -ForegroundColor Red; exit 1 }

Say 'gta2-online installer'
Say "GTA2 folder: $dir"
$exe = Join-Path $dir 'gta2.exe'
if (-not (Test-Path $exe)) { Fail 'gta2.exe is not in this folder. Unzip the mod into your GTA2 folder (where gta2.exe is) and run install.cmd there.' }
foreach ($f in 'dplayx.dll', 'steam_api.dll') { if (-not (Test-Path (Join-Path $dir $f))) { Fail "$f is missing: unzip the whole mod zip into this folder." } }

# the versions the mod's in-memory changes are made for (Rockstar's GTA2 9.6 / 9.6f)
$known = @{ 'gta2.exe' = '420AF867036B1A66EF94C54B8DB2E7E654DA359031987C6602BCFA74972E089F';
            'gta2 manager.exe' = 'E1D2A0B31F52E643A0D1AEDCA36346DE45E16660978E6850E316F2137FA0657E' }
foreach ($f in $known.Keys) {
    $p = Join-Path $dir $f
    if (-not (Test-Path $p)) { Fail "$f is missing." }
    if ((Get-FileHash $p -Algorithm SHA256).Hash -ne $known[$f]) {
        if (-not $Force) { Fail "$f is not the GTA2 9.6 version this mod is made for. (install.ps1 -Force installs anyway; parts of the mod then switch themselves off.)" }
        Say "warning: $f is an unknown version, installing anyway (-Force)"
    }
}

# can we write here? (Program Files needs admin rights; the mod also writes its settings into this folder)
$probe = Join-Path $dir 'gta2online-write-test.tmp'
try { Set-Content $probe 'x' -ErrorAction Stop; Remove-Item $probe } catch {
    Fail "Cannot write to $dir. Copy your GTA2 folder somewhere you own (e.g. C:\Games\GTA2) and install there, or run install.cmd as administrator."
}

function Backup($name) {
    $p = Join-Path $dir $name
    $b = "$p.gta2online-backup"
    if ((Test-Path $p) -and -not (Test-Path $b)) { Copy-Item $p $b; Say "  kept the old $name as $name.gta2online-backup" }
}

# dgVoodoo2: GTA2's DirectDraw/Direct3D renderer needs it on modern Windows
$dgvUrl = 'https://github.com/dege-diosg/dgVoodoo2/releases/download/2.87.6/dgVoodoo2_87_6.zip'
$dgvSha = '9AFA493396FEEC7108F42A2D97661EEF96BBAAC5ADDF0DFB5CFBC3001CD76A0A'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "gta2online-dgvoodoo-$PID"
New-Item -ItemType Directory -Force $tmp | Out-Null
try {
    $zip = Join-Path $tmp 'dgVoodoo2.zip'
    Say "downloading dgVoodoo2 2.87.6 from github.com/dege-diosg ..."
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    try { Invoke-WebRequest $dgvUrl -OutFile $zip -UseBasicParsing } catch { Fail "download failed: $($_.Exception.Message)" }
    if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $dgvSha) { Fail 'the dgVoodoo2 download is not the expected file (SHA-256 differs).' }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($pair in @(@('MS/x86/DDraw.dll', 'DDraw.dll'), @('MS/x86/D3DImm.dll', 'D3DImm.dll'), @('dgVoodoo.conf', 'dgVoodoo.conf.default'))) {
            $entry = $z.Entries | Where-Object { $_.FullName -eq $pair[0] }
            if (-not $entry) { Fail "$($pair[0]) not found in the dgVoodoo2 zip." }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $tmp $pair[1]), $true)
        }
    } finally { $z.Dispose() }
    foreach ($f in 'DDraw.dll', 'D3DImm.dll') { Backup $f; Copy-Item (Join-Path $tmp $f) (Join-Path $dir $f) -Force }
    Say '  DDraw.dll and D3DImm.dll (dgVoodoo2) in place'

    # dgVoodoo.conf: its defaults plus what GTA2 needs; a config you already have stays
    $conf = Join-Path $dir 'dgVoodoo.conf'
    if (-not (Test-Path $conf)) {
        $overrides = @{
            'General'    = @{ 'ScalingMode' = 'stretched_ar'; 'KeepWindowAspectRatio' = 'true'; 'CaptureMouse' = 'true' }
            'DirectX'    = @{ 'dgVoodooWatermark' = 'false'; 'VideoCard' = 'internal3D'; 'VRAM' = '256';
                              'DisableAltEnterToToggleScreenMode' = 'false'; 'AppControlledScreenMode' = 'true' }
            'DirectXExt' = @{ 'ExtraEnumeratedResolutions' = 'max, 1280x720, 1366x768, 1600x900, 1920x1080, 2560x1080, 2560x1440, 3440x1440, 3840x2160' }
        }
        $section = ''
        $lines = foreach ($l in Get-Content (Join-Path $tmp 'dgVoodoo.conf.default')) {
            if ($l -match '^\[(.+)\]') { $section = $Matches[1] }
            elseif ($l -match '^(\w+)\s*=' -and $overrides[$section] -and $overrides[$section].ContainsKey($Matches[1])) {
                $l = '{0,-36}= {1}' -f $Matches[1], $overrides[$section][$Matches[1]]
            }
            $l
        }
        Set-Content $conf $lines -Encoding ASCII
        New-Item (Join-Path $dir 'dgVoodoo.conf.gta2online-created') -ItemType File -Force | Out-Null
        Say '  dgVoodoo.conf written (widescreen resolutions, no watermark)'
    } else { Say '  your dgVoodoo.conf is kept' }
} finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }

# Rockstar's release lacks the third attract-mode demo: the game stopped after idling in the menu
$attr3 = Join-Path $dir 'data\attract\attr3.rep'
$attr1 = Join-Path $dir 'data\attract\attr1.rep'
if (-not (Test-Path $attr3) -and (Test-Path $attr1)) {
    Copy-Item $attr1 $attr3
    New-Item "$attr3.gta2online-created" -ItemType File -Force | Out-Null
    Say '  added data\attract\attr3.rep'
}
New-Item -ItemType Directory -Force (Join-Path $dir 'player') | Out-Null

Say ''
Say 'Done. Start "gta2 manager.exe" for settings and network games, or gta2.exe to play.'
Say 'Settings are kept in gta2-settings.ini in this folder (the registry is not used).'
