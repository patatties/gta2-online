# Finds where two machines of a network game start to differ: compares two random draw logs
# (GTA2_RANDLOG=1, mod/dplay/randlog.c; one gta2-randlog-<pid>.txt per game process, next to gta2-online.log).
#   randdiff.ps1 -Pids 1234,5678            the logs of those processes in dist\GTA2 (or -Dir <folder>)
#   randdiff.ps1 -A a.txt -B b.txt          two log files
# Prints "same draws for N ticks" (exit code 0), or the first tick where the machines differ, the first draw
# in it that is not the same on both and the code that asked for it (return addresses in gta2.exe 9.6f, the
# caller of rand() first), and the draws each machine made outside ticks just before it (exit code 1).
param([Alias('Pids')][string[]]$PidList, [string]$Dir, [string]$A, [string]$B, [int]$Context = 6)
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
if (-not $Dir) { $Dir = Join-Path $Gta2Dist 'GTA2' }
$p = @($PidList -split '[,\s]+' | Where-Object { $_ })
if (-not $A -and $p.Count -ge 2) { $A = Join-Path $Dir "gta2-randlog-$($p[0]).txt"; $B = Join-Path $Dir "gta2-randlog-$($p[1]).txt" }
if (-not $A -or -not $B) { 'rand diff: give -Pids <a>,<b> or -A <file> -B <file>'; exit 2 }
foreach ($f in $A, $B) { if (-not (Test-Path -LiteralPath $f)) { "rand diff: no log $f (run the game with GTA2_RANDLOG=1)"; exit 2 } }

# the games may still be running and writing: open with sharing, never lock them out
function Open-Log([string]$path) { New-Object IO.StreamReader((New-Object IO.FileStream($path, 'Open', 'Read', 'ReadWrite, Delete'))) }

# pass 1: per tick of the last game in the file: line number of its T line, state before, state after, draws,
# and the number of draws outside ticks since the tick before
function Read-Index([string]$path) {
    $idx = @{}
    $r = Open-Log $path
    try {
        $n = 0; $outside = 0; $last = -1; $cur = $null
        while ($null -ne ($l = $r.ReadLine())) {
            $n++
            if ($l.Length -lt 3) { continue }
            $c = $l[0]
            if ($c -eq 'T') {
                $t = $l.Split(' ')
                $tick = [long]$t[1]
                if ($tick -le $last) { $idx = @{} }          # a new game in the same process: the last one counts
                $last = $tick
                $cur = [pscustomobject]@{ Tick = $tick; Line = $n; Before = $t[2]; After = ''; Draws = -1; Outside = $outside }
                $idx[$tick] = $cur
                $outside = 0
            } elseif ($c -eq 'E') {
                $t = $l.Split(' ')
                if ($cur -and $cur.Tick -eq [long]$t[1]) { $cur.After = $t[2]; $cur.Draws = [int]$t[3] }
            } elseif ($c -eq 'o' -or $c -eq 'x') { $outside++ }
        }
    } finally { $r.Dispose() }
    return $idx
}

# the lines of one tick (from its T line to its E line) and up to $before lines of draws outside ticks before it
function Read-Tick([string]$path, $entry, [int]$before) {
    $r = Open-Log $path
    $pre = New-Object 'System.Collections.Generic.Queue[string]'
    $draws = New-Object 'System.Collections.Generic.List[string]'
    try {
        $n = 0
        while ($null -ne ($l = $r.ReadLine())) {
            $n++
            if ($n -lt $entry.Line) {
                if ($l.Length -gt 0 -and ($l[0] -eq 'o' -or $l[0] -eq 'x')) { $pre.Enqueue($l); if ($pre.Count -gt $before) { [void]$pre.Dequeue() } }
                elseif ($l.Length -gt 0 -and $l[0] -eq 'E') { $pre.Clear() }
                continue
            }
            if ($n -eq $entry.Line) { continue }
            if ($l.Length -gt 0 -and $l[0] -eq 'E') { break }
            $draws.Add($l)
        }
    } finally { $r.Dispose() }
    return [pscustomobject]@{ Pre = @($pre.ToArray()); Draws = $draws }
}

