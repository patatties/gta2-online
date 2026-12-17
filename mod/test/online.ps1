# GTA2 Manager > Online test (background: invisible test desktop, no sound), on 127.0.0.1:
#   A: GTA2 Manager, Online tab: host settings (map Industrial, Points 20000, time 5, Fast, 2 bots, Cops, password),
#      Host game -> gta2.exe -N starts, presses Create (netauto.c); the host lobby must show exactly those settings
#      and the game must be hosted with a password; the settings file must hold them.
#   B: a second GTA2 Manager, Online tab: A's game must be listed ("(password)", players, map);
#      select it, Join -> gta2.exe -N lists only that host's game, presses Join, the password dialog asks (typed),
#      B is in A's lobby; Recent1 = "lan:127.0.0.1|<game>".
#   Favourites in B: Add address..., Rename..., Remove, Favourite on the found game (Favorite1 in the settings file).
#   Not hosting: a favourite at 127.0.0.2, Join -> after 20 s "Game not found" and the list shows every game.
# Exit code 0 when every check passes. Leaves the processes running for a look (mod\test\gta2.ps1 stop).
param([string]$Out = (Join-Path $env:TEMP 'gta2-online'), [int]$LanPort = 47400, [string]$Password = 'abc', [switch]$SkipNotFound)
$ErrorActionPreference = 'Stop'
$t = Join-Path $PSScriptRoot 'gta2.ps1'
$dump = Join-Path $PSScriptRoot 'dlgdump.ps1'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
$game = Join-Path $Gta2Dist 'GTA2'
$log = Join-Path $game 'gta2-online.log'
$ini = Join-Path $game 'gta2-test-settings.ini'
New-Item -ItemType Directory -Force $Out | Out-Null
function T { & $t @args }
$fails = New-Object System.Collections.Generic.List[string]
function Check($ok, $what) { if ($ok) { "PASS  $what" } else { "FAIL  $what"; $fails.Add($what) } }
function Dump($p, $title) { @((& $dump -Proc $p -Title $title) -split "`n") }
function Rows($p) { @(Dump $p 'GTA2 Manager' | Where-Object { $_ -match '^\s+\[\d+\] .*\|' } | ForEach-Object { $_.Trim() }) }
function IniValue($name) { $l = Get-Content $ini | Where-Object { $_ -match "^""$name""=" } | Select-Object -First 1; if ($l) { $l.Substring($l.IndexOf('=') + 1) } else { '' } }
function New-Game($since) {   # the gta2.exe GTA2 Manager started after $since (a test process: it has its .run file)
    for ($i = 0; $i -lt 50; $i++) {
        $p = Get-Process gta2 -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$game\*" -and $_.StartTime -gt $since -and (Test-Path (Join-Path $game "gta2-test-$($_.Id).run")) } | Select-Object -First 1
        if ($p) { return $p.Id }
        Start-Sleep -Milliseconds 200
    }
    throw 'GTA2 Manager did not start gta2.exe'
}
function Start-Manager {
    $m = (T start -Exe manager) -replace '.*pid (\d+).*', '$1'
    Start-Sleep 3
    T tab -Proc $m -Id 5 -Title 'GTA2 Manager' | Out-Null   # Welcome Video Audio Control Network Online Improvements
    Start-Sleep 1
    [int]$m
}
# Online tab ids (mod/dplay/onlineui.c)
$NAME = 0x7B03; $MAP = 0x7B06; $MODE = 0x7B08; $SPEED = 0x7B0A; $TARGET = 0x7B0C; $TIME = 0x7B0E; $BOTS = 0x7B10
$COPS = 0x7B11; $PASS = 0x7B13; $HOSTBTN = 0x7B14; $LIST = 0x7B16; $JOIN = 0x7B17; $ADD = 0x7B19; $FAV = 0x7B1A
$RENAME = 0x7B1B; $REMOVE = 0x7B1C; $D_NAME = 0x7B1F; $D_ADDR = 0x7B21

