/* GTA2 Manager: "Send feedback" from the Improvements tab. A small window with a text box and a check box
 * "Send my log file along"; Send POSTs it to the developer's Discord channel (a webhook).
 *
 * The request is Discord's multipart/form-data: payload_json (the version and the player's text, UTF-8) and,
 * with the box ticked, files[0] = gta2-online.log (its last 2 MB at most; the log already holds the
 * settings with passwords masked, debuglog.c). It is sent on its own thread; the window says how it went.
 */
#include "gta2online.h"
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Discord webhook of the developer's feedback channel (anyone with the URL can post there: mentions are off) */
#define FEEDBACK_HOST L"discord.com"
#define FEEDBACK_URL L"/api/webhooks/1579507924353552496/w1m191_9daKq8r0MBdHNxOB6Kx5BCtYOJx1fv5Y2bZFww8_pV2r0Qjr06QGjGBloQso4?wait=true"
#define LOG_SEND_MAX (2u << 20)
#define TEXT_MAX 1800                     /* a Discord message holds 2000 characters, with our first line */
#define WM_FB_DONE (WM_APP + 41)

enum { ID_FB_INTRO = 0x7A60, ID_FB_TEXT, ID_FB_LOGS, ID_FB_STATUS, ID_FB_SEND };

static HWND g_dlg;                       /* one feedback window at a time */

/* ---------------------------------------------------------------- the request */

typedef struct { char *p; size_t n, cap; } Buf;

static BOOL put(Buf *b, const void *data, size_t n)
{
    if (b->n + n > b->cap) {
        size_t cap = (b->n + n) * 2 + 1024;
        char *nb = realloc(b->p, cap);
        if (!nb) return FALSE;
        b->p = nb; b->cap = cap;
    }
    memcpy(b->p + b->n, data, n);
    b->n += n;
    return TRUE;
}
static BOOL puts_(Buf *b, const char *s) { return put(b, s, strlen(s)); }

/* the last LOG_SEND_MAX bytes of gta2-online.log (it is open for writing in this process: share everything) */
static char *read_log(DWORD *len)
{
    char path[MAX_PATH];
    gl_log_dir_now(path, sizeof path);
    size_t n = strlen(path);
    snprintf(path + n, sizeof path - n, "\\gta2-online.log");
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(h, NULL), want = size, got = 0;
    char *buf = NULL;
    if (size != INVALID_FILE_SIZE && size) {
        if (want > LOG_SEND_MAX) { want = LOG_SEND_MAX; SetFilePointer(h, (LONG)(size - want), NULL, FILE_BEGIN); }
        buf = malloc(want);
        if (buf && !ReadFile(h, buf, want, &got, NULL)) got = 0;
    }
    CloseHandle(h);
    if (!got) { free(buf); return NULL; }
    *len = got;
    return buf;
}

typedef struct { char *message; BOOL logs; HWND dlg; } Job;

