# LAN test with two game instances on this PC (background: invisible test desktop, no sound; -Visible: windows on
# the user's screen that never take focus/mouse/keyboard, 10% volume):
# GTA2 Manager -> Network -> LAN -> Start Network Game (instance A, host), a second "gta2.exe -N" (B, joins),
# A creates a game, B joins it, A presses Start. Screenshots go to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-lan2'), [switch]$NoStart, [switch]$Steam, [switch]$Visible, [switch]$Hidden, [int]$Bots = 0, [int]$Map = -1,   # -Hidden: no-op (background is the default); -Bots: open slots on the host; -Map: map list index   # -Steam: the Steam protocol instead of LAN
      [switch]$Sync, [int]$SyncEvery = 100, [int]$LanPort = 0, [int]$Nudge = 0, [string]$Keys = '', [int]$Play = 15,
      [ValidateSet('', 'kill', 'quit')][string]$Leave = '', [switch]$Rejoin, [switch]$Cops, [switch]$RandLog, [string]$FakeData = '')   # -Leave: B leaves after -Play s (killed or Esc+Enter); -Rejoin: C takes its place
# -Sync: lockstep desync probe on both (GTA2_SYNCPROBE, mod/dplay/syncprobe.c), checked at the end (synccheck.ps1);
# -Nudge <tick>: the joiner's rand state is changed once at that game tick (proves the check finds a desync);
# -RandLog: every rand() draw logged (GTA2_RANDLOG, mod/dplay/randlog.c) and compared at the end (randdiff.ps1): names the
# first draw that differs; -FakeData <file>: the joiner pretends that game file (e.g. res-6p.scr) has other contents:
# the host must refuse the join (game file check, mod/dplay/datacheck.c), exit code 1 when it does not;
# -Keys: key script for both players after the start (e.g. 'up*2000 left*400 up*1500'); -Play: seconds of game
$ErrorActionPreference = 'Stop'
$t = Join-Path $PSScriptRoot 'gta2.ps1'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
$game = Join-Path $Gta2Dist 'GTA2'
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
$ini = Join-Path $game 'gta2-test-settings.ini'   # -Cops presses the check box: it must start unticked (the host's last choice is saved)
if ($Cops -and (Test-Path $ini)) { (Get-Content $ini) -replace '^"police"=dword:.*', '"police"=dword:00000000' | Set-Content $ini }
$env:GTA2_BOTS = "$Bots"
$env:GTA2_SYNCPROBE = $(if ($Sync) { "$SyncEvery" } else { '' })
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_RANDLOG = $(if ($RandLog) { '1' } else { '' })
$env:GTA2_TEST_FAKEDATA = ''
$env:GTA2_TEST_LANPORT = $(if ($LanPort) { "$LanPort" } else { '' })   # own discovery ports: parallel test runs never see each other's games
$since = Get-Date

if ($Visible) { T start -Exe manager -Visible -Pos '0,0' } else { T start -Exe manager }
T tab -Id 4 -Title 'GTA2 Manager'
Start-Sleep 1
T select -Id 1167 -X $(if ($Steam) { 1 } else { 0 }) -Title 'GTA2 Manager'   # Protocols Available: LAN, Steam (everyone), Steam (friends only)
Start-Sleep 1
T cmd -Id 1297 -Title 'GTA2 Manager'          # Start Network Game
$a = New-Pid 'gta2.exe'
Start-Sleep 4
$since = Get-Date
if ($Nudge) { $env:GTA2_SYNCPROBE_NUDGE = "$Nudge" }   # the joiner only
if ($FakeData) { $env:GTA2_TEST_FAKEDATA = $FakeData }
if ($Visible) { T start -GameArgs '-N' -Visible -Pos '0,520' } else { T start -GameArgs '-N' }
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_TEST_FAKEDATA = ''
$b = New-Pid 'gta2.exe'
Start-Sleep 2
"host A = $a, joiner B = $b"