T stop | Out-Null
if (Test-Path $ini) {   # a clean start: no favourites or recent games, Cops off (the check box is pressed below)
    (Get-Content $ini) | Where-Object { $_ -notmatch '^"(Favorite|Recent)\d+"=' } | ForEach-Object { $_ -replace '^"police"=dword:.*', '"police"=dword:00000000' } | Set-Content $ini
}
$env:GTA2_TEST_LANPORT = "$LanPort"
$env:GTA2_BOTS = ''

# ---- A hosts from the Online tab
$a = Start-Manager
"manager A = $a"
T text -Proc $a -Title 'GTA2 Manager' -Id $NAME -Text 'Hosty' | Out-Null
T select -Proc $a -Title 'GTA2 Manager' -Id $MAP -X 3 | Out-Null       # Industrial
T select -Proc $a -Title 'GTA2 Manager' -Id $MODE -X 1 | Out-Null      # Points Game
Start-Sleep 1
T text -Proc $a -Title 'GTA2 Manager' -Id $TARGET -Text '20000' | Out-Null
T text -Proc $a -Title 'GTA2 Manager' -Id $TIME -Text '5' | Out-Null
T select -Proc $a -Title 'GTA2 Manager' -Id $SPEED -X 2 | Out-Null     # Fast
T select -Proc $a -Title 'GTA2 Manager' -Id $BOTS -X 2 | Out-Null      # 2 bots
T press -Proc $a -Title 'GTA2 Manager' -Id $COPS | Out-Null
T text -Proc $a -Title 'GTA2 Manager' -Id $PASS -Text $Password | Out-Null
Start-Sleep 1
T wshot -Proc $a -Title 'GTA2 Manager' -Out (Join-Path $Out 'a-online-tab.png') | Out-Null
$since = Get-Date
T press -Proc $a -Title 'GTA2 Manager' -Id $HOSTBTN | Out-Null
$ga = New-Game $since
"host game = $ga"
Start-Sleep 6
$d = Dump $ga '^Network GTA2$'
T wshot -Proc $ga -Title 'Network GTA2' -Out (Join-Path $Out 'a-host-lobby.png') | Out-Null
function Sel($id) { $i = [array]::FindIndex([string[]]$d, [Predicate[string]] { param($l) $l -match "^\s+$id \(" }); if ($i -lt 0) { return '' }
    for ($k = $i + 1; $k -lt $d.Count -and $d[$k] -match '^\s{3}'; $k++) { if ($d[$k] -match "^\s+\[\d+\] '(.*)' data=.*<== selected") { return $Matches[1] }; if ($d[$k] -match 'checked=(\d)') { return $Matches[1] }; if ($d[$k] -match 'trackbar pos (\d)') { return $Matches[1] } }
    '' }
function Txt($id) { $l = $d | Where-Object { $_ -match "^\s+$id \(" } | Select-Object -First 1; if ($l -match "\] style \w+ '([^']*)'") { $Matches[1] } else { '' } }
Check ((Sel 1026) -eq 'Industrial') "host lobby map: Industrial ($(Sel 1026))"
Check ((Sel 1036) -eq 'Points Game') "host lobby game type: Points Game ($(Sel 1036))"
Check ((Txt 1059) -eq '20000') "host lobby points to win: 20000 ($(Txt 1059))"
Check ((Txt 1038) -eq '5') "host lobby time limit: 5 ($(Txt 1038))"
Check ((Sel 1031) -eq '2') "host lobby game speed: Fast ($(Txt 1032))"
Check ((Sel 27394) -eq '2') "host lobby bots: 2 ($(Sel 27394))"
Check ((Sel 1027) -eq '1') "host lobby Cops ticked ($(Sel 1027))"
$alog = @(Get-Content $log | Select-String "\[$ga\]" | ForEach-Object { $_.Line })
Check (@($alog | Where-Object { $_ -match "netauto: Create pressed" }).Count -gt 0) 'netauto pressed Create'
Check (@($alog | Where-Object { $_ -match "session: hosting .* with a password" }).Count -gt 0) 'hosted with a password'
Check ((IniValue 'map_index') -eq 'dword:00000013' -and (IniValue 'game_type') -eq 'dword:00000002' -and (IniValue 's_limit') -eq 'dword:00004e20' -and
       (IniValue 'game_time_limit') -eq 'dword:00000005' -and (IniValue 'game_speed') -eq 'dword:00000002' -and (IniValue 'police') -eq 'dword:00000001' -and
       (IniValue 'Bots') -eq 'dword:00000002' -and (IniValue 'protocol_selected') -eq 'dword:00000000') 'settings file: map_index, game_type, s_limit, time, speed, police, Bots, protocol'

