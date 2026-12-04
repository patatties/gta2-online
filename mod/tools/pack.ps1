# Builds GTA2.exe: the launcher (mod/launcher) with the game folder appended as an archive (format: mod/dplay/pak.h).
#   pack.ps1 -Launcher launcher.exe -GameDir dist\GTA2 -Out dist\GTA2.exe -Files <relative paths> -Extract <relative paths>
# -Extract: files the launcher writes to its run folder (programs); the rest is read from the exe by dplayx.dll.
param(
    [Parameter(Mandatory)][string]$Launcher,
    [Parameter(Mandatory)][string]$GameDir,
    [Parameter(Mandatory)][string]$Out,
    [Parameter(Mandatory)][string[]]$Files,
    [string[]]$Extract = @()
)
$ErrorActionPreference = 'Stop'
$extractSet = @{}; foreach ($e in $Extract) { $extractSet[$e.ToLower()] = $true }
$tmp = "$Out.tmp"
$fs = [IO.File]::Create($tmp)
try {
    $self = [IO.File]::ReadAllBytes($Launcher)
    $fs.Write($self, 0, $self.Length)
    $entries = foreach ($rel in $Files) {
        $src = Join-Path $GameDir $rel
        $in = [IO.File]::OpenRead($src)
        $off = $fs.Position
        $in.CopyTo($fs); $in.Dispose()
        [pscustomobject]@{ Name = $rel.ToLower().Replace('/', '\'); Off = $off; Size = $fs.Position - $off }
    }
    $ascii = [Text.Encoding]::GetEncoding(1252)
    foreach ($e in $entries) {
        $e | Add-Member NameOff $fs.Position
        $b = $ascii.GetBytes($e.Name); $fs.Write($b, 0, $b.Length)
        $e | Add-Member NameLen $b.Length
    }
    $table = $fs.Position
    $w = New-Object IO.BinaryWriter($fs)
    foreach ($e in $entries) {
        $w.Write([uint32]$e.NameOff); $w.Write([uint16]$e.NameLen); $w.Write([byte]0)
        $w.Write([byte]$(if ($extractSet[$e.Name]) { 1 } else { 0 }))
        $w.Write([uint64]$e.Off); $w.Write([uint32]$e.Size); $w.Write([uint32]$e.Size); $w.Write([uint32]0); $w.Write([uint32]0)
    }
    $w.Write($ascii.GetBytes('G2PAK001')); $w.Write([uint64]$table); $w.Write([uint32]$entries.Count); $w.Write([uint32]0)
    $w.Flush()
} finally { $fs.Dispose() }
Move-Item $tmp $Out -Force
'{0}: {1} files, {2:N0} MB' -f $Out, $entries.Count, ((Get-Item $Out).Length / 1MB)