/* POST; returns the HTTP status (0: no answer) */
static DWORD post(const char *body, DWORD len, const char *boundary)
{
    DWORD status = 0, sl = sizeof status;
    HINTERNET s = WinHttpOpen(L"gta2-online-feedback", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!s) s = WinHttpOpen(L"gta2-online-feedback", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
    if (!s) return 0;
    WinHttpSetTimeouts(s, 15000, 15000, 30000, 30000);
    char t[4];                                   /* test: GTA2_TEST_FEEDBACK_FAIL=1 sends to a host that does not exist */
    BOOL fail = GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1' &&
                GetEnvironmentVariableA("GTA2_TEST_FEEDBACK_FAIL", t, sizeof t) && t[0] == '1';
    HINTERNET c = WinHttpConnect(s, fail ? L"feedback.invalid" : FEEDBACK_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0), r = NULL;
    if (c) r = WinHttpOpenRequest(c, L"POST", FEEDBACK_URL, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    WCHAR head[160];
    _snwprintf(head, 160, L"Content-Type: multipart/form-data; boundary=%hs\r\n", boundary);
    head[159] = 0;
    if (r && WinHttpSendRequest(r, head, (DWORD)-1, (LPVOID)body, len, len, 0) && WinHttpReceiveResponse(r, NULL))
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &sl, NULL);
    else gl_log("feedback: no answer from the server (error %lu)", GetLastError());
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return status;
}

static DWORD WINAPI send_thread(LPVOID arg)
{
    Job *job = arg;
    char boundary[48];
    snprintf(boundary, sizeof boundary, "----gta2online%08lx%08lx", GetTickCount(), GetCurrentThreadId());
    DWORD log_len = 0;
    char *log = job->logs ? read_log(&log_len) : NULL;
    Buf b = { 0 };
    char part[256];
    BOOL ok = TRUE;
    /* Discord: payload_json = the message (a first line with the version, then the player's text, as JSON),
     * files[0] = the log. No mentions: an "@everyone" in the text stays plain text. */
    snprintf(part, sizeof part, "--%s\r\nContent-Disposition: form-data; name=\"payload_json\"\r\n"
             "Content-Type: application/json\r\n\r\n", boundary);
    ok = puts_(&b, part) && puts_(&b, "{\"allowed_mentions\":{\"parse\":[]},\"content\":\"**Feedback** from gta2-online " GTA2_VERSION);
    ok = ok && puts_(&b, log ? " (log attached)" : job->logs ? " (log not found)" : "") && puts_(&b, "\\n");
    for (const unsigned char *p = (const unsigned char *)job->message; ok && *p; p++) {
        char esc[8];
        if (*p == '"' || *p == '\\') snprintf(esc, sizeof esc, "\\%c", *p);
        else if (*p == '\n') lstrcpyA(esc, "\\n");
        else if (*p == '\r' || *p == '\t') lstrcpyA(esc, *p == '\t' ? " " : "");
        else if (*p < 0x20) snprintf(esc, sizeof esc, "\\u%04x", *p);
        else { esc[0] = (char)*p; esc[1] = 0; }
        ok = puts_(&b, esc);
    }
    ok = ok && puts_(&b, "\"}\r\n");
    if (log) {
        snprintf(part, sizeof part, "--%s\r\nContent-Disposition: form-data; name=\"files[0]\"; filename=\"gta2-online.log\"\r\n"
                 "Content-Type: text/plain\r\n\r\n", boundary);
        ok = ok && puts_(&b, part) && put(&b, log, log_len) && puts_(&b, "\r\n");
    }
    snprintf(part, sizeof part, "--%s--\r\n", boundary);
    ok = ok && puts_(&b, part);
    DWORD status = ok ? post(b.p, (DWORD)b.n, boundary) : 0;
    gl_log("feedback: %lu characters, log %s (%lu bytes): HTTP %lu", (unsigned long)strlen(job->message),
           log ? "sent" : job->logs ? "not found" : "not sent", log_len, status);
    free(log);
    free(b.p);
    if (!PostMessageA(job->dlg, WM_FB_DONE, status, 0)) {}   /* the window may be gone: nothing to tell */
    free(job->message);
    free(job);
    return 0;
}

/* ---------------------------------------------------------------- the window */

static void set_status(HWND d, const char *s) { SetDlgItemTextA(d, ID_FB_STATUS, s); }

static void send_clicked(HWND d)
{
    HWND edit = GetDlgItem(d, ID_FB_TEXT);
    int wn = GetWindowTextLengthW(edit);
    WCHAR *w = calloc((size_t)wn + 1, sizeof *w);
    if (!w) return;
    GetWindowTextW(edit, w, wn + 1);
    BOOL empty = TRUE;
    for (WCHAR *p = w; *p; p++) if (*p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') { empty = FALSE; break; }
    if (empty) {
        free(w);
        set_status(d, "Write a message first.");
        SetFocus(edit);
        return;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    Job *job = calloc(1, sizeof *job);
    if (job) job->message = malloc(n > 0 ? (size_t)n : 1);
    if (!job || !job->message) { free(w); if (job) free(job); return; }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, job->message, n, NULL, NULL);
    free(w);
    job->logs = IsDlgButtonChecked(d, ID_FB_LOGS) == BST_CHECKED;
    job->dlg = d;
    EnableWindow(GetDlgItem(d, ID_FB_SEND), FALSE);
    set_status(d, "Sending...");
    HANDLE t = CreateThread(NULL, 0, send_thread, job, 0, NULL);
    if (t) CloseHandle(t);
    else {
        free(job->message); free(job);
        EnableWindow(GetDlgItem(d, ID_FB_SEND), TRUE);
        set_status(d, "Could not send your feedback. Please try again.");
    }
}

static void layout(HWND d)
{
    HFONT font = (HFONT)SendMessageA(d, WM_GETFONT, 0, 0);
    int line = 13;
    TEXTMETRICA tm;
    HDC dc = GetDC(d);
    HGDIOBJ old = SelectObject(dc, font ? (HGDIOBJ)font : GetStockObject(DEFAULT_GUI_FONT));
    if (GetTextMetricsA(dc, &tm)) line = tm.tmHeight + tm.tmExternalLeading;
    SelectObject(dc, old);
    ReleaseDC(d, dc);

    RECT c;
    GetClientRect(d, &c);
    int m = 10, w = c.right - 2 * m, btn_h = line + 10, btn_w = 80;
    int intro_h = 2 * line + 2, y = m;
    struct { const char *cls, *text; DWORD style, ex; int id, x, y, w, h; } ctl[] = {
        { "STATIC", "Tell us what you like, what went wrong or what you miss. Your message goes straight to the "
                    "developer, together with your version (" GTA2_VERSION ").",
          SS_LEFT | SS_NOPREFIX, 0, ID_FB_INTRO, m, y, w, intro_h },
        { "EDIT", "", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, WS_EX_CLIENTEDGE, ID_FB_TEXT,
          m, y + intro_h + 6, w, 0 },
        { "BUTTON", "Send my log file along (gta2-online.log: helps to find bugs, passwords are left out)",
          WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_FB_LOGS, m, 0, w, line + 4 },
        { "STATIC", "", SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, 0, ID_FB_STATUS, m, 0, w - 2 * btn_w - 2 * 8, btn_h },
        { "BUTTON", "Send", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, ID_FB_SEND, c.right - m - 2 * btn_w - 8, 0, btn_w, btn_h },
        { "BUTTON", "Close", WS_TABSTOP | BS_PUSHBUTTON, 0, IDCANCEL, c.right - m - btn_w, 0, btn_w, btn_h },
    };
    int bottom_y = c.bottom - m - btn_h;
    int check_y = bottom_y - 8 - (line + 4);
    ctl[1].h = check_y - 6 - ctl[1].y;
    ctl[2].y = check_y;
    ctl[3].y = ctl[4].y = ctl[5].y = bottom_y;
    for (size_t i = 0; i < sizeof ctl / sizeof *ctl; i++) {
        HWND h = CreateWindowExA(ctl[i].ex, ctl[i].cls, ctl[i].text, WS_CHILD | WS_VISIBLE | ctl[i].style,
                                 ctl[i].x, ctl[i].y, ctl[i].w, ctl[i].h, d, (HMENU)(INT_PTR)ctl[i].id, NULL, NULL);
        if (h && font) SendMessageA(h, WM_SETFONT, (WPARAM)font, FALSE);
    }
    SendDlgItemMessageA(d, ID_FB_TEXT, EM_LIMITTEXT, TEXT_MAX, 0);
    CheckDlgButton(d, ID_FB_LOGS, BST_CHECKED);
}

static INT_PTR CALLBACK fb_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_INITDIALOG:
        g_dlg = d;
        layout(d);
        SetFocus(GetDlgItem(d, ID_FB_TEXT));
        return FALSE;
    case WM_COMMAND:
        if (LOWORD(w) == ID_FB_SEND && HIWORD(w) == BN_CLICKED) { send_clicked(d); return TRUE; }
        if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
        return FALSE;
    case WM_FB_DONE:
        if (w >= 200 && w < 300) {
            set_status(d, "Sent. Thank you!");
            SetDlgItemTextA(d, ID_FB_TEXT, "");
            MessageBoxA(d, "Thank you! Your feedback was sent to the developer.", "Feedback sent", MB_OK | MB_ICONINFORMATION);
            EndDialog(d, 1);
        } else {
            char t[160];
            if (w) snprintf(t, sizeof t, "Not sent: the server answered with error %u. Please try again later.", (unsigned)w);
            else snprintf(t, sizeof t, "Not sent: no connection to the server. Check your internet connection and try again.");
            set_status(d, "Not sent. Your text is still here: try again.");
            EnableWindow(GetDlgItem(d, ID_FB_SEND), TRUE);
            MessageBoxA(d, t, "Feedback not sent", MB_OK | MB_ICONWARNING);
        }
        return TRUE;
    case WM_DESTROY:
        if (g_dlg == d) g_dlg = NULL;
        return FALSE;
    }
    return FALSE;
}