# ---- B finds the game
$b = Start-Manager
"manager B = $b"
T text -Proc $b -Title 'GTA2 Manager' -Id $NAME -Text 'Joiny' | Out-Null
$rows = @()
for ($i = 0; $i -lt 10 -and -not ($rows -match 'Hosty'); $i++) { Start-Sleep 1; $rows = Rows $b }
$rows
Check (($rows -match "^\[0\] Hosty's Game \(password\) \| 1/6 \| Industrial \| LAN").Count -eq 1) "B lists A's game (password, 1/6, Industrial, LAN)"
$stable = 0
for ($i = 0; $i -lt 5; $i++) { Start-Sleep 1; if ((Rows $b) -match 'Hosty') { $stable++ } }
Check ($stable -eq 5) "B's list stays (5 of 5 looks: $stable)"
T wshot -Proc $b -Title 'GTA2 Manager' -Out (Join-Path $Out 'b-online-tab.png') | Out-Null

# ---- B joins
T select -Proc $b -Title 'GTA2 Manager' -Id $LIST -X 0 -Pick | Out-Null
Start-Sleep 1
$since = Get-Date
T press -Proc $b -Title 'GTA2 Manager' -Id $JOIN | Out-Null
$gb = New-Game $since
"joiner game = $gb"
Start-Sleep 6
$d = Dump $gb '^Network GTA2$'
Check (($d -match "listbox 1 items").Count -ge 1 -and ($d -match "^\s+\[0\] 'Hosty's Game \(password\)'").Count -ge 1) "joiner's game list shows only A's game"
try {
    T wshot -Proc $gb -Title '^Password$' -Out (Join-Path $Out 'b-password.png') | Out-Null
    T text -Proc $gb -Title '^Password$' -Id 31333 -Text $Password | Out-Null
    T cmd -Proc $gb -Title '^Password$' -Id 1 | Out-Null
    Check $true 'the password dialog asked'
} catch { Check $false "the password dialog asked ($_)" }
Start-Sleep 5
T wshot -Proc $gb -Title 'Network GTA2' -Out (Join-Path $Out 'b-lobby.png') | Out-Null
$blog = @(Get-Content $log | Select-String "\[$gb\]" | ForEach-Object { $_.Line })
Check (@($blog | Where-Object { $_ -match 'netauto: the game is listed, Join pressed' }).Count -gt 0) 'netauto pressed Join'
Check (@($blog | Where-Object { $_ -match "session: joined 'Hosty's Game'" }).Count -gt 0) "B joined A's game"
$d = Dump $ga '^Network GTA2$'
Check (($d -match '^\s+\[1\] Joiny \|').Count -ge 1) "A's lobby lists Joiny"
Check ((IniValue 'Recent1') -eq """lan:127.0.0.1|Hosty's Game""") "Recent1 = lan:127.0.0.1|Hosty's Game ($(IniValue 'Recent1'))"