T text -Proc $a -Title 'Network GTA2' -Id 1004 -Text 'Host'
T cmd -Proc $a -Title 'Network GTA2' -Id 1002     # Create
if ($Map -ge 0) { Start-Sleep 2; T select -Proc $a -Title 'Network GTA2' -Id 1026 -X $Map }
if ($Cops) { Start-Sleep 1; T press -Proc $a -Title 'Network GTA2' -Id 1027 | Out-Null; 'host: Cops on' }   # the lobby's Cops check box
Start-Sleep 3
T text -Proc $b -Title 'Network GTA2' -Id 1004 -Text 'Joiner'
T cmd -Proc $b -Title 'Network GTA2' -Id 1001     # Join (first game in the list)
Start-Sleep 4
T wshot -Proc $a -Title 'Network GTA2' -Out (Join-Path $Out 'lobby-host.png')
T wshot -Proc $b -Title 'Network GTA2' -Out (Join-Path $Out 'lobby-joiner.png')
if ($FakeData) {
    # the host must have refused the joiner, and the joiner must know which file
    $lines = @(Get-Content $log | Select-String "\[($a|$b)\]" | Select-String 'data check|game files|join refused')
    $lines | ForEach-Object { $_.Line.Substring(13) }
    $refused = @($lines | Where-Object { $_.Line -match "\[$a\].*join refused: the joiner's game files differ" }).Count -gt 0
    $told = @($lines | Where-Object { $_.Line -match "\[$b\].*our game files differ" -and $_.Line -match [regex]::Escape($FakeData.ToLower()) }).Count -gt 0
    T stop | Out-Null
    if ($refused -and $told) { "game file check: PASS (join with another $FakeData refused, the joiner was told)"; exit 0 }
    "game file check: FAIL (host refused: $refused, joiner told: $told)"; exit 1
}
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
$pids = @($a, $b)
if ($Leave) {
    # B (joined from the lobby) leaves the running game: its place becomes an open slot (dynamic player slots)
    if ($Leave -eq 'quit') { T keys -Id $b -Keys 'esc' | Out-Null; Start-Sleep 1; T keys -Id $b -Keys 'enter' | Out-Null; "joiner B quits (Esc, Enter)" }
    else { Stop-Process -Id $b -Force; "joiner B killed" }
    Start-Sleep 8
    try { T shot -Id $a -Out (Join-Path $Out "after-leave-$a.png") | Out-Null } catch { "no frame from $a : $_" }
    if ($Leave -eq 'quit') { Stop-Process -Id $b -Force -ErrorAction SilentlyContinue }
    if ($Rejoin) {
        # C joins the running game in B's place: it recomputes B's inputs from the recording, then plays
        $since = Get-Date
        if ($Visible) { T start -GameArgs '-N' -Visible -Pos '0,520' | Out-Null } else { T start -GameArgs '-N' | Out-Null }
        $c = New-Pid 'gta2.exe'
        Start-Sleep 3
        T text -Proc $c -Title 'Network GTA2' -Id 1004 -Text 'Again' | Out-Null
        Start-Sleep 3
        T cmd -Proc $c -Title 'Network GTA2' -Id 1001 | Out-Null   # Join (first game in the list)
        "joiner C = $c"
        $pids += $c
        Start-Sleep 12
        if ($Keys) { T keys -Id $c -Keys $Keys | Out-Null; "keys to C: $Keys" }
        Start-Sleep 10
        foreach ($p in $a, $c) { try { T shot -Id $p -Out (Join-Path $Out "rejoin-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
    }
    $rx = ($pids -join '|')
    Get-Content $log | Select-String "\[($rx)\]" | Select-String 'slots:|dropin:|FAULT' | Select-Object -Last 20 | ForEach-Object { $_.Line.Substring(13) }
}
if ($Sync) { foreach ($p in $pids[1..($pids.Count - 1)]) { & (Join-Path $PSScriptRoot 'synccheck.ps1') -Pids $a, $p } }
if ($RandLog) { foreach ($p in $pids[1..($pids.Count - 1)]) { & (Join-Path $PSScriptRoot 'randdiff.ps1') -Pids $a, $p -Dir $game } }
