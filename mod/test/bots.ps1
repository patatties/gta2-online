# Open-slot test: one host alone with -Bots open slots (GTA2_BOTS) creates a LAN game and starts it.
# -Ai <n>: n of the empty places are played by computer players (GTA2_AIBOTS, mod/dplay/bots.c); with the lobby's
# own Start (dynamic slots) every free place is filled anyway, so -Bots 0 -Ai 3 is a host with three bots.
# Runs in the background (invisible test desktop, no sound; -Visible: on the user's screen). Screenshots and the host's log lines go to -Out.
param([int]$Ai = 0, [int]$Bots = 1, [string]$Out = (Join-Path $env:TEMP 'gta2-bots'), [int]$Map = -1, [int]$Seconds = 15, [switch]$Visible, [switch]$Hidden,   # -Hidden: no-op
      [int]$TimeLimit = 0, [int]$LanPort = 0, [int]$Shots = 1)   # -TimeLimit <minutes> (else the test settings' limit); -Shots: screenshots spread over -Seconds
$ErrorActionPreference = 'Stop'
$t = Join-Path $PSScriptRoot 'gta2.ps1'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
$game = Join-Path $Gta2Dist 'GTA2'
$log = Join-Path $game 'gta2-online.log'
New-Item -ItemType Directory -Force $Out | Out-Null
function T { & $t @args }
function New-Pid($exe) {
    for ($i = 0; $i -lt 50; $i++) {
        $p = Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$game\$exe" -and $_.StartTime -gt $since -and (Test-Path (Join-Path $game "gta2-test-$($_.Id).run")) } | Sort-Object StartTime | Select-Object -Last 1
        if ($p) { return $p.Id }
        Start-Sleep -Milliseconds 200
    }
    throw "no new $exe"
}

T stop | Out-Null
$env:GTA2_TEST_LANPORT = $(if ($LanPort) { "$LanPort" } else { '' })   # own discovery ports for parallel test runs
if ($Bots -gt 0) { $env:GTA2_BOTS = "$Bots" } else { Remove-Item Env:GTA2_BOTS -ErrorAction SilentlyContinue }
if ($Ai -gt 0) { $env:GTA2_AIBOTS = "$Ai" } else { Remove-Item Env:GTA2_AIBOTS -ErrorAction SilentlyContinue }
$since = Get-Date
if ($Visible) { T start -Exe manager -Visible -Pos '0,0' } else { T start -Exe manager }
T tab -Id 4 -Title 'GTA2 Manager'
Start-Sleep 1
T select -Id 1167 -X 0 -Title 'GTA2 Manager'     # LAN
Start-Sleep 1
T cmd -Id 1297 -Title 'GTA2 Manager'             # Start Network Game
$a = New-Pid 'gta2.exe'
Start-Sleep 4
T text -Proc $a -Title 'Network GTA2' -Id 1004 -Text 'Host'
T cmd -Proc $a -Title 'Network GTA2' -Id 1002    # Create
Start-Sleep 3
if ($Map -ge 0) { T select -Proc $a -Title 'Network GTA2' -Id 1026 -X $Map; Start-Sleep 1 }
if ($TimeLimit) { T text -Proc $a -Title 'Network GTA2' -Id 1038 -Text "$TimeLimit" | Out-Null; Start-Sleep 1 }
T wshot -Proc $a -Title 'Network GTA2' -Out (Join-Path $Out 'lobby.png')
T dump -Proc $a -Title 'Network GTA2' | Select-String 'Start|Required|Player' | ForEach-Object { "$_" }
T cmd -Proc $a -Title 'Network GTA2' -Id 1021    # Start
for ($s = 1; $s -le $Shots; $s++) {
    Start-Sleep ([int]($Seconds / $Shots))
    $name = if ($Shots -gt 1) { "game$s.png" } else { 'game.png' }
    try { T shot -Id $a -Out (Join-Path $Out $name) | Out-Null } catch { "no frame: $_" }
}
Get-Content $log | Select-String "\[$a\]" | Select-String 'bots:|session:|FAULT|crash' | Select-Object -Last 400 | ForEach-Object { $_.Line.Substring(13) }
"host = $a"
