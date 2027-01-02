# Builds the portable GTA2 folder (dist\GTA2) from Rockstar's GTA2INSTALLER.exe, without running
# the installer: no registry keys, no files outside the folder.
#   1. game files: extracted from the installer (only the first time, or with -Fresh)
#   2. dplayx.dll (mod\dplay): portable settings + DirectPlay replacement with LAN and Steam
#   3. dgVoodoo2 (DDraw.dll, D3DImm.dll) for the renderer on modern Windows
param(
    [string]$Installer,
    [string]$GameDir,
    [switch]$Fresh,
    [switch]$Sign,          # a release: sign our dplayx.dll before it is packed
    [string]$SignTool = "C:\DEV\GamesDev\twofly\tools\sign.ps1"
)
$ErrorActionPreference = 'Stop'
$mod = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent $mod
. (Join-Path $mod 'paths.ps1')   # dist, build, installer and tools folders
if (-not $Installer) { $Installer = $Gta2Installer }
if (-not $GameDir) { $GameDir = Join-Path $Gta2Dist 'GTA2' }
$build = $Gta2Build
New-Item -ItemType Directory -Force $build | Out-Null
$version = (Get-Content (Join-Path $mod 'VERSION') -Raw).Trim()

function Install-Built($src, $dst) {
    if ((Test-Path $dst) -and ((Get-FileHash $src).Hash -eq (Get-FileHash $dst).Hash)) { return }
    try { Copy-Item $src $dst -Force -ErrorAction Stop; Write-Host "  updated $(Split-Path -Leaf $dst)" }
    catch { Write-Warning "$dst is in use (game running?), not updated" }
}

# ---- 1. game files from the installer
# Files of the game itself; the rest of the installer (InstallShield engine, DirectX 8.1 redistributable)
# is not needed on modern Windows.
$gameFiles = '3dfx.dll', 'D3DPoly.dll', 'DMAGlide.dll', 'Dmavideo.dll', 'Polygon.dll', 'binkw32.dll', 'd3ddll.dll',
             'gta2 manager.exe', 'gta2.exe', 'mss32.dll', 'MSSDS3DH.M3D', 'readme.txt', 'rockstar.ico', 'license.txt'
if ($Fresh -or -not (Test-Path (Join-Path $GameDir 'gta2.exe'))) {
    if (-not (Test-Path $Installer)) { throw "Missing $Installer (Rockstar's GTA2 installer)" }
    Write-Host "extracting $Installer ..."
    $x = Join-Path $build 'installer'
    $cab = Join-Path $build 'cab'
    Remove-Item -Recurse -Force $x, $cab -ErrorAction SilentlyContinue
    & (Join-Path $mod 'tools\extract-installer.ps1') -Installer $Installer -OutDir $x | Out-Null
    & (Join-Path $mod 'tools\extract-iscab.ps1') -Header (Join-Path $x 'Disk1\data1.hdr') -OutDir $cab | Out-Null
    New-Item -ItemType Directory -Force $GameDir, (Join-Path $GameDir 'player') | Out-Null
    foreach ($f in $gameFiles) { Copy-Item (Join-Path $cab $f) (Join-Path $GameDir $f) -Force }
    Copy-Item (Join-Path $cab 'data') $GameDir -Recurse -Force
    Remove-Item -Recurse -Force $x, $cab
    Write-Host "game files in $GameDir"
}

