# Drop-in test (background: invisible test desktop, no sound; -Visible: windows on the user's screen): A hosts alone with an open slot and starts the game; after
# -Wait seconds B joins the running game, catches up and takes over the slot. Screenshots and log lines to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-dropin'), [int]$Map = 0, [int]$Wait = 20, [int]$After = 25, [switch]$Visible, [switch]$Hidden, [string]$HostKeys = 'up*2000 right*300 up*2000', [string]$JoinKeys = '',   # -Hidden: no-op (background is the default); -HostKeys before the join, -JoinKeys after the handover
      [switch]$Sync, [int]$SyncEvery = 100, [int]$LanPort = 0, [ValidateSet('', 'kill', 'quit', 'freeze')][string]$Leave = '', [switch]$Rejoin,
      [int]$TimeLimit = 0, [switch]$Third, [int]$EndWait = 0, [switch]$RandLog)   # -RandLog: rand() draw logs compared at the end (randdiff.ps1)
# -TimeLimit <minutes>: the game's time limit (the default ends a test game near frame 1830); -Third: a second joiner D
# ('Third') drops in while B plays, three players at once; -EndWait <s>: at the end wait, then screenshots of every
# machine still running (end screen when the time limit is over)
# -Sync: lockstep desync probe on both (GTA2_SYNCPROBE, mod/dplay/syncprobe.c); at the end synccheck.ps1 compares the
# joiner's recomputed ticks with the host's (same tick numbers: the joiner's game counts from 0 like the host's)
# -Leave kill|quit|freeze: after -After seconds B leaves (process killed, Esc + Enter in the game, or suspended); -Rejoin: then C joins the
# freed place (dynamic player slots, mod/dplay/slots.c); -Sync compares every joiner with the host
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
$env:GTA2_BOTS = '0'
$env:GTA2_SYNCPROBE = $(if ($Sync) { "$SyncEvery" } else { '' })
$env:GTA2_SYNCPROBE_NUDGE = ''
$env:GTA2_RANDLOG = $(if ($RandLog) { '1' } else { '' })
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
if ($TimeLimit) { T text -Proc $a -Title 'Network GTA2' -Id 1038 -Text "$TimeLimit" | Out-Null; Start-Sleep 1 }
T cmd -Proc $a -Title 'Network GTA2' -Id 1021    # Start: free places become open slots
Start-Sleep $Wait
"host A = $a, game running $Wait s"
if ($HostKeys) { T keys -Id $a -Keys $HostKeys | Out-Null }

function Join-Game($name, $shot) {
    $script:since = Get-Date
    if ($Visible) { T start -GameArgs '-N' -Visible -Pos '0,520' | Out-Null } else { T start -GameArgs '-N' | Out-Null }
    $p = New-Pid 'gta2.exe'
    Start-Sleep 3
    T text -Proc $p -Title 'Network GTA2' -Id 1004 -Text $name | Out-Null
    Start-Sleep 3
    if ($shot) { T wshot -Proc $p -Title 'Network GTA2' -Out (Join-Path $Out $shot) | Out-Null }
    T cmd -Proc $p -Title 'Network GTA2' -Id 1001 | Out-Null   # Join (first game in the list)
    $p
}
$b = Join-Game 'Late' 'join-list.png'
"joiner B = $b"
Start-Sleep 12
if ($JoinKeys) { T keys -Id $b -Keys $JoinKeys | Out-Null; "keys to the joiner: $JoinKeys" }
Start-Sleep ([Math]::Max(1, $After - 12))
foreach ($p in $a, $b) { try { T shot -Id $p -Out (Join-Path $Out "game-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
$pids = @($a, $b)
if ($Third) {
    $d = Join-Game 'Third' ''
    "joiner D = $d"
    $pids += $d
    Start-Sleep 9   # D's join line (10 s) on the others
    foreach ($p in $a, $b) { try { T shot -Id $p -Out (Join-Path $Out "joined-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
    Start-Sleep ([Math]::Max(1, $After - 9))
    foreach ($p in $a, $b, $d) { try { T shot -Id $p -Out (Join-Path $Out "three-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
}
if ($Leave) {
    # B leaves the running game: its ped goes at an agreed tick on the host, the place is free again
    if ($Leave -eq 'quit') { T keys -Id $b -Keys 'esc' | Out-Null; Start-Sleep 1; T keys -Id $b -Keys 'enter' | Out-Null; "joiner B quits (Esc, Enter)" }
    elseif ($Leave -eq 'freeze') {   # hangs without closing its connection: the host gives up on it after 4 s without input
        Add-Type -Name Nt -Namespace G2 -MemberDefinition '[DllImport("ntdll")] public static extern int NtSuspendProcess(IntPtr h);'
        [G2.Nt]::NtSuspendProcess((Get-Process -Id $b).Handle) | Out-Null; "joiner B frozen (suspended)"
    } else { Stop-Process -Id $b -Force; "joiner B killed" }
    Start-Sleep $(if ($Leave -eq 'quit') { 3 } else { 8 })
    foreach ($p in @($pids | Where-Object { $_ -ne $b })) { try { T shot -Id $p -Out (Join-Path $Out "after-leave-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
    if ($Leave -in 'quit', 'freeze') { Start-Sleep 2; Stop-Process -Id $b -Force -ErrorAction SilentlyContinue }
    if ($Rejoin) {
        # C takes the freed place: it recomputes the game incl. B's inputs and B's leave, then plays
        $c = Join-Game 'Again' 'rejoin-list.png'
        "joiner C = $c"
        $pids += $c
        Start-Sleep 12
        if ($JoinKeys) { T keys -Id $c -Keys $JoinKeys | Out-Null; "keys to joiner C: $JoinKeys" }
        Start-Sleep ([Math]::Max(1, $After - 12))
        foreach ($p in $a, $c) { try { T shot -Id $p -Out (Join-Path $Out "rejoin-$p.png") | Out-Null } catch { "no frame from $p : $_" } }
    }
}
if ($EndWait) {
    Start-Sleep $EndWait
    foreach ($p in $pids) { if (Get-Process -Id $p -ErrorAction SilentlyContinue) { try { T shot -Id $p -Out (Join-Path $Out "end-$p.png") | Out-Null } catch { "no frame from $p : $_" } } }
}
$rx = ($pids -join '|')
Get-Content $log | Select-String "\[($rx)\]" | Select-String 'dropin|bots:|session:|lobby:|slots:|FAULT|left' | Select-Object -Last 40 | ForEach-Object { $_.Line.Substring(13) }
if ($Sync) { foreach ($p in $pids[1..($pids.Count - 1)]) { & (Join-Path $PSScriptRoot 'synccheck.ps1') -Pids $a, $p } }
if ($RandLog) { foreach ($p in $pids[1..($pids.Count - 1)]) { & (Join-Path $PSScriptRoot 'randdiff.ps1') -Pids $a, $p -Dir $game } }
