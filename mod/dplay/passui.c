/* Game password in GTA2's "Network GTA2" dialog (gta2.exe).
 *
 * GTA2 has no password support of its own: it creates and joins sessions without one. Here:
 * - a "Password" field under Name on the game list page (added when the dialog opens, in the dialog's own
 *   font and edit style). Create: the game gets that password (empty = none, session.c). Join: a password
 *   typed there is the first one tried.
 * - joining a password game ("(password)" in the list) without one, or with a wrong one, opens a small
 *   "Password" dialog in the same style (Join / Cancel). Cancel = no join.
 * The password is kept in memory only (never in the settings file or the log).
 * Also a plain message dialog in the same style (passui_notice: joining a game of another mod version). */
#include "gta2online.h"
#include <string.h>
#include <stdio.h>

enum { ID_JOIN = 1001, ID_CREATE = 1002, ID_NAME_LABEL = 1003, ID_NAME = 1004, ID_START = 1021,
       ID_PASS_LABEL = 0x7A61, ID_PASS = 0x7A62, ID_ASK_TEXT = 0x7A63, ID_ASK_LABEL = 0x7A64, ID_ASK_EDIT = 0x7A65,
       TIMER_ID = 0x6A22, PASS_MAX = 63 };

static HHOOK g_hook;
static HWND g_dlg;                    /* "Network GTA2" */
static WNDPROC g_old;
static WCHAR g_field[64];             /* the Password field when Join was pressed */

static RECT rect_in(HWND parent, HWND h)
{
    RECT r = { 0, 0, 0, 0 };
    if (h) { GetWindowRect(h, &r); MapWindowPoints(NULL, parent, (POINT *)&r, 2); }
    return r;
}

static HFONT dlg_font(HWND d)
{
    HFONT f = d ? (HFONT)SendMessageW(GetDlgItem(d, ID_NAME_LABEL), WM_GETFONT, 0, 0) : NULL;
    return f;                         /* NULL: GTA2 leaves its controls in the (bold) system font, so do we */
}

static int text_width(HWND h, HFONT f, const WCHAR *s)
{
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, f ? (HGDIOBJ)f : GetStockObject(SYSTEM_FONT));
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    return sz.cx;
}

/* the edit style of GTA2's Name field (3D border etc.), for our edits */
static void edit_style(HWND d, DWORD *style, DWORD *ex)
{
    HWND name = d ? GetDlgItem(d, ID_NAME) : NULL;
    *style = name ? (DWORD)GetWindowLongW(name, GWL_STYLE) : (WS_BORDER | ES_AUTOHSCROLL);
    *ex = name ? (DWORD)GetWindowLongW(name, GWL_EXSTYLE) : WS_EX_CLIENTEDGE;
    *style = (*style & ~(DWORD)(WS_DISABLED | ES_PASSWORD)) | WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL;
}

/* ---------------------------------------------------------------- the Password field (game list page) */

static void add_field(HWND d)
{
    HWND label = GetDlgItem(d, ID_NAME_LABEL), name = GetDlgItem(d, ID_NAME);
    if (!label || !name || GetDlgItem(d, ID_PASS)) return;
    RECT l = rect_in(d, label), e = rect_in(d, name);
    HFONT font = dlg_font(d);
    int top = e.bottom + 10, lw = l.right - l.left, lh = l.bottom - l.top, eh = e.bottom - e.top;
    int ex = e.left;
    if (text_width(d, font, L"Password") > e.left - l.left - 4) {   /* longer than "Name": label above the field */
        lw = e.right - l.left; lh = eh;
        ex = l.left;
    }
    HWND pl = CreateWindowExW(0, L"STATIC", L"Password", WS_CHILD | WS_VISIBLE | SS_LEFT, l.left, top, lw, lh, d,
                              (HMENU)(INT_PTR)ID_PASS_LABEL, NULL, NULL);
    int etop = ex == e.left ? top : top + lh;
    DWORD style, exs;
    edit_style(d, &style, &exs);
    HWND pe = CreateWindowExW(exs, L"EDIT", L"", style, ex, etop, e.right - ex, eh, d, (HMENU)(INT_PTR)ID_PASS, NULL, NULL);
    if (!pl || !pe) return;
    SendMessageW(pl, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(pe, WM_SETFONT, (WPARAM)SendMessageW(name, WM_GETFONT, 0, 0), FALSE);
    SendMessageW(pe, EM_LIMITTEXT, PASS_MAX, 0);
    SetWindowPos(pe, name, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   /* Tab: Name, then Password */
    SetWindowPos(pl, name, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

/* shown with the game list page only (GTA2 shows and hides its pages' controls itself) */
static void follow_page(HWND d)
{
    HWND create = GetDlgItem(d, ID_CREATE);
    BOOL on = create && (GetWindowLongW(create, GWL_STYLE) & WS_VISIBLE);
    for (int id = ID_PASS_LABEL; id <= ID_PASS; id++) {
        HWND h = GetDlgItem(d, id);
        if (h && !!(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != on) ShowWindow(h, on ? SW_SHOWNA : SW_HIDE);
    }
}

static LRESULT CALLBACK list_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER && w == TIMER_ID) { follow_page(d); return 0; }
    if (msg == WM_COMMAND && (LOWORD(w) == ID_CREATE || LOWORD(w) == ID_JOIN) && HIWORD(w) == BN_CLICKED) {
        WCHAR pw[64] = L"";
        GetDlgItemTextW(d, ID_PASS, pw, 64);
        if (LOWORD(w) == ID_CREATE) {
            ses_set_host_password(pw);           /* session.c: used by the Open(create) GTA2 makes now */
            gl_log("password: Create %s", pw[0] ? "with a password" : "without a password");
        } else lstrcpynW(g_field, pw, 64);
        SecureZeroMemory(pw, sizeof pw);
    }
    if (msg == WM_DESTROY) { KillTimer(d, TIMER_ID); g_dlg = NULL; }
    return CallWindowProcA(g_old, d, msg, w, l);
}

/* ---------------------------------------------------------------- the Password dialog (joining) */

typedef struct { const WCHAR *game; BOOL wrong; WCHAR *out; int count; } Ask;

static HWND child(HWND d, const WCHAR *cls, const WCHAR *text, DWORD style, DWORD ex, int x, int y, int w, int h, int id, HFONT f)
{
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)(INT_PTR)id, NULL, NULL);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)f, FALSE);
    return c;
}