# ---- 2. dplayx.dll
$cc = $null
foreach ($d in (Join-Path $mod 'tools\llvm-mingw'), $env:LLVM_MINGW, $(if ($Gta2Tools) { Join-Path $Gta2Tools 'llvm-mingw' })) {
    if ($d -and (Test-Path -LiteralPath "$d\bin\i686-w64-mingw32-clang.exe")) { $cc = Join-Path $d 'bin\i686-w64-mingw32-clang.exe'; break }
}
if (-not $cc) { throw 'llvm-mingw not found: unpack an llvm-mingw ucrt-x86_64 release to C:\DEV\GamesDev\_tools\llvm-mingw (or mod\tools\llvm-mingw)' }
$skipSrc = @($env:GTA2_BUILD_EXCLUDE -split ',' | Where-Object { $_ })   # work in progress left out, e.g. 'fps.c'
$src = Get-ChildItem (Join-Path $mod 'dplay\*.c') | Where-Object { $skipSrc -notcontains $_.Name } | ForEach-Object FullName
$dll = Join-Path $build 'dplayx.dll'
$ErrorActionPreference = 'Continue'   # compiler warnings go to stderr
# updlist.cpp: the signed update list (updatelist.h, C++), for dplayx.dll and the launcher
$updlist = Join-Path $build 'updlist.o'
& ($cc -replace 'clang\.exe$', 'clang++.exe') -O2 -Wall -Wextra -Wno-unused-function -c -o $updlist (Join-Path $mod 'dplay\updlist.cpp') 2>&1 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $ErrorActionPreference = 'Stop'; throw 'updlist.cpp build failed' }
& $cc -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -shared -s -static "-DGTA2_VERSION_RAW=$version" "-Wl,-Map=$(Join-Path $build dplayx.map)" -o $dll @src $updlist (Join-Path $mod 'dplay\dplayx.def') -lws2_32 -liphlpapi -lole32 -luuid -lgdi32 -lshlwapi -lwinmm -lwinhttp -lbcrypt -lshell32 -lc++ -lunwind 2>&1 | ForEach-Object { "$_" }
$ok = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if (-not $ok) { throw 'dplayx.dll build failed' }
if ($Sign) {
    # Our own program is signed before anything is packed or hashed: every byte written to it later breaks the signature.
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $SignTool $dll
    if ($LASTEXITCODE) { throw "signing failed or is not set up (exit $LASTEXITCODE): no release without signatures" }
}
Install-Built $dll (Join-Path $GameDir 'dplayx.dll')
Write-Host "built dplayx.dll $version"
# a folder built from source never replaces itself with a public release (mod/dplay/update.c)
$noUpdate = Join-Path $GameDir 'no-update'
if (-not (Test-Path $noUpdate)) { Set-Content $noUpdate 'Built from source: no self-update from GitHub releases (delete this file to allow it).' -Encoding ASCII }

# ---- 3. dgVoodoo2 (official release from github.com/dege-diosg/dgVoodoo2), DirectX wrapper:
# GTA2's DirectDraw/Direct3D 3 renderer finds no usable device on modern Windows without it.
$dgv = '2.87.6'
$dgvDir = Join-Path $mod "tools\dgVoodoo2-$dgv"
if (-not (Test-Path (Join-Path $dgvDir 'MS\x86\DDraw.dll'))) {
    $zip = Join-Path $mod "tools\dgVoodoo2-$dgv.zip"
    $url = "https://github.com/dege-diosg/dgVoodoo2/releases/download/$dgv/dgVoodoo$($dgv.Replace('.', '_')).zip"
    Write-Host "downloading $url"
    Invoke-WebRequest $url -OutFile $zip -UseBasicParsing
    Expand-Archive $zip $dgvDir -Force
    Remove-Item $zip
}
Install-Built (Join-Path $dgvDir 'MS\x86\DDraw.dll') (Join-Path $GameDir 'DDraw.dll')
Install-Built (Join-Path $dgvDir 'MS\x86\D3DImm.dll') (Join-Path $GameDir 'D3DImm.dll')
Install-Built (Join-Path $dgvDir 'dgVoodooCpl.exe') (Join-Path $GameDir 'dgVoodooCpl.exe')
# Config = dgVoodoo's default config + our overrides ([section] key = value). A config the player
# already has (changed with dgVoodooCpl.exe) stays; -Fresh or deleting it brings back ours.
$overrides = @{
    'General'     = @{ 'ScalingMode' = 'stretched_ar'; 'KeepWindowAspectRatio' = 'true'; 'CaptureMouse' = 'true' }
    'DirectX'     = @{ 'dgVoodooWatermark' = 'false'; 'VideoCard' = 'internal3D'; 'VRAM' = '256';
                       'DisableAltEnterToToggleScreenMode' = 'false'; 'AppControlledScreenMode' = 'true' }
    # widescreen: GTA2 renders at any resolution; 'max' is the desktop resolution
    'DirectXExt'  = @{ 'ExtraEnumeratedResolutions' = 'max, 1280x720, 1366x768, 1600x900, 1920x1080, 2560x1080, 2560x1440, 3440x1440, 3840x2160' }
}
$conf = Join-Path $GameDir 'dgVoodoo.conf'
if ($Fresh -or -not (Test-Path $conf)) {
    $section = ''
    $lines = foreach ($l in Get-Content (Join-Path $dgvDir 'dgVoodoo.conf')) {
        if ($l -match '^\[(.+)\]') { $section = $Matches[1] }
        elseif ($l -match '^(\w+)\s*=' -and $overrides[$section] -and $overrides[$section].ContainsKey($Matches[1])) {
            $l = '{0,-36}= {1}' -f $Matches[1], $overrides[$section][$Matches[1]]
        }
        $l
    }
    Set-Content $conf $lines -Encoding ASCII
}
Write-Host "dgVoodoo2 $dgv in place"

