# Test helper: runs GTA2 / GTA2 Manager in the background by default: on an invisible desktop, volume 0, never
# touching the user's focus, mouse or keyboard. -Visible (only when the user is involved and asks for it): a
# window on the user's screen at -Pos that is never activated, 10% volume, plus a focus check. Started with
# GTA2_TEST=1, dplayx.dll runs in test mode: screenshots from inside the game, scripted keyboard (DirectInput).
#
#   gta2.ps1 start  [-Exe game|manager|single] [-GameArgs '...'] [-GameDir dir] [-Visible [-Pos x,y]]   prints the pid;
#                   single: dist\GTA2.exe (one-file build; GTA2 Manager unless -GameArgs), saves in dist\test-saves
#                   (-Hidden is still accepted and does nothing: background is the default)
#   gta2.ps1 list                                   the desktop and the windows of the test processes
#   gta2.ps1 shot   -Out file.png [-Id pid]         game: frame from inside the game (DirectDraw)
#   gta2.ps1 wshot  -Out file.png [-Title regex]    any window (dialogs, GTA2 Manager): PrintWindow
#   gta2.ps1 keys   -Keys 'enter down down esc' [-Id pid] [-Hold ms] [-Pause ms]   game keyboard
#   gta2.ps1 click  -X n -Y n [-Title regex] [-Right]  window messages, client coordinates
#   gta2.ps1 cmd    -Id n [-Title regex]            WM_COMMAND (button id); n from 0xF000: WM_SYSCOMMAND (0xF030 maximize);
#                                                   0x10000 + message: sent with wParam 0, 0x20000 + message: wParam 1 (0x1001C focus lost, 0x2001C back)
#   gta2.ps1 press  -Id n [-Title regex] [-Post]    BM_CLICK on a button / check box in any page (-Post: posted, for a button that opens a modal dialog)
#   gta2.ps1 text   -Id n -Text s [-Title regex]    WM_SETTEXT on a dialog control (also in a property sheet page)
#   gta2.ps1 tab    -Id n [-Title regex]            property sheet page (GTA2 Manager tabs)
#   gta2.ps1 select -Id ctrl -X index [-Title regex] [-Pick]  pick a list or combo box item (list view: scroll to the row; -Pick: select it too)
#   gta2.ps1 dump   [-Title regex]                  child controls (id, class, text)
#   gta2.ps1 stop
param(
    [Parameter(Position = 0, Mandatory)][ValidateSet('start', 'list', 'shot', 'wshot', 'keys', 'click', 'press', 'cmd', 'text', 'tab', 'select', 'dump', 'stop')][string]$Action,
    [ValidateSet('game', 'manager', 'single')][string]$Exe = 'game',
    [string]$GameArgs = '',
    [string]$GameDir,
    [string]$Out,
    [string]$Title = '.',
    [int]$X, [int]$Y, [switch]$Right,
    [string]$Keys, [int]$Hold = 120, [int]$Pause = 300,
    [int]$Id, [string]$Text,
    [switch]$Visible,        # start: a window on the user's screen instead of the invisible desktop
    [switch]$Hidden,         # no-op (background is the default), kept for old command lines
    [string]$Pos = '0,0',    # start -Visible: window position x,y on the user's screen
    [int]$Proc,              # window commands: only windows of this process (several instances)
    [switch]$Post,           # press: post BM_CLICK (a button that opens a modal dialog returns at once)
    [switch]$Pick            # select on a list view: also select the row (Home, Down keys)
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'paths.ps1')
if (-not $GameDir) { $GameDir = Join-Path $Gta2Dist 'GTA2' }
$Desk = 'gta2-test'

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class TestDesk {
    [DllImport("user32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr CreateDesktopW(string name, IntPtr dev, IntPtr mode, int flags, uint access, IntPtr sa);
    [DllImport("user32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr OpenDesktopW(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError=true)] static extern bool SetThreadDesktop(IntPtr d);
    [DllImport("user32")] static extern IntPtr GetThreadDesktop(uint tid);
    [DllImport("kernel32")] static extern uint GetCurrentThreadId();
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr d, EnumProc cb, IntPtr l);
    [DllImport("user32")] static extern bool EnumChildWindows(IntPtr h, EnumProc cb, IntPtr l);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] static extern IntPtr GetForegroundWindow();
    // samples the foreground window for ms milliseconds; returns how often it belonged to process pid
    public static int ForegroundHits(int pid, int ms) {
        int hits = 0;
        for (int t = 0; t < ms && hits == 0; t += 100) { uint p; GetWindowThreadProcessId(GetForegroundWindow(), out p); if (p == pid) hits++; Thread.Sleep(100); }
        return hits;
    }
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32")] static extern bool RedrawWindow(IntPtr h, IntPtr r, IntPtr rgn, uint flags);
    [DllImport("user32")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32")] static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32")] static extern int MapWindowPoints(IntPtr from, IntPtr to, ref RECT r, int n);
    [DllImport("user32")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32")] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct STARTUPINFO {
        public int cb; public string reserved, desktop, title; public int x, y, w, h, xc, yc, fill, flags; public short show, r2; public IntPtr r3, i, o, e; }
    [StructLayout(LayoutKind.Sequential)] struct PROCINFO { public IntPtr hp, ht; public int pid, tid; }
    [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inh, int flags, IntPtr env, string dir, ref STARTUPINFO si, out PROCINFO pi);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32")] static extern bool GetExitCodeProcess(IntPtr h, out uint code);
    const uint DESKTOP_ALL = 0x01FF;

    public static int Start(string desk, string exe, string args, string dir) {
        var si = new STARTUPINFO(); si.cb = Marshal.SizeOf(si);
        if (desk != "Default") {
            IntPtr h = CreateDesktopW(desk, IntPtr.Zero, IntPtr.Zero, 0, DESKTOP_ALL | 0x000F0000, IntPtr.Zero);
            if (h == IntPtr.Zero) throw new Exception("CreateDesktop failed " + Marshal.GetLastWin32Error());
            // the desktop lives as long as a process uses it; our handle is left open on purpose
            si.desktop = "WinSta0\\" + desk;
        } else {
            si.flags = 1; si.show = 4;   // STARTF_USESHOWWINDOW + SW_SHOWNOACTIVATE: the first ShowWindow does not activate
        }
        PROCINFO pi;
        var cmd = new StringBuilder("\"" + exe + "\" " + args);
        if (!CreateProcessW(exe, cmd, IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, dir, ref si, out pi))
            throw new Exception("CreateProcess failed " + Marshal.GetLastWin32Error());
        CloseHandle(pi.ht);
        if (WaitForSingleObject(pi.hp, 2000) == 0) { uint code; GetExitCodeProcess(pi.hp, out code); CloseHandle(pi.hp); throw new Exception(String.Format("process exited at once, code 0x{0:X8}", code)); }
        CloseHandle(pi.hp);
        return pi.pid;
    }

    // runs fn on a fresh thread attached to the test desktop
    static T OnDesk<T>(string desk, Func<IntPtr, T> fn) {
        T result = default(T); Exception err = null;
        var t = new Thread(() => {
            try {
                IntPtr d;
                if (desk == "Default") d = GetThreadDesktop(GetCurrentThreadId());   // the user's own desktop
                else {
                    d = OpenDesktopW(desk, 0, false, DESKTOP_ALL);
                    if (d == IntPtr.Zero) throw new Exception("test desktop not found (nothing started?)");
                    if (!SetThreadDesktop(d)) throw new Exception("SetThreadDesktop " + Marshal.GetLastWin32Error());
                }
                result = fn(d);
            } catch (Exception e) { err = e; }
        });
        t.Start(); t.Join();
        if (err != null) throw err;
        return result;
    }

    static string Txt(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
    static string Cls(IntPtr h) { var s = new StringBuilder(256); GetClassNameW(h, s, 256); return s.ToString(); }

    static List<IntPtr> Tops(IntPtr d, int[] pids) {
        var list = new List<IntPtr>();
        EnumDesktopWindows(d, (h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (IsWindowVisible(h) && Array.IndexOf(pids, (int)pid) >= 0) list.Add(h);
            return true; }, IntPtr.Zero);
        return list;
    }

    static IntPtr Find(IntPtr d, int[] pids, string title) {
        foreach (var h in Tops(d, pids))
            if (System.Text.RegularExpressions.Regex.IsMatch(Txt(h), title)) return h;
        throw new Exception("no window matching '" + title + "'");
    }

    public static string List(string desk, int[] pids) {
        return OnDesk(desk, d => {
            var sb = new StringBuilder();
            foreach (var h in Tops(d, pids)) { RECT r; GetWindowRect(h, out r); uint pid; GetWindowThreadProcessId(h, out pid);
                sb.AppendFormat("{0:X8} pid {1} [{2}] '{3}' {4}x{5}\n", h.ToInt64(), pid, Cls(h), Txt(h), r.R - r.L, r.B - r.T); }
            return sb.ToString(); });
    }

    public static string Dump(string desk, int[] pids, string title) {
        return OnDesk(desk, d => {
            var w = Find(d, pids, title); var sb = new StringBuilder();
            EnumChildWindows(w, (h, l) => { RECT r; GetWindowRect(h, out r); MapWindowPoints(IntPtr.Zero, GetParent(h), ref r, 2);
                sb.AppendFormat("{0,6} [{1}] '{2}' {3},{4} {5}x{6}{7}\n", GetDlgCtrlID(h), Cls(h), Txt(h), r.L, r.T, r.R - r.L, r.B - r.T, IsWindowVisible(h) ? "" : " (hidden)"); return true; }, IntPtr.Zero);
            return sb.ToString(); });
    }

    public static void WShot(string desk, int[] pids, string title, string file) {
        OnDesk(desk, d => {
            var w = Find(d, pids, title); RECT r; GetWindowRect(w, out r);
            RedrawWindow(w, IntPtr.Zero, IntPtr.Zero, 0x0001 | 0x0004 | 0x0080 | 0x0100);   // INVALIDATE|ERASE|ALLCHILDREN|UPDATENOW
            Thread.Sleep(200);
            using (var bmp = new Bitmap(Math.Max(1, r.R - r.L), Math.Max(1, r.B - r.T))) {
                using (var g = Graphics.FromImage(bmp)) { IntPtr dc = g.GetHdc(); PrintWindow(w, dc, 2); g.ReleaseHdc(dc); }
                bmp.Save(file, ImageFormat.Png);
            }
            return 0; });
    }

    public static void Click(string desk, int[] pids, string title, int x, int y, bool right) {
        OnDesk(desk, d => {
            var w = Find(d, pids, title); IntPtr lp = (IntPtr)((y << 16) | (x & 0xFFFF));
            PostMessageW(w, 0x0200, IntPtr.Zero, lp);
            PostMessageW(w, right ? 0x0204u : 0x0201u, (IntPtr)(right ? 2 : 1), lp);
            Thread.Sleep(60);
            PostMessageW(w, right ? 0x0205u : 0x0202u, IntPtr.Zero, lp);
            return 0; });
    }

    public static void Press(string desk, int[] pids, string title, int id, bool post) {
        OnDesk(desk, d => { var w = Find(d, pids, title); var c = FindCtl(w, id);
            if (c == IntPtr.Zero) throw new Exception("no control " + id);
            if (post) PostMessageW(c, 0x00F5, IntPtr.Zero, IntPtr.Zero);   // posted: a button that opens a modal dialog
            else SendMessageW(c, 0x00F5, IntPtr.Zero, IntPtr.Zero); return 0; });   // BM_CLICK: a button or check box in any page
    }

    public static void Cmd(string desk, int[] pids, string title, int id) {
        OnDesk(desk, d => { var w = Find(d, pids, title); if (id >= 0x10000) SendMessageW(w, (uint)(id & 0xFFFF), (IntPtr)(id >> 17), IntPtr.Zero); else if (id >= 0xF000) PostMessageW(w, 0x0112, (IntPtr)id, IntPtr.Zero); else PostMessageW(w, 0x0111, (IntPtr)id, GetDlgItem(w, id)); return 0; });   // 0xF000 and up: WM_SYSCOMMAND
    }

    public static void Tab(string desk, int[] pids, string title, int index) {
        OnDesk(desk, d => { var w = Find(d, pids, title); SendMessageW(w, 0x0465, (IntPtr)index, IntPtr.Zero); return 0; });   // PSM_SETCURSEL
    }

    // control with this id anywhere below the window (also on property sheet pages)
    static IntPtr FindCtl(IntPtr w, int id) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(w, (h, l) => { if (GetDlgCtrlID(h) == id && IsWindowVisible(h)) { found = h; return false; } return true; }, IntPtr.Zero);
        return found;
    }

    // list box / combo box: select item index and tell the dialog (LBN_SELCHANGE / CBN_SELCHANGE)
    public static void Select(string desk, int[] pids, string title, int id, int index, bool select) {
        OnDesk(desk, d => {
            var w = Find(d, pids, title); var c = FindCtl(w, id);
            if (c == IntPtr.Zero) throw new Exception("no control " + id);
            if (Cls(c).ToLower().Contains("listview")) {   // LVM_ENSUREVISIBLE: scroll a list view to the row (past the end: the last row)
                int n = (int)SendMessageW(c, 0x1004, IntPtr.Zero, IntPtr.Zero);   // LVM_GETITEMCOUNT
                SendMessageW(c, 0x1013, (IntPtr)Math.Min(index, n - 1), IntPtr.Zero);
                if (select) {   // select the row like the keyboard does: Home, then Down (the dialog gets LVN_ITEMCHANGED)
                    SendMessageW(c, 0x0100, (IntPtr)0x24, IntPtr.Zero); SendMessageW(c, 0x0101, (IntPtr)0x24, IntPtr.Zero);
                    for (int i = 0; i < Math.Min(index, n - 1); i++) { SendMessageW(c, 0x0100, (IntPtr)0x28, IntPtr.Zero); SendMessageW(c, 0x0101, (IntPtr)0x28, IntPtr.Zero); }
                }
                return 0; }
            bool combo = Cls(c).ToLower().Contains("combo");
            SendMessageW(c, combo ? 0x014Eu : 0x0186u, (IntPtr)index, IntPtr.Zero);          // CB_SETCURSEL / LB_SETCURSEL
            PostMessageW(GetParent(c), 0x0111, (IntPtr)((1 << 16) | id), c);                   // WM_COMMAND, SELCHANGE = 1
            return 0; });
    }

    public static void SetText(string desk, int[] pids, string title, int id, string text) {
        OnDesk(desk, d => { var w = Find(d, pids, title); var c = GetDlgItem(w, id); if (c == IntPtr.Zero) c = FindCtl(w, id);   // also in a property sheet page
            if (c == IntPtr.Zero) throw new Exception("no control " + id);
            SendMessageW(c, 0x000C, IntPtr.Zero, text); return 0; });
    }
}
'@

# DirectInput key codes for -Keys
$dik = @{ esc = 0x01; enter = 0x1C; space = 0x39; up = 0xC8; down = 0xD0; left = 0xCB; right = 0xCD; tab = 0x0F;
          bksp = 0x0E; f1 = 0x3B; f2 = 0x3C; ctrl = 0x1D; alt = 0x38; shift = 0x2A }
$i = 2; foreach ($c in '1234567890'.ToCharArray()) { $dik["$c"] = $i++ }
$rows = @{ 0x10 = 'qwertyuiop'; 0x1E = 'asdfghjkl'; 0x2C = 'zxcvbnm' }
foreach ($k in $rows.Keys) { $i = $k; foreach ($c in $rows[$k].ToCharArray()) { $dik["$c"] = $i++ } }

function Get-TestPids {
    # only processes in test mode (dplayx.dll writes gta2-test-<pid>.run): the user's own GTA2 is never touched
    @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and ($_.Path.StartsWith($GameDir, [StringComparison]::OrdinalIgnoreCase) -or $_.Path -match '\\GTA2-(test-)?run(-\d+)?\\') -and (Test-Path (Join-Path $GameDir "gta2-test-$($_.Id).run"))
    } | ForEach-Object Id)
}
function Get-GamePid {
    if ($Id) { return $Id }
    $p = @(Get-Process gta2 -ErrorAction SilentlyContinue | Where-Object { $pids -contains $_.Id })
    if ($p.Count -ne 1) { throw "$($p.Count) game processes running: pass -Id" }
    $p[0].Id
}
$pids = [int[]]@(Get-TestPids)
if ($Proc) { $pids = [int[]]@($Proc) }
# window commands: the test windows are on the invisible desktop (default start), or on the user's one (-Visible)
if ($Action -ne 'start' -and $pids.Count) {
    $Desk = 'Default'
    try { if ([TestDesk]::List('Default', $pids) -notmatch '\S') { $Desk = 'gta2-test' } } catch { }
}
# dialog actions wait up to 10 s for their window (a slow first start, e.g. a virus scan of the new build)
function Invoke-Window([scriptblock]$b) {
    for ($i = 0; ; $i++) {
        try { return & $b } catch { if ($i -ge 40 -or "$_" -notmatch 'no window matching') { throw }; Start-Sleep -Milliseconds 250 }
    }
}
switch ($Action) {
    'start' {
        $env:GTA2_TEST = '1'          # dplayx.dll test mode
        $env:GTA2_TEST_DIR = $GameDir # marker and requests (the single exe runs its programs from a temporary folder)
        if ($Visible) { $env:GTA2_TEST_POS = $Pos }   # visible: never activated, at -Pos (default top left), 10% volume
        else {
            Remove-Item env:GTA2_TEST_POS -ErrorAction SilentlyContinue
            if (-not $env:GTA2_TEST_VOLUME) { $env:GTA2_TEST_VOLUME = '0' }   # background: silent (the user may be playing something else)
        }
        $Desk = if ($Visible) { 'Default' } else { 'gta2-test' }
        $file = if ($Exe -eq 'game') { 'gta2.exe' } else { 'gta2 manager.exe' }
        if ($Exe -eq 'single') {      # dist\GTA2.exe, with its own saves folder (never the user's Documents\My Games\GTA2)
            $file = '..\GTA2.exe'
            $env:GTA2_SAVES = Join-Path (Split-Path $GameDir) 'test-saves'
            $before = @(Get-TestPids)
        }
        if (-not $Visible) { $p = [TestDesk]::Start($Desk, (Join-Path $GameDir $file), $GameArgs, $GameDir) }
        else {
            # Started through WMI, so the process does not inherit foreground rights from VS Code (a process
            # started by the active app may activate its first window); it also shows without activation.
            $envs = [string[]]@(Get-ChildItem env: | ForEach-Object { "$($_.Name)=$($_.Value)" })
            $si = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ ShowWindow = [uint16]4; EnvironmentVariables = $envs }
            $cmd = '"' + (Join-Path $GameDir $file) + '" ' + $GameArgs
            $r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmd; CurrentDirectory = $GameDir; ProcessStartupInformation = $si }
            if ($r.ReturnValue -ne 0) { throw "Win32_Process.Create failed: $($r.ReturnValue)" }
            $p = [int]$r.ProcessId
        }
        if ($Exe -eq 'single') {      # the launcher starts the game program; that one is the test process
            for ($i = 0; $i -lt 100; $i++) {
                $new = @(Get-TestPids | Where-Object { $before -notcontains $_ })
                if ($new.Count) { $p = $new[0]; break }
                Start-Sleep -Milliseconds 100
            }
            if (-not $new.Count) { throw 'GTA2.exe started no game program within 10 s' }
        }
        "started $file pid $p ($(if ($Visible) { 'visible on the user''s desktop' } else { 'background: invisible desktop, volume 0' }))"
        if ($Visible) {
            $hits = [TestDesk]::ForegroundHits($p, 8000)
            if ($hits) { Stop-Process -Id $p -Force; throw "test window took the foreground: stopped it" } else { 'focus check: never in the foreground (8 s)' }
        }
    }
    'list' { "desktop: $(if ($Desk -eq 'Default') { 'Default (the user''s screen)' } else { "$Desk (invisible)" })"; [TestDesk]::List($Desk, $pids) }
    'dump' { [TestDesk]::Dump($Desk, $pids, $Title) }
    'wshot' { [TestDesk]::WShot($Desk, $pids, $Title, [IO.Path]::GetFullPath($Out)); "saved $Out" }
    'shot' {
        $gp = Get-GamePid
        $out = [IO.Path]::GetFullPath($Out)
        $bmp = [IO.Path]::ChangeExtension($out, '.bmp')
        Remove-Item $bmp -ErrorAction SilentlyContinue
        $req = Join-Path $GameDir "gta2-test-$gp.shot"
        Set-Content $req $bmp -Encoding ASCII
        for ($i = 0; $i -lt 50 -and (Test-Path $req); $i++) { Start-Sleep -Milliseconds 100 }
        if (Test-Path $req) { Remove-Item $req; throw 'no frame drawn within 5 s' }
        Add-Type -AssemblyName System.Drawing
        $img = [Drawing.Image]::FromFile($bmp); $img.Save($out, [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
        Remove-Item $bmp
        "saved $Out"
    }
    'keys' {
        $gp = Get-GamePid
        $lines = foreach ($k in ($Keys -split '\s+' | Where-Object { $_ })) {
            $name = $k.ToLower(); $hold = $Hold
            if ($name -match '^(.+)\*(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }   # key*ms holds longer
            if (-not $dik.ContainsKey($name)) { throw "unknown key '$name'" }
            '{0:X2} {1} {2}' -f $dik[$name], $hold, $Pause
        }
        Set-Content (Join-Path $GameDir "gta2-test-$gp.keys") $lines -Encoding ASCII
        "sent $(@($lines).Count) keys to pid $gp"
    }
    'click' { [TestDesk]::Click($Desk, $pids, $Title, $X, $Y, [bool]$Right) }
    'press' { Invoke-Window { [TestDesk]::Press($Desk, $pids, $Title, $Id, [bool]$Post) } }
    'cmd' { Invoke-Window { [TestDesk]::Cmd($Desk, $pids, $Title, $Id) } }
    'text' { Invoke-Window { [TestDesk]::SetText($Desk, $pids, $Title, $Id, $Text) } }
    'tab' { Invoke-Window { [TestDesk]::Tab($Desk, $pids, $Title, $Id) } }
    'select' { Invoke-Window { [TestDesk]::Select($Desk, $pids, $Title, $Id, $X, [bool]$Pick) } }
    'stop' {
        foreach ($p in $pids) { Stop-Process -Id $p -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Milliseconds 300
        Remove-Item (Join-Path $GameDir 'gta2-test-*.shot'), (Join-Path $GameDir 'gta2-test-*.keys'), (Join-Path $GameDir 'gta2-test-*.run') -ErrorAction SilentlyContinue   # gta2-test-settings.ini stays
        "stopped $($pids.Count) process(es)"
    }
}