function Callers([string]$line) { $t = $line.Split(' '); if ($t.Count -ge 5) { '0x{0} <- 0x{1} <- 0x{2}' -f $t[2], $t[3], $t[4] } else { $line } }
function By-Caller($draws) {
    $h = @{}
    foreach ($d in $draws) { $t = $d.Split(' '); if ($t.Count -ge 4) { $k = "0x$($t[2]) <- 0x$($t[3])"; $h[$k] = 1 + [int]$h[$k] } }
    return $h
}

$ia = Read-Index $A; $ib = Read-Index $B
"A: $A  ($($ia.Count) ticks)"
"B: $B  ($($ib.Count) ticks)"
$common = @($ia.Keys | Where-Object { $ib.ContainsKey($_) } | Sort-Object)
if (-not $common.Count) { 'rand diff: no common ticks'; exit 2 }
$bad = $null; $same = 0
foreach ($t in $common) {
    $x = $ia[$t]; $y = $ib[$t]
    if ($x.After -eq '' -or $y.After -eq '') { continue }       # a tick cut off at the end of a log
    if ($t -eq $common[-1] -and $t -eq ((@($ia.Keys) + @($ib.Keys) | Measure-Object -Maximum).Maximum)) { continue }   # the last line may be half written
    if ($x.Before -ne $y.Before -or $x.After -ne $y.After -or $x.Draws -ne $y.Draws) { $bad = $t; break }
    $same++
}
if ($null -eq $bad) { "rand diff: same draws for $same ticks (ticks $($common[0])..$($common[-1]))"; exit 0 }

$x = $ia[$bad]; $y = $ib[$bad]
"rand diff: DIFFERENT at tick $bad (the $same common ticks before it are the same)"
"  A: state before $($x.Before), after $($x.After), $($x.Draws) draws in the tick, $($x.Outside) draws outside ticks just before it"
"  B: state before $($y.Before), after $($y.After), $($y.Draws) draws in the tick, $($y.Outside) draws outside ticks just before it"
$ta = Read-Tick $A $x $Context; $tb = Read-Tick $B $y $Context
if ($x.Before -ne $y.Before) {
    '  The state already differs when the tick begins: something changed it between two ticks (a draw outside a tick,'
    '  or code that writes the rand state). Draws outside ticks just before this tick:'
    foreach ($l in $ta.Pre) { "    A: $($l[0]) state $($l.Split(' ')[1])  $(Callers $l)" }
    foreach ($l in $tb.Pre) { "    B: $($l[0]) state $($l.Split(' ')[1])  $(Callers $l)" }
    if (-not $ta.Pre.Count -and -not $tb.Pre.Count) { '    (none on either machine)' }
} else {
    $n = [Math]::Min($ta.Draws.Count, $tb.Draws.Count); $i = 0
    while ($i -lt $n -and $ta.Draws[$i] -eq $tb.Draws[$i]) { $i++ }
    if ($i -eq $ta.Draws.Count -and $i -eq $tb.Draws.Count) {
        "  All $i draws of the tick are the same on both, yet the state after it differs: code wrote the rand state"
        '  after the last draw of the tick without drawing (the -Nudge test of the sync detector does exactly that).'
        '  The last draws of the tick:'
        for ($k = [Math]::Max(0, $i - $Context); $k -lt $i; $k++) { "    both: $(Callers $ta.Draws[$k])" }
        exit 1
    }
    "  The first $i draws of the tick are the same. Draw $($i + 1):"
    for ($k = [Math]::Max(0, $i - $Context); $k -lt $i; $k++) { "    both: $(Callers $ta.Draws[$k])" }
    "    A   : $(if ($i -lt $ta.Draws.Count) { Callers $ta.Draws[$i] } else { '(no more draws in this tick)' })"
    "    B   : $(if ($i -lt $tb.Draws.Count) { Callers $tb.Draws[$i] } else { '(no more draws in this tick)' })"
    '  Draws per caller in this tick that are not the same number on both (caller of rand <- its caller):'
    $ca = By-Caller $ta.Draws; $cb = By-Caller $tb.Draws
    $keys = @($ca.Keys) + @($cb.Keys) | Sort-Object -Unique
    $shown = 0
    foreach ($k in $keys) { if ([int]$ca[$k] -ne [int]$cb[$k]) { "    $k : A $([int]$ca[$k]), B $([int]$cb[$k])"; $shown++ } }
    if (-not $shown) { '    (the same callers and counts: the same draws in another order)' }
}
exit 1