# ---- 4. fixes for the files of Rockstar's freeware release
# The attract mode (demo after idling in the menu) cycles attr1..attr3.rep, but the release ships only
# attr1 and attr2: the game stopped with "Couldn't find attract mode file data\attract\attr3.rep".
$attr3 = Join-Path $GameDir 'data\attract\attr3.rep'
if (-not (Test-Path $attr3)) { Copy-Item (Join-Path $GameDir 'data\attract\attr1.rep') $attr3; Write-Host 'added data\attract\attr3.rep' }

# ---- 5. Steam: Valve's 32-bit steam_api.dll (redistributable), used when Steam is running
Install-Built (Join-Path $mod 'steam\steam_api.dll') (Join-Path $GameDir 'steam_api.dll')

# ---- 6. GTA2.exe: the whole game in one file (mod/launcher + archive, mod/tools/pack.ps1). Starts GTA2
# Manager from a temporary folder; data is read straight from the exe (mod/dplay/vfs.c); saves, settings
# and log in Documents\My Games\GTA2. Contains Rockstar's files: dist\ only, never in git.
$launcherDir = Join-Path $mod 'launcher'
$lbuild = Join-Path $build 'launcher'
New-Item -ItemType Directory -Force $lbuild | Out-Null
# icon: the one of gta2.exe (taken from its resources, not stored in the repo)
$ico = Join-Path $lbuild 'gta2.ico'
if (-not (Test-Path $ico)) {
    Add-Type -TypeDefinition @'
using System; using System.IO; using System.Runtime.InteropServices;
public static class IconOut {
    [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern IntPtr LoadLibraryExW(string f, IntPtr h, uint fl);
    [DllImport("kernel32")] static extern IntPtr FindResourceW(IntPtr m, IntPtr name, IntPtr type);
    [DllImport("kernel32")] static extern IntPtr LoadResource(IntPtr m, IntPtr r);
    [DllImport("kernel32")] static extern IntPtr LockResource(IntPtr r);
    [DllImport("kernel32")] static extern int SizeofResource(IntPtr m, IntPtr r);
    delegate bool EnumName(IntPtr m, IntPtr type, IntPtr name, IntPtr l);
    [DllImport("kernel32")] static extern bool EnumResourceNamesW(IntPtr m, IntPtr type, EnumName cb, IntPtr l);
    static byte[] Res(IntPtr m, IntPtr name, int type) {
        IntPtr r = FindResourceW(m, name, (IntPtr)type); int n = SizeofResource(m, r);
        byte[] b = new byte[n]; Marshal.Copy(LockResource(LoadResource(m, r)), b, 0, n); return b;
    }
    public static void Save(string exe, string ico) {
        IntPtr m = LoadLibraryExW(exe, IntPtr.Zero, 2);
        IntPtr first = IntPtr.Zero;
        EnumResourceNamesW(m, (IntPtr)14, (a, t, n, l) => { first = n; return false; }, IntPtr.Zero);
        byte[] g = Res(m, first, 14);                    // GRPICONDIR: 6 bytes + 14 per image
        int count = BitConverter.ToUInt16(g, 4);
        var imgs = new byte[count][];
        for (int i = 0; i < count; i++) imgs[i] = Res(m, (IntPtr)BitConverter.ToUInt16(g, 6 + i * 14 + 12), 3);
        using (var w = new BinaryWriter(File.Create(ico))) {
            w.Write(g, 0, 6);
            int off = 6 + 16 * count;
            for (int i = 0; i < count; i++) { w.Write(g, 6 + i * 14, 12); w.Write(off); off += imgs[i].Length; }
            foreach (var b in imgs) w.Write(b);
        }
    }
}
'@
    [IconOut]::Save((Join-Path $GameDir 'gta2.exe'), $ico)
}
$vv = @($version -split '\.' | ForEach-Object { [int]($_ -replace '[^0-9].*$', '') })
while ($vv.Count -lt 4) { $vv += 0 }
$verNum = $vv[0..3] -join ','
$rcText = @"
1 ICON "gta2.ico"
1 VERSIONINFO
FILEVERSION $verNum
PRODUCTVERSION $verNum
FILEFLAGSMASK 0x3fL
FILEFLAGS 0x0L
FILEOS 0x40004L
FILETYPE 0x1L
FILESUBTYPE 0x0L
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "patatties"
      VALUE "FileDescription", "GTA2 - GTA2 Online"
      VALUE "FileVersion", "$version"
      VALUE "InternalName", "GTA2"
      VALUE "OriginalFilename", "GTA2.exe"
      VALUE "ProductName", "GTA2 Online"
      VALUE "ProductVersion", "$version"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@
Set-Content (Join-Path $lbuild 'launcher.rc') $rcText -Encoding ASCII
$windres = Join-Path (Split-Path $cc) 'i686-w64-mingw32-windres.exe'
$res = Join-Path $lbuild 'launcher-res.o'
$launcherExe = Join-Path $lbuild 'GTA2-launcher.exe'
$ErrorActionPreference = 'Continue'
Push-Location $lbuild
& $windres launcher.rc -o $res 2>&1 | ForEach-Object { "$_" }
$ok = $LASTEXITCODE -eq 0
Pop-Location
# updcore.c: the self-update it shares with dplayx.dll (download, checks, cache in Documents\My Games\GTA2\update)
if ($ok) { & $cc -O2 -Wall -mwindows -s -static "-DGTA2_VERSION_RAW=$version" -o $launcherExe (Join-Path $launcherDir 'launcher.c') (Join-Path $mod 'dplay\updcore.c') $updlist $res -lshell32 -lwinhttp -lbcrypt -lc++ -lunwind 2>&1 | ForEach-Object { "$_" }; $ok = $LASTEXITCODE -eq 0 }
$ErrorActionPreference = 'Stop'
if (-not $ok) { throw 'launcher build failed' }
# everything of the folder except what the player or a test run made there, and dgVoodooCpl (its changes
# would be lost with the temporary folder)
$skip = '^(gta2-online\.log|gta2-settings\.ini|gta2-test-.*|gta2-net-.*|dgVoodooCpl\.exe|player[\\/].*|no-update|gta2-restart|gta2-online-update\.lock|.*\.gta2online-(old|new))$'
$files = Get-ChildItem $GameDir -Recurse -File | ForEach-Object { $_.FullName.Substring($GameDir.Length + 1) } | Where-Object { $_ -notmatch $skip }
$extract = $files | Where-Object { $_ -notmatch '[\\/]' -and $_ -notmatch '\.(txt|ico)$' }   # programs + configs; data stays in the exe
& (Join-Path $mod 'tools\pack.ps1') -Launcher $launcherExe -GameDir $GameDir -Out (Join-Path $Gta2Dist 'GTA2.exe') -Files $files -Extract $extract

# the launcher alone, published as the release's stub asset (gta2-repack-stub-<version>.exe): a running
# GTA2.exe downloads it, checks its SHA-256 and uses it as its new launcher prefix (mod/launcher/launcher.c)
$stubOut = Join-Path $Gta2Dist "gta2-repack-stub-$version.exe"
Copy-Item $launcherExe $stubOut -Force
"$stubOut ({0:N0} KB)" -f ((Get-Item $stubOut).Length / 1KB)

# ---- 7. dist\gta2-online-<version>.zip: the mod for your own GTA2 9.6 folder (public release; no Rockstar
# files): our dplayx.dll, Valve's steam_api.dll, install/uninstall scripts (they fetch dgVoodoo2 themselves)
$pkg = Join-Path $build 'package'
Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $pkg | Out-Null
Copy-Item $dll, (Join-Path $mod 'steam\steam_api.dll') $pkg
Copy-Item (Join-Path $mod 'package\*') $pkg
Copy-Item (Join-Path $repo 'LICENSE'), (Join-Path $repo 'THIRD-PARTY-NOTICES.md') $pkg
$zipOut = Join-Path $Gta2Dist "gta2-online-$version.zip"
Remove-Item $zipOut -ErrorAction SilentlyContinue
Compress-Archive -Path (Join-Path $pkg '*') -DestinationPath $zipOut
"$zipOut ({0:N0} KB)" -f ((Get-Item $zipOut).Length / 1KB)