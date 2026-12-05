/* Game passwords (optional, LAN and Steam).
 *
 * GTA2's own "Network GTA2" dialog has no password field, so this layer asks for one itself:
 *   - host: a small window after Create asks for a password; empty = open game, as before;
 *   - game list: a game with a password shows "[locked]" before its name;
 *   - joiner: Join on such a game asks for the password (again after a wrong one).
 * The password never goes over the network. The host sends a fresh random challenge for each join attempt
 * and the joiner answers with HMAC-SHA256(password, challenge + game id); a challenge is used only once.
 *
 * Test mode (GTA2_TEST=1) shows no window: GTA2_TEST_PASSWORD is the host's password and the joiner's answer.
 */
#include "gta2online.h"
#include <bcrypt.h>
#include <string.h>
#include <stdio.h>

enum { ID_TEXT = 0x7A60, ID_EDIT };

static BOOL test_mode(void)
{
    char v[4];
    return GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
}

/* ---------------------------------------------------------------- prompt window */

typedef struct { const WCHAR *text, *ok; WCHAR *out; int cap; } Prompt;

static INT_PTR CALLBACK prompt_proc(HWND d, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_INITDIALOG: {
        Prompt *p = (Prompt *)l;
        SetWindowLongPtrW(d, DWLP_USER, (LONG_PTR)p);
        HFONT font = (HFONT)SendMessageW(d, WM_GETFONT, 0, 0);
        RECT u = { 0, 0, 4, 8 };                       /* dialog units -> pixels */
        MapDialogRect(d, &u);
#define DX(x) ((x) * u.right / 4)
#define DY(y) ((y) * u.bottom / 8)
        HWND h[4];
        h[0] = CreateWindowExW(0, L"STATIC", p->text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                               DX(7), DY(7), DX(186), DY(18), d, (HMENU)ID_TEXT, NULL, NULL);
        h[1] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                               DX(7), DY(28), DX(186), DY(12), d, (HMENU)ID_EDIT, NULL, NULL);
        h[2] = CreateWindowExW(0, L"BUTTON", p->ok, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                               DX(89), DY(46), DX(50), DY(14), d, (HMENU)IDOK, NULL, NULL);
        h[3] = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                               DX(143), DY(46), DX(50), DY(14), d, (HMENU)IDCANCEL, NULL, NULL);
#undef DX
#undef DY
        for (int i = 0; i < 4; i++) if (h[i]) SendMessageW(h[i], WM_SETFONT, (WPARAM)font, FALSE);
        SendMessageW(h[1], EM_SETLIMITTEXT, (WPARAM)(p->cap - 1), 0);
        HWND owner = GetWindow(d, GW_OWNER);         /* centered on GTA2's dialog */
        RECT o, r;
        if (owner && GetWindowRect(owner, &o) && GetWindowRect(d, &r))
            SetWindowPos(d, NULL, (o.left + o.right - (r.right - r.left)) / 2, (o.top + o.bottom - (r.bottom - r.top)) / 2,
                         0, 0, SWP_NOSIZE | SWP_NOZORDER);
        SetFocus(h[1]);
        return FALSE;                                  /* focus set here */
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) {
            Prompt *p = (Prompt *)GetWindowLongPtrW(d, DWLP_USER);
            if (LOWORD(w) == IDOK) GetDlgItemTextW(d, ID_EDIT, p->out, p->cap);
            SetDlgItemTextW(d, ID_EDIT, L"");          /* no copy left in the edit control */
            EndDialog(d, LOWORD(w));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* TRUE = OK pressed (out holds the text, may be empty), FALSE = Cancel or closed */
static BOOL prompt(const WCHAR *title, const WCHAR *text, const WCHAR *ok, WCHAR *out, int cap)
{
    static WORD tmpl[128] __attribute__((aligned(4)));
    memset(tmpl, 0, sizeof tmpl);
    DLGTEMPLATE *t = (DLGTEMPLATE *)tmpl;
    t->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_3DLOOK;
    t->cdit = 0;                                       /* controls are made in WM_INITDIALOG */
    t->cx = 200; t->cy = 67;
    WORD *p = (WORD *)(t + 1);
    *p++ = 0; *p++ = 0;                                /* no menu, default class */
    lstrcpynW((WCHAR *)p, title, 48); p += wcslen((WCHAR *)p) + 1;
    *p++ = 8;
    lstrcpyW((WCHAR *)p, L"MS Sans Serif");
    out[0] = 0;
    Prompt pr = { text, ok, out, cap };
    HWND owner = GetActiveWindow();                    /* GTA2's "Network GTA2" dialog on this thread */
    INT_PTR r = DialogBoxIndirectParamW(g_self, t, owner, prompt_proc, (LPARAM)&pr);
    if (r == -1) gl_log("password: window could not be shown (%lu)", GetLastError());
    return r == IDOK;
}

static BOOL test_password(WCHAR *out, int cap)
{
    out[0] = 0;
    return GetEnvironmentVariableW(L"GTA2_TEST_PASSWORD", out, cap) > 0 && out[0];
}

void pass_ask_host(WCHAR *out, int cap)
{
    if (test_mode()) { test_password(out, cap); return; }
    if (!prompt(L"Game password", L"Password for this game (optional).\nLeave it empty for an open game.", L"Host", out, cap))
        out[0] = 0;                                    /* Cancel: open game */
}

BOOL pass_ask_join(const WCHAR *game, BOOL wrong, WCHAR *out, int cap)
{
    if (test_mode()) return !wrong && test_password(out, cap);
    WCHAR text[160];
    _snwprintf(text, 160, wrong ? L"Wrong password. Try again for \"%ls\":" : L"\"%ls\" needs a password:", game);
    text[159] = 0;
    return prompt(L"Game password", text, L"Join", out, cap) && out[0];
}

/* ---------------------------------------------------------------- crypto (Windows CNG) */

void pass_random(BYTE *out, DWORD n)
{
    if (BCryptGenRandom(NULL, out, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        for (DWORD i = 0; i < n; i++) out[i] = (BYTE)(rand() ^ (GetTickCount() >> (i & 7)));   /* never expected */
        gl_log("password: system random failed");
    }
}

/* HMAC-SHA256 with the password (UTF-16) as key over challenge + game instance id */
BOOL pass_proof(const WCHAR *pass, const BYTE challenge[PASS_CHALLENGE], const GUID *inst, BYTE out[PASS_PROOF])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    BOOL ok = FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0 &&
        BCryptCreateHash(alg, &h, NULL, 0, (PUCHAR)pass, (ULONG)(wcslen(pass) * sizeof(WCHAR)), 0) == 0 &&
        BCryptHashData(h, (PUCHAR)challenge, PASS_CHALLENGE, 0) == 0 &&
        BCryptHashData(h, (PUCHAR)inst, sizeof *inst, 0) == 0 &&
        BCryptFinishHash(h, out, PASS_PROOF, 0) == 0) ok = TRUE;
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) gl_log("password: HMAC-SHA256 failed");
    return ok;
}

/* compare without stopping at the first difference */
BOOL pass_equal(const BYTE *a, const BYTE *b, DWORD n)
{
    BYTE d = 0;
    for (DWORD i = 0; i < n; i++) d |= a[i] ^ b[i];
    return d == 0;
}
