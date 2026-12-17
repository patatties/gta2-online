# Lockstep desync check: compares the "sync:" lines (mod/dplay/syncprobe.c, GTA2_SYNCPROBE=1) of two or more
# game processes in dist\GTA2\gta2-online.log, matched by the game's own tick number.
#   synccheck.ps1 -Pids 1234,5678     those processes
#   synccheck.ps1                     the last processes that wrote sync lines (-Last n of them, default 2)
# Prints "in sync for N checkpoints" or the first frame where they differ (and which fields), exit code 0/1.
param([Alias('Pids')][string[]]$PidList, [int]$Last = 2, [string]$Log)
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
if (-not $Log) { $Log = Join-Path $Gta2Dist 'GTA2\gta2-online.log' }
$rx = '^\S+ \S+\[(\d+)\] sync: frame (\d+) (.*)$'
$lines = Get-Content $Log | Where-Object { $_ -match ' sync: frame ' }
$Pids = [int[]]@($PidList -split '[,\s]+' | Where-Object { $_ })   # also "1,2" from powershell -File
if (-not $Pids) {
    $seen = [System.Collections.Generic.List[int]]::new()
    for ($i = $lines.Count - 1; $i -ge 0 -and $seen.Count -lt $Last; $i--) {
        if ($lines[$i] -match $rx -and -not $seen.Contains([int]$Matches[1])) { $seen.Add([int]$Matches[1]) }
    }
    $Pids = $seen.ToArray()
}
if (@($Pids).Count -lt 2) { "sync check: need two processes with sync lines (found: $($Pids -join ', '))"; exit 1 }

$by = @{}   # pid -> (frame -> rest of the line)
foreach ($p in $Pids) { $by[$p] = [ordered]@{} }
foreach ($l in $lines) {
    if ($l -match $rx -and $by.ContainsKey([int]$Matches[1])) { $by[[int]$Matches[1]][[long]$Matches[2]] = $Matches[3] }
}
foreach ($p in $Pids) {
    $f = @($by[$p].Keys)
    if (-not $f.Count) { "sync check: no sync lines from pid $p"; exit 1 }
    "pid {0}: {1} checkpoints, frames {2}..{3}" -f $p, $f.Count, $f[0], $f[-1]
}
$ref = $Pids[0]
$common = @($by[$ref].Keys | Where-Object { $f = $_; -not ($Pids | Where-Object { -not $by[$_].Contains($f) }) } | Sort-Object)
if (-not $common.Count) { "sync check: no common frames"; exit 1 }
foreach ($f in $common) {
    foreach ($p in $Pids[1..($Pids.Count - 1)]) {
        $a = $by[$ref][$f]; $b = $by[$p][$f]
        if ($a -ne $b) {
            # which fields differ (the line is "rng X rnd X players ... cars X peds X hash X")
            $ta = $a -split ' '; $tb = $b -split ' '
            $field = ''
            $diff = @(for ($i = 0; $i -lt [Math]::Max($ta.Count, $tb.Count); $i++) {
                if ($ta[$i] -match '^[a-z]+$' -and $ta[$i] -eq $tb[$i]) { $field = $ta[$i]; continue }
                if ($ta[$i] -ne $tb[$i]) { "$field $($ta[$i]) / $($tb[$i])" }
            })
            "DESYNC at frame $f (pid $ref vs $p), after $([array]::IndexOf($common, $f)) matching checkpoints"
            "  $ref : $a"
            "  $p : $b"
            "  differs: $($diff -join '; ')"
            exit 1
        }
    }
}
"in sync for $($common.Count) checkpoints (frames $($common[0])..$($common[-1]), pids $($Pids -join ', '))"
exit 0
