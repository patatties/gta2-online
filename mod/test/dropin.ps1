# Drop-in test (background: invisible test desktop, no sound; -Visible: windows on the user's screen): A hosts alone with an open slot and starts the game; after
# -Wait seconds B joins the running game, catches up and takes over the slot. Screenshots and log lines to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-dropin'), [int]$Map = 0, [int]$Wait = 20, [int]$After = 25, [switch]$Visible, [switch]$Hidden, [string]$HostKeys = 'up*2000 right*300 up*2000', [string]$JoinKeys = '',   # -Hidden: no-op (background is the default); -HostKeys before the join, -JoinKeys after the handover
      [switch]$Sync, [int]$SyncEvery = 100, [int]$LanPort = 0)
# -Sync: lockstep desync probe on both (GTA2_SYNCPROBE, mod/dplay/syncprobe.c); at the end synccheck.ps1 compares the
# joiner's recomputed ticks with the host's (same tick numbers: the joiner's game counts from 0 like the host's)
$ErrorActionPreference = 'Stop'
$t = Join-Path $PSScriptRoot 'gta2.ps1'
$game = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'dist\GTA2'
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
$env:GTA2_BOTS = '0'
$env:GTA2_SYNCPROBE = $(if ($Sync) { "$SyncEvery" } else { '' })
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_TEST_LANPORT = $(if ($LanPort) { "$LanPort" } else { '' })   # own discovery ports: parallel test runs never see each other's games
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
T select -Proc $a -Title 'Network GTA2' -Id 1026 -X $Map
Start-Sleep 1
T cmd -Proc $a -Title 'Network GTA2' -Id 1021    # Start: free places become open slots
Start-Sleep $Wait
"host A = $a, game running $Wait s"
if ($HostKeys) { T keys -Id $a -Keys $HostKeys | Out-Null }

$since = Get-Date
if ($Visible) { T start -GameArgs '-N' -Visible -Pos '0,520' } else { T start -GameArgs '-N' }
$b = New-Pid 'gta2.exe'
Start-Sleep 3
T text -Proc $b -Title 'Network GTA2' -Id 1004 -Text 'Late'
Start-Sleep 3
T wshot -Proc $b -Title 'Network GTA2' -Out (Join-Path $Out 'join-list.png')
T cmd -Proc $b -Title 'Network GTA2' -Id 1001    # Join (first game in the list)
"joiner B = $b"
Start-Sleep 12
if ($JoinKeys) { T keys -Id $b -Keys $JoinKeys | Out-Null; "keys to the joiner: $JoinKeys" }
Start-Sleep ([Math]::Max(1, $After - 12))
foreach ($p in $a, $b) { try { T shot -Id $p -Out (Join-Path $Out "game-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
Get-Content $log | Select-String "\[($a|$b)\]" | Select-String 'dropin|bots:|session:|lobby:|FAULT|left' | Select-Object -Last 25 | ForEach-Object { $_.Line.Substring(13) }
if ($Sync) { & (Join-Path $PSScriptRoot 'synccheck.ps1') -Pids $a, $b }
