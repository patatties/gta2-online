# Extracts the files embedded in the Rockstar GTA2 InstallShield 7 setup launcher
# (GTA2INSTALLER.exe) without running it. Layout after the PE image, per file:
#   name\0  relative-path\0  version\0  size-as-decimal\0  <size bytes>
param(
    [string]$Installer,
    [Parameter(Mandatory)][string]$OutDir
)
$ErrorActionPreference = 'Stop'
if (-not $Installer) { $Installer = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) '..\..\GTA2INSTALLER.exe' }
$fs = [IO.File]::OpenRead((Resolve-Path $Installer))
try {
    $br = New-Object IO.BinaryReader($fs)
    $fs.Position = 0x3C; $pe = $br.ReadInt32()
    $fs.Position = $pe + 6; $nsec = $br.ReadUInt16()
    $fs.Position = $pe + 20; $optsz = $br.ReadUInt16()
    $end = 0
    for ($i = 0; $i -lt $nsec; $i++) {
        $fs.Position = $pe + 24 + $optsz + 40 * $i + 16
        $rawsz = $br.ReadUInt32(); $rawptr = $br.ReadUInt32()
        if ($rawptr + $rawsz -gt $end) { $end = $rawptr + $rawsz }
    }
    $fs.Position = $end
    function Read-Z { $sb = New-Object Text.StringBuilder; while (($c = $fs.ReadByte()) -gt 0) { [void]$sb.Append([char]$c) }; $sb.ToString() }
    $buf = New-Object byte[] (1MB)
    while ($fs.Position -lt $fs.Length) {
        $name = Read-Z; $path = Read-Z; $ver = Read-Z; $size = [int64](Read-Z)
        if (-not $path -or $path -match '\.\.') { throw "bad entry '$name' '$path' at $($fs.Position)" }
        $dest = Join-Path $OutDir $path
        New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
        $out = [IO.File]::Create($dest)
        $left = $size
        while ($left -gt 0) { $n = $fs.Read($buf, 0, [Math]::Min($buf.Length, $left)); if ($n -le 0) { throw 'truncated' }; $out.Write($buf, 0, $n); $left -= $n }
        $out.Close()
        '{0,-40} {1,12:N0}  {2}' -f $path, $size, $ver
    }
} finally { $fs.Close() }