static WORD g_tmpl[96] __attribute__((aligned(4)));

static const DLGTEMPLATE *make_template(void)
{
    DLGTEMPLATE *t = (DLGTEMPLATE *)g_tmpl;
    memset(g_tmpl, 0, sizeof g_tmpl);
    t->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER | DS_3DLOOK;
    t->cdit = 0;
    t->cx = 280; t->cy = 170;
    WORD *p = (WORD *)(t + 1);
    *p++ = 0; *p++ = 0;                          /* no menu, default class */
    p += MultiByteToWideChar(CP_ACP, 0, "Send feedback", -1, (WCHAR *)p, 24);
    *p++ = 8;                                    /* font size, as GTA2 Manager's own pages */
    MultiByteToWideChar(CP_ACP, 0, "MS Sans Serif", -1, (WCHAR *)p, 32);
    return t;
}

/* opened from the Improvements tab (posted there, so the button click itself returns at once): modal */
void feedback_open(HWND owner)
{
    if (g_dlg && IsWindow(g_dlg)) return;
    HWND top = GetAncestor(owner, GA_ROOT);
    if (DialogBoxIndirectParamA(g_self, make_template(), top ? top : owner, fb_proc, 0) == -1)
        gl_log("feedback: window could not be made (%lu)", GetLastError());
}
