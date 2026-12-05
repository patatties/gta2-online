# LAN test with two game instances on this PC (visible test windows that never take focus/mouse/keyboard):
# GTA2 Manager -> Network -> LAN -> Start Network Game (instance A, host), a second "gta2.exe -N" (B, joins),
# A creates a game, B joins it, A presses Start. Screenshots go to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-lan2'), [switch]$NoStart, [switch]$Steam, [switch]$Hidden, [int]$Bots = 0, [int]$Map = -1,   # -Hidden: invisible desktop, no sound; -Bots: open slots on the host; -Map: map list index   # -Steam: the Steam protocol instead of LAN
      [switch]$Sync, [int]$SyncEvery = 100, [int]$LanPort = 0, [int]$Nudge = 0, [string]$Keys = '', [int]$Play = 15,
      [string]$Password = '', [string]$JoinPassword = $null)
# -Sync: lockstep desync probe on both (GTA2_SYNCPROBE, mod/dplay/syncprobe.c), checked at the end (synccheck.ps1);
# -Nudge <tick>: the joiner's rand state is changed once at that game tick (proves the check finds a desync);
# -Keys: key script for both players after the start (e.g. 'up*2000 left*400 up*1500'); -Play: seconds of game
# -Password: the host's game password; -JoinPassword: what the joiner answers (default: the same; '' = it has none)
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
$env:GTA2_SYNCPROBE = $(if ($Sync) { "$SyncEvery" } else { '' })
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_TEST_LANPORT = $(if ($LanPort) { "$LanPort" } else { '' })   # own discovery ports: parallel test runs never see each other's games
$env:GTA2_TEST_PASSWORD = $Password            # host (mod/dplay/password.c: no password window in test mode)
if ($null -eq $JoinPassword) { $JoinPassword = $Password }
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
if ($Nudge) { $env:GTA2_SYNCPROBE_NUDGE = "$Nudge" }   # the joiner only
$env:GTA2_TEST_PASSWORD = $JoinPassword
if ($Hidden) { T start -GameArgs '-N' -Hidden } else { T start -GameArgs '-N' -Pos '0,520' }
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_TEST_PASSWORD = ''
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
if ($Keys) {
    Start-Sleep 8
    foreach ($p in $a, $b) { T keys -Id $p -Keys $Keys | Out-Null }
    "keys to both: $Keys"
    Start-Sleep ([Math]::Max(1, $Play - 8))
} else { Start-Sleep $Play }
T list
foreach ($p in $a, $b) {
    try { T shot -Id $p -Out (Join-Path $Out "game-$p.png") } catch { "no frame from $p : $_" }
}
Get-Content $log | Select-String "\[($a|$b)\]" | Select-String -NotMatch 'test: (mode|Open|Find)|sync: frame' | Select-Object -Last 25 | ForEach-Object { $_.Line.Substring(13) }
if ($Sync) { & (Join-Path $PSScriptRoot 'synccheck.ps1') -Pids $a, $b }
