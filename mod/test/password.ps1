# Game password test (background: invisible test desktop, no sound): A hosts a LAN game with a password
# (GTA2 Manager -> Network -> LAN -> Start Network Game, "Password" field, Create).
#   B ("Network GTA2" list) sees it marked "(password)", presses Join, gets the "Password" dialog, types a wrong
#   password (refused, the dialog asks again), then the right one and joins.
#   C types the right password in the list's Password field before Join: joins without the dialog.
#   D presses Join and cancels the dialog: no join.
# -DropIn: A starts the game alone (free places become open slots); B joins the running game, wrong then right.
# -Steam: the same over "Steam (everyone)": A hosts a public lobby with a password, B (same Steam account) only checks
# that its list shows the game marked "(password)" (joining over Steam needs a second account).
# Screenshots and log lines go to -Out.
param([string]$Out = (Join-Path $env:TEMP 'gta2-password'), [int]$LanPort = 25400, [string]$Password = 'secret1', [switch]$DropIn,
      [int]$Map = 0, [switch]$Steam)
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
function Start-Joiner {
    $script:since = Get-Date
    T start -GameArgs '-N' | Out-Null
    $p = New-Pid 'gta2.exe'
    Start-Sleep 4
    $p
}
function Shot($p, $title, $name) { try { T wshot -Proc $p -Title $title -Out (Join-Path $Out $name) | Out-Null; "screenshot $name" } catch { "no screenshot $name : $_" } }
function Has-Window($p, $title) { (T list -Proc $p) -match $title }

T stop | Out-Null
$env:GTA2_BOTS = '0'
$env:GTA2_SYNCPROBE = ''
$env:GTA2_TEST_LANPORT = "$LanPort"
$since = Get-Date
T start -Exe manager | Out-Null
T tab -Id 4 -Title 'GTA2 Manager'
Start-Sleep 1
T select -Id 1167 -X $(if ($Steam) { 1 } else { 0 }) -Title 'GTA2 Manager'     # LAN or Steam (everyone)
Start-Sleep 1
T cmd -Id 1297 -Title 'GTA2 Manager'             # Start Network Game
$a = New-Pid 'gta2.exe'
Start-Sleep 4
T text -Proc $a -Title 'Network GTA2' -Id 1004 -Text 'Host'
T text -Proc $a -Title 'Network GTA2' -Id 31330 -Text $Password      # the Password field (passui.c)
Shot $a 'Network GTA2' 'host-password-field.png'
T cmd -Proc $a -Title 'Network GTA2' -Id 1002    # Create
Start-Sleep 3
if ($DropIn) {
    T select -Proc $a -Title 'Network GTA2' -Id 1026 -X $Map
    Start-Sleep 1
    T cmd -Proc $a -Title 'Network GTA2' -Id 1021    # Start: free places become open slots
    Start-Sleep 15
    "host A = $a, game running"
}

# B: list, Join -> dialog, wrong password, then the right one
$b = Start-Joiner
"joiner B = $b"
T text -Proc $b -Title 'Network GTA2' -Id 1004 -Text 'Joiner'
if ($Steam) { Start-Sleep 8 }                       # the public lobby list comes every 3 s
Shot $b 'Network GTA2' 'list-marked.png'
if ($Steam) { Start-Sleep 2; Shot $b 'Network GTA2' 'list-marked2.png' }
if ($Steam) {
    Get-Content $log | Select-String "\[($a|$b)\]" | Select-String 'password|session:|lobby data|public game' | Select-Object -Last 20 | ForEach-Object { $_.Line.Substring(13) }
    return
}
T cmd -Proc $b -Title 'Network GTA2' -Id 1001    # Join (first game in the list)
Start-Sleep 2
Shot $b '^Password$' 'ask.png'
T text -Proc $b -Title '^Password$' -Id 31333 -Text 'wrong-one'
T cmd -Proc $b -Title '^Password$' -Id 1         # Join
Start-Sleep 3
Shot $b '^Password$' 'ask-wrong.png'
T text -Proc $b -Title '^Password$' -Id 31333 -Text $Password
T cmd -Proc $b -Title '^Password$' -Id 1
Start-Sleep 5
$bAsks = Has-Window $b '''Password'''
"B: password dialog still open: $bAsks"
Shot $b 'Network GTA2' 'joiner-after.png'

if (-not $DropIn) {
    # C: the right password typed in the list's Password field: no dialog
    $c = Start-Joiner
    "joiner C = $c"
    T text -Proc $c -Title 'Network GTA2' -Id 1004 -Text 'FieldJoin'
    T text -Proc $c -Title 'Network GTA2' -Id 31330 -Text $Password
    T cmd -Proc $c -Title 'Network GTA2' -Id 1001
    Start-Sleep 5
    "C: password dialog open: $(Has-Window $c '''Password''')"
    Shot $c 'Network GTA2' 'fieldjoin-after.png'
    # D: Join, then Cancel in the dialog
    $d = Start-Joiner
    "joiner D = $d"
    T text -Proc $d -Title 'Network GTA2' -Id 1004 -Text 'Cancels'
    T cmd -Proc $d -Title 'Network GTA2' -Id 1001
    Start-Sleep 2
    T cmd -Proc $d -Title '^Password$' -Id 2         # Cancel
    Start-Sleep 3
    T list -Proc $d
    Shot $d '.' 'cancel-after.png'
    Shot $a 'Network GTA2' 'host-lobby.png'
} else {
    Start-Sleep 15
    foreach ($p in $a, $b) { try { T shot -Id $p -Out (Join-Path $Out "game-$p.png") | Out-Null; "frame game-$p.png" } catch { "no frame from $p : $_" } }
}
$pids = @($a, $b, $c, $d) | Where-Object { $_ }
Get-Content $log | Select-String "\[($($pids -join '|'))\]" | Select-String 'password|session:|dropin|FAULT|DP::Open' | Select-Object -Last 40 | ForEach-Object { $_.Line.Substring(13) }
