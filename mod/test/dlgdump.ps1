# Deep dump of a test window's controls (background test desktop by default): id, class, style, text (WM_GETTEXT),
# position, hidden / disabled; combo and list boxes with every item and the selection, check box state, edit
# limits, trackbar position, list view columns and rows (row text of every column, "(selected)").
#   dlgdump.ps1 -Proc <pid> [-Title regex] [-Desk gta2-test]       the dump as text
#   dlgdump.ps1 -Proc <pid> -Ctl <id> -Msg <msg> [-W n] [-L n] [-ToDlg]   send one message to a control of "Network GTA2"
#                                                                    (-ToDlg: to the dialog, lParam = the control)
param([int]$Proc, [string]$Title = 'Network GTA2', [string]$Desk = 'gta2-test', [int]$Ctl = 0, [int]$Msg = 0, [int]$W = 0, [int]$L = 0, [switch]$ToDlg)
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Threading;
using System.Runtime.InteropServices;
public static class DlgDump {
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr OpenDesktopW(string n, int f, bool i, uint a);
    [DllImport("user32")] static extern bool SetThreadDesktop(IntPtr d);
    delegate bool EP(IntPtr h, IntPtr l);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr d, EP cb, IntPtr l);
    [DllImport("user32")] static extern bool EnumChildWindows(IntPtr h, EP cb, IntPtr l);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
    [DllImport("user32")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32")] static extern int GetWindowLongW(IntPtr h, int i);
    [DllImport("user32")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] static extern bool IsWindowEnabled(IntPtr h);
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, R, B; }
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32")] static extern int MapWindowPoints(IntPtr f, IntPtr t, ref RECT r, int n);
    [DllImport("user32")] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
    [DllImport("kernel32")] static extern IntPtr OpenProcess(uint a, bool i, uint p);
    [DllImport("kernel32")] static extern IntPtr VirtualAllocEx(IntPtr p, IntPtr a, int s, uint t, uint pr);
    [DllImport("kernel32")] static extern bool ReadProcessMemory(IntPtr p, IntPtr a, byte[] b, int s, out int r);
    [DllImport("kernel32")] static extern bool WriteProcessMemory(IntPtr p, IntPtr a, byte[] b, int s, out int r);
    static int SMI(IntPtr h, uint m, IntPtr w, IntPtr l) { return unchecked((int)SendMessageW(h, m, w, l).ToInt64()); }
    static string Cls(IntPtr h) { var s = new StringBuilder(256); GetClassNameW(h, s, 256); return s.ToString(); }
    static string Txt(IntPtr h) { var s = new StringBuilder(4096); SendMessageW(h, 0x0D, (IntPtr)4096, s); return s.ToString(); }
    static string Esc(string s) { return s.Replace("\r", "\\r").Replace("\n", "\\n"); }

    static string ListView(IntPtr h, uint pid) {
        var sb = new StringBuilder();
        IntPtr hp = OpenProcess(0x0008 | 0x0010 | 0x0020 | 0x0400, false, pid);
        if (hp == IntPtr.Zero) return "   (cannot open process)\n";
        IntPtr mem = VirtualAllocEx(hp, IntPtr.Zero, 4096, 0x3000, 0x04);
        int rd;
        // columns: LVCOLUMNA (32-bit): mask, fmt, cx, pszText, cchTextMax, iSubItem = 24 bytes; text at +512
        for (int c = 0; c < 16; c++) {
            byte[] col = new byte[24];
            BitConverter.GetBytes(0x1 | 0x2 | 0x4).CopyTo(col, 0);    // FMT|WIDTH|TEXT
            BitConverter.GetBytes((int)mem + 512).CopyTo(col, 12);
            BitConverter.GetBytes(256).CopyTo(col, 16);
            WriteProcessMemory(hp, mem, col, 24, out rd);
            if (SendMessageW(h, 0x1000 + 25, (IntPtr)c, mem) == IntPtr.Zero) break;   // LVM_GETCOLUMNA
            byte[] b = new byte[24]; ReadProcessMemory(hp, mem, b, 24, out rd);
            byte[] t = new byte[256]; ReadProcessMemory(hp, (IntPtr)((int)mem + 512), t, 256, out rd);
            string s = Encoding.Default.GetString(t); s = s.Substring(0, Math.Max(0, s.IndexOf('\0')));
            sb.AppendFormat("   column {0}: '{1}' width {2}\n", c, s, BitConverter.ToInt32(b, 8));
        }
        int n = SMI(h, 0x1000 + 4, IntPtr.Zero, IntPtr.Zero);   // LVM_GETITEMCOUNT
        int ncol = 0; for (; ncol < 16; ncol++) { byte[] col = new byte[24]; BitConverter.GetBytes(0x4).CopyTo(col, 0); BitConverter.GetBytes((int)mem + 512).CopyTo(col, 12); BitConverter.GetBytes(256).CopyTo(col, 16); WriteProcessMemory(hp, mem, col, 24, out rd); if (SendMessageW(h, 0x1000 + 25, (IntPtr)ncol, mem) == IntPtr.Zero) break; }
        sb.AppendFormat("   items: {0}\n", n);
        for (int i = 0; i < n; i++) {
            var row = new StringBuilder();
            for (int c = 0; c < Math.Max(1, ncol); c++) {
                // LVITEMA: mask, iItem, iSubItem, state, stateMask, pszText, cchTextMax ...
                byte[] it = new byte[60];
                BitConverter.GetBytes(0x1).CopyTo(it, 0); BitConverter.GetBytes(i).CopyTo(it, 4); BitConverter.GetBytes(c).CopyTo(it, 8);
                BitConverter.GetBytes((int)mem + 512).CopyTo(it, 20); BitConverter.GetBytes(256).CopyTo(it, 24);
                WriteProcessMemory(hp, mem, it, 60, out rd);
                SendMessageW(h, 0x1000 + 45, (IntPtr)i, mem);   // LVM_GETITEMTEXTA
                byte[] t = new byte[256]; ReadProcessMemory(hp, (IntPtr)((int)mem + 512), t, 256, out rd);
                string s = Encoding.Default.GetString(t); s = s.Substring(0, Math.Max(0, s.IndexOf('\0')));
                row.Append((c > 0 ? " | " : "") + s);
            }
            int sel = SMI(h, 0x1000 + 44, (IntPtr)i, (IntPtr)0x2);   // LVM_GETITEMSTATE LVIS_SELECTED
            sb.AppendFormat("   [{0}] {1}{2}\n", i, row, sel != 0 ? "  (selected)" : "");
        }
        return sb.ToString();
    }

    public static void Send(string desk, int pid, string title, int id, uint msg, int w, int l, bool toDlg) {
        var th = new Thread(() => {
            IntPtr d = OpenDesktopW(desk, 0, false, 0x10000000); SetThreadDesktop(d);
            EnumDesktopWindows(d, (win, x) => { uint p; GetWindowThreadProcessId(win, out p); if (p != pid || Txt(win) != title) return true;
                IntPtr c = IntPtr.Zero; EnumChildWindows(win, (h, y) => { if (GetDlgCtrlID(h) == id && GetParent(h) == win) c = h; return true; }, IntPtr.Zero);
                if (toDlg) SendMessageW(win, msg, (IntPtr)w, c); else SendMessageW(c, msg, (IntPtr)w, (IntPtr)l);
                return false; }, IntPtr.Zero); });
        th.Start(); th.Join();
    }
    public static string Dump(string desk, int pid, string title) {
        string result = "";
        var th = new Thread(() => {
            IntPtr d = OpenDesktopW(desk, 0, false, 0x10000000);
            SetThreadDesktop(d);
            var sb = new StringBuilder();
            EnumDesktopWindows(d, (w, l) => {
                uint p; GetWindowThreadProcessId(w, out p);
                if (p != pid) return true;
                string wt = Txt(w);
                if (!System.Text.RegularExpressions.Regex.IsMatch(wt, title)) return true;
                sb.AppendFormat("WINDOW '{0}' [{1}] style {2:X8}\n", wt, Cls(w), GetWindowLongW(w, -16));
                EnumChildWindows(w, (h, l2) => {
                    RECT r; GetWindowRect(h, out r); MapWindowPoints(IntPtr.Zero, GetParent(h), ref r, 2);
                    string c = Cls(h); int st = GetWindowLongW(h, -16);
                    sb.AppendFormat("{0,6} (0x{0:X4}) [{1}] style {2:X8} '{3}' at {4},{5} {6}x{7}{8}{9}{10}\n", GetDlgCtrlID(h), c, st, Esc(Txt(h)),
                        r.L, r.T, r.R - r.L, r.B - r.T, IsWindowVisible(h) ? "" : " HIDDEN", IsWindowEnabled(h) ? "" : " DISABLED",
                        GetParent(h) == w ? "" : " (parent " + GetDlgCtrlID(GetParent(h)) + ")");
                    if (c == "ComboBox") {
                        int n = SMI(h, 0x146, IntPtr.Zero, IntPtr.Zero);
                        int cur = SMI(h, 0x147, IntPtr.Zero, IntPtr.Zero);
                        sb.AppendFormat("   combo type {0}, {1} items, CB_GETCURSEL={2}\n", (st & 3) == 3 ? "DROPDOWNLIST" : (st & 3) == 2 ? "DROPDOWN" : "SIMPLE", n, cur);
                        for (int i = 0; i < n; i++) { var s = new StringBuilder(512); SendMessageW(h, 0x148, (IntPtr)i, s);
                            int data = SMI(h, 0x150, (IntPtr)i, IntPtr.Zero);
                            sb.AppendFormat("   [{0}] '{1}' data={2}{3}\n", i, s, data, i == cur ? "  <== selected" : ""); }
                    } else if (c == "ListBox") {
                        int n = SMI(h, 0x18B, IntPtr.Zero, IntPtr.Zero);
                        int cur = SMI(h, 0x188, IntPtr.Zero, IntPtr.Zero);
                        sb.AppendFormat("   listbox {0} items, LB_GETCURSEL={1}\n", n, cur);
                        for (int i = 0; i < n; i++) { var s = new StringBuilder(512); SendMessageW(h, 0x189, (IntPtr)i, s); sb.AppendFormat("   [{0}] '{1}'\n", i, s); }
                    } else if (c == "SysListView32") {
                        sb.Append(ListView(h, (uint)pid));
                    } else if (c == "Button") {
                        int bs = st & 0xF;
                        string[] kinds = { "PUSHBUTTON", "DEFPUSHBUTTON", "CHECKBOX", "AUTOCHECKBOX", "RADIOBUTTON", "3STATE", "AUTO3STATE", "GROUPBOX", "USERBUTTON", "AUTORADIOBUTTON", "PUSHBOX", "OWNERDRAW" };
                        string k = bs < kinds.Length ? kinds[bs] : bs.ToString();
                        int chk = SMI(h, 0xF0, IntPtr.Zero, IntPtr.Zero);
                        sb.AppendFormat("   button {0}{1}\n", k, (bs == 2 || bs == 3 || bs == 4 || bs == 5 || bs == 6 || bs == 9) ? ", checked=" + chk : "");
                    } else if (c == "Edit") {
                        int lim = SMI(h, 0xD5, IntPtr.Zero, IntPtr.Zero);
                        sb.AppendFormat("   edit limit {0}{1}{2}{3}\n", lim, (st & 0x4) != 0 ? " MULTILINE" : "", (st & 0x800) != 0 ? " READONLY" : "", (st & 0x2000) != 0 ? " NUMBER" : "");
                    } else if (c == "msctls_trackbar32") {
                        sb.AppendFormat("   trackbar pos {0} range {1}..{2}\n", SMI(h, 0x400, IntPtr.Zero, IntPtr.Zero), SMI(h, 0x401, IntPtr.Zero, IntPtr.Zero), SMI(h, 0x402, IntPtr.Zero, IntPtr.Zero));
                    }
                    return true; }, IntPtr.Zero);
                return true; }, IntPtr.Zero);
            result = sb.ToString();
        });
        th.Start(); th.Join();
        return result;
    }
}
'@
if ($Ctl) { [DlgDump]::Send($Desk, $Proc, 'Network GTA2', $Ctl, [uint32]$Msg, $W, $L, [bool]$ToDlg) } else { [DlgDump]::Dump($Desk, $Proc, $Title) }