static INT_PTR CALLBACK ask_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    Ask *a = (Ask *)GetWindowLongPtrW(d, DWLP_USER);
    if (msg == WM_INITDIALOG) {
        a = (Ask *)l;
        SetWindowLongPtrW(d, DWLP_USER, (LONG_PTR)a);
        HFONT f = dlg_font(g_dlg);
        HWND gname = g_dlg ? GetDlgItem(g_dlg, ID_NAME) : NULL;
        HFONT ef = gname ? (HFONT)SendMessageW(gname, WM_GETFONT, 0, 0) : NULL;
        if (!ef) ef = f;
        /* pixel layout like "Network GTA2": 10 px margins, 100x30 buttons side by side */
        RECT rc = { 0, 0, 330, 150 };
        AdjustWindowRectEx(&rc, (DWORD)GetWindowLongW(d, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(d, GWL_EXSTYLE));
        SetWindowPos(d, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        WCHAR text[160];
        if (a->wrong) _snwprintf(text, 160, L"Wrong password for \"%.40ls\". Try again.", a->game);
        else _snwprintf(text, 160, L"\"%.40ls\" needs a password.", a->game);
        text[159] = 0;
        child(d, L"STATIC", text, SS_LEFT, 0, 10, 10, 310, 36, ID_ASK_TEXT, f);
        int lw = text_width(d, f, L"Password") + 10;
        child(d, L"STATIC", L"Password", SS_LEFT, 0, 10, 62, lw, 25, ID_ASK_LABEL, f);
        DWORD style, ex;
        edit_style(g_dlg, &style, &ex);
        HWND e = child(d, L"EDIT", L"", style | ES_PASSWORD, ex, 10 + lw, 58, 310 - lw, 25, ID_ASK_EDIT, ef);
        SendMessageW(e, EM_LIMITTEXT, PASS_MAX, 0);
        HWND ok = child(d, L"BUTTON", L"&Join", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 10, 110, 100, 30, IDOK, f);
        child(d, L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 0, 110, 110, 100, 30, IDCANCEL, f);
        EnableWindow(ok, FALSE);
        SetFocus(e);
        PostMessageW(d, WM_APP + 1, 0, 0);
        gl_log("password: asked for '%ls'%s", a->game, a->wrong ? " (the last one was wrong)" : "");
        return FALSE;
    }
    if (msg == WM_APP + 1) { RedrawWindow(d, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME); return TRUE; }
    if (msg == WM_COMMAND) {
        if (LOWORD(w) == ID_ASK_EDIT && HIWORD(w) == EN_CHANGE)
            EnableWindow(GetDlgItem(d, IDOK), GetWindowTextLengthW(GetDlgItem(d, ID_ASK_EDIT)) > 0);
        else if (LOWORD(w) == IDOK && a && GetWindowTextLengthW(GetDlgItem(d, ID_ASK_EDIT)) > 0) {
            GetDlgItemTextW(d, ID_ASK_EDIT, a->out, a->count);
            EndDialog(d, 1);
        } else if (LOWORD(w) == IDCANCEL) EndDialog(d, 0);
        return TRUE;
    }
    return FALSE;
}

/* joiner (session.c): the password for game `game`; wrong: the last one was refused. FALSE = cancelled.
 * The first time, a password typed in the dialog's Password field is used without asking. */
BOOL passui_ask(const WCHAR *game, BOOL wrong, WCHAR *out, int count)
{
    if (!wrong && g_field[0]) {
        lstrcpynW(out, g_field, count);
        SecureZeroMemory(g_field, sizeof g_field);
        return TRUE;
    }
    SecureZeroMemory(g_field, sizeof g_field);
    /* in-memory template: caption "Password", controls made in WM_INITDIALOG */
    static struct { DLGTEMPLATE t; WORD menu, cls; WCHAR title[9]; } __attribute__((aligned(4))) tpl;
    memset(&tpl, 0, sizeof tpl);
    tpl.t.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    tpl.t.cx = 200; tpl.t.cy = 90;
    memcpy(tpl.title, L"Password", sizeof L"Password");
    Ask a = { game, wrong, out, count };
    out[0] = 0;
    INT_PTR r = DialogBoxIndirectParamW(GetModuleHandleW(NULL), &tpl.t, g_dlg && IsWindow(g_dlg) ? g_dlg : NULL, ask_proc, (LPARAM)&a);
    if (r != 1) { SecureZeroMemory(out, (size_t)count * 2); return FALSE; }
    return out[0] != 0;
}

/* ---------------------------------------------------------------- a message (joining a game of another mod version) */

static INT_PTR CALLBACK notice_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_INITDIALOG) {
        const WCHAR *text = (const WCHAR *)l;
        HFONT f = dlg_font(g_dlg);
        /* the text wrapped at 310 px, an OK button like "Network GTA2"'s (100x30), 10 px margins */
        RECT tr = { 0, 0, 310, 0 };
        HDC dc = GetDC(d);
        HGDIOBJ old = SelectObject(dc, f ? (HGDIOBJ)f : GetStockObject(SYSTEM_FONT));
        DrawTextW(dc, text, -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(d, dc);
        int th = tr.bottom + 4;
        RECT rc = { 0, 0, 330, 10 + th + 14 + 30 + 10 };
        AdjustWindowRectEx(&rc, (DWORD)GetWindowLongW(d, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(d, GWL_EXSTYLE));
        SetWindowPos(d, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        child(d, L"STATIC", text, SS_LEFT | SS_NOPREFIX, 0, 10, 10, 310, th, ID_ASK_TEXT, f);
        HWND ok = child(d, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 115, 10 + th + 14, 100, 30, IDOK, f);
        SetFocus(ok);
        PostMessageW(d, WM_APP + 1, 0, 0);
        return FALSE;
    }
    if (msg == WM_APP + 1) { RedrawWindow(d, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME); return TRUE; }
    if (msg == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) { EndDialog(d, 1); return TRUE; }
    return FALSE;
}

/* joiner (session.c): a message with OK, over "Network GTA2" */
void passui_notice(const WCHAR *title, const WCHAR *text)
{
    static struct { DLGTEMPLATE t; WORD menu, cls; WCHAR title[40]; } __attribute__((aligned(4))) tpl;
    memset(&tpl, 0, sizeof tpl);
    tpl.t.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    tpl.t.cx = 200; tpl.t.cy = 90;
    lstrcpynW(tpl.title, title, 40);
    DialogBoxIndirectParamW(GetModuleHandleW(NULL), &tpl.t, g_dlg && IsWindow(g_dlg) ? g_dlg : NULL, notice_proc, (LPARAM)text);
}

/* ---------------------------------------------------------------- hook */

static LRESULT CALLBACK ret_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT *m = (const CWPRETSTRUCT *)l;
        if (m->message == WM_INITDIALOG && m->hwnd != g_dlg && GetDlgItem(m->hwnd, ID_CREATE) && GetDlgItem(m->hwnd, ID_NAME) &&
            GetDlgItem(m->hwnd, ID_START)) {
            g_dlg = m->hwnd;
            add_field(m->hwnd);
            g_old = (WNDPROC)SetWindowLongPtrA(m->hwnd, GWLP_WNDPROC, (LONG_PTR)list_proc);   /* ANSI like GTA2 and lobbyui.c */
            SetTimer(m->hwnd, TIMER_ID, 200, NULL);
        }
    }
    return CallNextHookEx(g_hook, code, w, l);
}

void passui_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    g_hook = SetWindowsHookExW(WH_CALLWNDPROCRET, ret_hook, NULL, GetCurrentThreadId());
    if (!g_hook) gl_log("password: hook failed (%lu)", GetLastError());
}