# ---- favourites in B
function Dialog($title, $name, $addr) {
    Start-Sleep 1
    T text -Proc $b -Title $title -Id $D_NAME -Text $name | Out-Null
    if ($addr) { T text -Proc $b -Title $title -Id $D_ADDR -Text $addr | Out-Null }
    T cmd -Proc $b -Title $title -Id 1 | Out-Null
    Start-Sleep 3
}
T press -Proc $b -Title 'GTA2 Manager' -Id $ADD -Post | Out-Null
Dialog 'Add a game by address' 'Home PC' '127.0.0.1'
$rows = Rows $b
Check ((IniValue 'Favorite1') -eq '"lan:127.0.0.1|Home PC"' -and ($rows -match '^\[0\] Home PC \(password\) \| 1/6 \| Industrial \| Favourite, 127.0.0.1').Count -eq 1) "Add address: Favorite1 and the list ($($rows -join ' / '))"
T select -Proc $b -Title 'GTA2 Manager' -Id $LIST -X 0 -Pick | Out-Null
T press -Proc $b -Title 'GTA2 Manager' -Id $RENAME -Post | Out-Null
Dialog '^Favourite$' 'Renamed PC' $null
Check ((IniValue 'Favorite1') -eq '"lan:127.0.0.1|Renamed PC"' -and ((Rows $b) -match '^\[0\] Renamed PC').Count -eq 1) 'Rename'
T select -Proc $b -Title 'GTA2 Manager' -Id $LIST -X 0 -Pick | Out-Null
T press -Proc $b -Title 'GTA2 Manager' -Id $REMOVE | Out-Null
Start-Sleep 3
Check ((IniValue 'Favorite1') -eq '' -and ((Rows $b) -match "^\[0\] Hosty's Game .*\| LAN").Count -eq 1) 'Remove'
T select -Proc $b -Title 'GTA2 Manager' -Id $LIST -X 0 -Pick | Out-Null
T press -Proc $b -Title 'GTA2 Manager' -Id $FAV | Out-Null
Start-Sleep 3
Check ((IniValue 'Favorite1') -eq """lan:127.0.0.1|Hosty's Game""" -and ((Rows $b) -match "^\[0\] Hosty's Game .*\| Favourite, 127.0.0.1").Count -eq 1) 'Favourite on a found game'
T wshot -Proc $b -Title 'GTA2 Manager' -Out (Join-Path $Out 'b-favourites.png') | Out-Null

# ---- a favourite that is not hosting: "Game not found" after 20 s, then every game
if (-not $SkipNotFound) {
    T press -Proc $b -Title 'GTA2 Manager' -Id $ADD -Post | Out-Null
    Dialog 'Add a game by address' 'Nobody' '127.0.0.2'
    $rows = Rows $b
    Check (($rows -match '^\[1\] Nobody \| not hosting').Count -eq 1) "a favourite not hosting ($($rows -join ' / '))"
    T select -Proc $b -Title 'GTA2 Manager' -Id $LIST -X 1 -Pick | Out-Null
    $since = Get-Date
    T press -Proc $b -Title 'GTA2 Manager' -Id $JOIN | Out-Null
    $gc = New-Game $since
    "joiner game (not hosting) = $gc"
    Start-Sleep 5
    Check (((Dump $gc '^Network GTA2$') -match 'listbox 0 items').Count -ge 1) 'the list shows only 127.0.0.2: empty'
    Start-Sleep 20
    $notice = (T list) -match "pid $gc .*'Game not found'"
    Check ($notice.Count -ge 1) '"Game not found" after 20 s'
    if ($notice) { T wshot -Proc $gc -Title 'Game not found' -Out (Join-Path $Out 'c-not-found.png') | Out-Null }
    Check (((Dump $gc '^Network GTA2$') -match 'listbox 1 items').Count -ge 1) 'then every game is listed again'
}

Get-Content $log | Select-String "\[($a|$b|$ga|$gb)\]" | Select-String 'online tab|netauto|session: (hosting|joined|game list)|password:' | Select-Object -Last 20 | ForEach-Object { $_.Line.Substring(13) }
"screenshots: $Out"
if ($fails.Count) { "FAILED: $($fails.Count) check(s)"; exit 1 }
'online tab: all checks passed'
