# LAN test with two game instances on this PC (visible test windows that never take focus/mouse/keyboard):
# GTA2 Manager -> Network -> LAN -> Start Network Game (instance A, host), a second "gta2.exe -N" (B, joins),
# A creates a game, B joins it, A presses Start. Screenshots go to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-lan2'), [switch]$NoStart, [switch]$Steam, [switch]$Hidden, [int]$Bots = 0, [int]$Map = -1)   # -Hidden: invisible desktop, no sound; -Bots: open slots on the host; -Map: map list index   # -Steam: the Steam protocol instead of LAN
$ErrorActionPreference = 'Stop'
$t = Join-Path $PSScriptRoot 'gta2.ps1'
$game = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'dist\GTA2'
$log = Join-Path $game 'gta2-online.log'
New-Item -ItemType Directory -Force $Out | Out-Null
function T { & $t @args }
function New-Pid($exe) {   # newest process of the game folder with this exe name, started after $since
    for ($i = 0; $i -lt 50; $i++) {
        $p = Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$game\$exe" -and $_.StartTime -gt $since -and (Test-Path (Join-Path $game "gta2-test-$($_.Id).run")) } | Sort-Object StartTime | Select-Object -Last 1
        if ($p) { return $p.Id }
        Start-Sleep -Milliseconds 200
    }
    throw "no new $exe"
}

T stop | Out-Null
$env:GTA2_BOTS = "$Bots"
$since = Get-Date

if ($Hidden) { T start -Exe manager -Hidden } else { T start -Exe manager -Pos '0,0' }
T tab -Id 4 -Title 'GTA2 Manager'
Start-Sleep 1
T select -Id 1167 -X $(if ($Steam) { 1 } else { 0 }) -Title 'GTA2 Manager'   # Protocols Available: LAN, Steam
Start-Sleep 1
T cmd -Id 1297 -Title 'GTA2 Manager'          # Start Network Game
$a = New-Pid 'gta2.exe'
Start-Sleep 4
$since = Get-Date
if ($Hidden) { T start -GameArgs '-N' -Hidden } else { T start -GameArgs '-N' -Pos '0,520' }
$b = New-Pid 'gta2.exe'
Start-Sleep 2
"host A = $a, joiner B = $b"

T text -Proc $a -Title 'Network GTA2' -Id 1004 -Text 'Host'
T cmd -Proc $a -Title 'Network GTA2' -Id 1002     # Create
if ($Map -ge 0) { Start-Sleep 2; T select -Proc $a -Title 'Network GTA2' -Id 1026 -X $Map }
Start-Sleep 3
T text -Proc $b -Title 'Network GTA2' -Id 1004 -Text 'Joiner'
T cmd -Proc $b -Title 'Network GTA2' -Id 1001     # Join (first game in the list)
Start-Sleep 4
T wshot -Proc $a -Title 'Network GTA2' -Out (Join-Path $Out 'lobby-host.png')
T wshot -Proc $b -Title 'Network GTA2' -Out (Join-Path $Out 'lobby-joiner.png')
if ($NoStart) { return }
T cmd -Proc $a -Title 'Network GTA2' -Id 1021     # Start
Start-Sleep 15
T list
foreach ($p in $a, $b) {
    try { T shot -Id $p -Out (Join-Path $Out "game-$p.png") } catch { "no frame from $p : $_" }
}
Get-Content $log | Select-String "\[($a|$b)\]" | Select-String -NotMatch 'test: (mode|Open|Find)' | Select-Object -Last 25 | ForEach-Object { $_.Line.Substring(13) }
