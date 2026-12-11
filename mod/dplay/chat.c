/* In-game chat for network games (gta2.exe 9.6f): T (or F10, GTA2's own chat key) opens a line at the bottom
 * left, Enter sends, Esc cancels; the line shows for every player with the sender's name for 10 seconds.
 * Controller: left stick click opens it with a quick message, d-pad / stick up and down pick another, A sends,
 * B cancels (a Steam Deck's on-screen keyboard types like a keyboard).
 *
 * GTA2 has a chat of its own (F10, Hud_ChatInput 0x4C8910..): its typed keys travel as key events inside the
 * lockstep input word, one per tick, and the text only shows while it is typed (Enter makes it vanish). Here the
 * text never touches the simulation:
 *  - the line goes as its own message (session.c M_GCHAT) to the host, which shows it and passes it on to the
 *    other clients, like any session message; nothing of it is in a frame, so it cannot desync;
 *  - while the line is open the keyboard belongs to the chat: inputgate.c gives every buffered keyboard event to
 *    chat_get_data first, which eats the typed keys (and their releases later) and first hands the game a release
 *    for every key it still thinks is held; pad.c gives the pad to chat_pad, and the control word of those ticks
 *    is 0 (chat_blocks_input). F10 never reaches the game in a network game, so GTA2's own chat stays shut;
 *  - drawing: the call of GTA2's DrawChatMessages in Hud::DrawGui (0x4CA504) goes to draw_hook, which calls it and
 *    then draws the lines with the game's own font (DrawText 0x4C7280, the chat font 0x672F38). */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define VA_NETGAME        0x673E2C     /* BOOL bStartNetworkGame */
#define VA_GAME           0x5EB4FC     /* Game* (0 outside a game) */
#define VA_CHATDRAW_CALL  0x4CA504     /* Hud::DrawGui: call Hud_ChatInput::DrawChatMessages (ecx = Hud + 0x2A25) */
#define VA_CHATDRAW       0x4C8910
#define VA_DRAWTEXT       0x4C7280     /* void __stdcall DrawText(str, Fix16 x, Fix16 y, u16 font, const s32 &pal_type, u16 pal, s32 alpha, u8 flag) */
#define VA_TEXTWIDTH      0x4CB0C0     /* s32 __stdcall GetMaxTextWidth(str, u16 font) */
#define VA_LINESPACING    0x4539B0     /* s32 __stdcall GetLineSpacing(u16 font) */
#define VA_CHAT_FONT      0x672F38     /* u16: the font GTA2's chat uses */

#define DIK_ESCAPE   0x01
#define DIK_BACK     0x0E
#define DIK_T        0x14
#define DIK_RETURN   0x1C
#define DIK_LCONTROL 0x1D
#define DIK_LSHIFT   0x2A
#define DIK_RSHIFT   0x36
#define DIK_CAPITAL  0x3A
#define DIK_F10      0x44
#define DIK_NUMENTER 0x9C
#define DIK_RCONTROL 0x9D
#define DIK_RMENU    0xB8
#define DIK_UP       0xC8
#define DIK_DOWN     0xD0

#define XB_UP     0x1
#define XB_DOWN   0x2
#define XB_LTHUMB 0x40
#define XB_A      0x1000
#define XB_B      0x2000

#define MAXLEN   80
#define NLINES   5
#define SHOW_MS  10000

typedef void (__stdcall *DrawText_t)(const WCHAR *, LONG, LONG, WORD, const LONG *, WORD, LONG, BYTE);
typedef LONG (__stdcall *TextWidth_t)(const WCHAR *, WORD);
typedef LONG (__stdcall *LineSpacing_t)(WORD);
typedef void (__fastcall *ThisNoArgs)(void *, void *);
typedef struct { DWORD ofs, data, time, seq; } DIOD;     /* DIDEVICEOBJECTDATA without the DI8 uAppData */

static const WCHAR *const g_quick[] = {
    L"Nice one!", L"Follow me", L"Wait for me", L"Let's go!", L"Watch out, cops!",
    L"Need a car", L"Ha ha!", L"Sorry!", L"Truce?", L"GG"
};
#define NQUICK ((int)(sizeof g_quick / sizeof g_quick[0]))

static BOOL g_on, g_test;
static CRITICAL_SECTION g_lock;
static struct { WCHAR name[24], text[MAXLEN + 1]; DWORD at; } g_line[NLINES];   /* oldest first */
static int g_nline;

/* game thread only */
static BOOL g_typing, g_by_pad;
static WCHAR g_buf[MAXLEN + 1];
static int g_len, g_quick_at;
static BYTE g_game_down[256];          /* keys whose press reached the game and whose release did not yet */
static BYTE g_eaten[256];              /* keys whose press the chat ate: their release is eaten too */
static BOOL g_shift, g_caps, g_ctrl, g_altgr;
static WORD g_pad_prev;
static BOOL g_pad_mute;                /* after the pad closed the chat: no pad input until all buttons are up */
static SHORT g_pad_ly_prev;
static volatile DWORD g_input_at;      /* last game input tick (chat_blocks_input) */

/* ---------------------------------------------------------------- lines */

static void clean(WCHAR *dst, const WCHAR *src, int cap)
{
    int n = 0;
    for (; src && *src && n < cap - 1; src++)
        if (*src >= 0x20 && *src != 0x7F) dst[n++] = *src;
    dst[n] = 0;
}

/* session.c: a line arrived (or was sent here) */
void chat_show(const WCHAR *name, const WCHAR *text)
{
    if (!g_on || !text || !text[0]) return;
    EnterCriticalSection(&g_lock);
    if (g_nline == NLINES) { memmove(&g_line[0], &g_line[1], sizeof g_line[0] * (NLINES - 1)); g_nline--; }
    clean(g_line[g_nline].name, name ? (name[0] ? name : L"?") : L"", 24);   /* NULL: a notice without a name */
    clean(g_line[g_nline].text, text, MAXLEN + 1);
    g_line[g_nline].at = GetTickCount();
    g_nline++;
    LeaveCriticalSection(&g_lock);
    if (g_test) gl_log("chat: %ls: %ls", name ? name : L"(notice)", text);
    else gl_log("chat: a line from %ls", name ? name : L"?");
}

/* a line without a sender ("Late joined the game"), shown like a chat line on this machine only */
void chat_notice(const WCHAR *text)
{
    chat_show(NULL, text);
}

/* ---------------------------------------------------------------- typing */

static BOOL in_net_game(void)
{
    return *(volatile BOOL *)VA_NETGAME && *(void *volatile *)VA_GAME && GetTickCount() - g_input_at < 500;
}

static void open_chat(BOOL by_pad)
{
    g_typing = TRUE; g_by_pad = by_pad;
    g_quick_at = 0;
    if (by_pad) { lstrcpynW(g_buf, g_quick[0], MAXLEN + 1); g_len = (int)wcslen(g_buf); }
    else { g_buf[0] = 0; g_len = 0; }
    g_shift = g_ctrl = g_altgr = FALSE;
}

static void close_chat(BOOL send)
{
    if (send && g_len) {
        WCHAR t[MAXLEN + 1];
        clean(t, g_buf, MAXLEN + 1);
        int a = 0, b = (int)wcslen(t);
        while (t[a] == ' ') a++;
        while (b > a && t[b - 1] == ' ') b--;
        t[b] = 0;
        if (t[a]) ses_game_chat(t + a);
    }
    g_typing = FALSE;
    g_buf[0] = 0; g_len = 0;
}

static void quick_step(int d)
{
    g_quick_at = (g_quick_at + d + NQUICK) % NQUICK;
    lstrcpynW(g_buf, g_quick[g_quick_at], MAXLEN + 1);
    g_len = (int)wcslen(g_buf);
}

static void type_char(DWORD dik)
{
    BYTE ks[256];
    memset(ks, 0, sizeof ks);
    if (g_shift) ks[VK_SHIFT] = 0x80;
    if (g_caps) ks[VK_CAPITAL] = 0x01;
    if (g_altgr) { ks[VK_CONTROL] = 0x80; ks[VK_MENU] = 0x80; }
    else if (g_ctrl) return;                                   /* Ctrl+key: no text */
    HKL hkl = GetKeyboardLayout(0);
    UINT sc = dik & 0x7F;
    if (dik & 0x80) sc |= 0xE000;
    UINT vk = MapVirtualKeyExW(sc, 3 /* MAPVK_VSC_TO_VK_EX */, hkl);
    if (!vk) return;
    WCHAR out[4];
    int n = ToUnicodeEx(vk, sc, ks, out, 4, 4 /* keep the keyboard state (dead keys) */, hkl);
    for (int i = 0; i < n && g_len < MAXLEN; i++)
        if (out[i] >= 0x20 && out[i] != 0x7F) { g_buf[g_len++] = out[i]; g_buf[g_len] = 0; }
}

/* a key event while typing (always eaten) */
static void typing_key(DWORD dik, BOOL down)
{
    switch (dik) {
    case DIK_LSHIFT: case DIK_RSHIFT: g_shift = down; return;
    case DIK_LCONTROL: case DIK_RCONTROL: g_ctrl = down; return;
    case DIK_RMENU: g_altgr = down; return;
    }
    if (!down) return;
    switch (dik) {
    case DIK_ESCAPE: close_chat(FALSE); return;
    case DIK_RETURN: case DIK_NUMENTER: close_chat(TRUE); return;
    case DIK_BACK: if (g_len) g_buf[--g_len] = 0; g_by_pad = FALSE; return;
    case DIK_CAPITAL: g_caps = !g_caps; return;
    case DIK_UP: quick_step(-1); return;
    case DIK_DOWN: quick_step(1); return;
    }
    if (g_by_pad) { g_by_pad = FALSE; g_buf[0] = 0; g_len = 0; }   /* typing replaces the quick message */
    type_char(dik);
}

/* TRUE: the chat eats this event */
static BOOL filter_event(DWORD dik, BOOL down)
{
    dik &= 0xFF;
    if (g_typing) {
        if (down) g_eaten[dik] = 1;
        else g_eaten[dik] = 0;
        typing_key(dik, down);
        return TRUE;
    }
    if (!down && g_eaten[dik]) { g_eaten[dik] = 0; return TRUE; }
    if (down && (dik == DIK_T || dik == DIK_F10) && in_net_game()) {
        g_eaten[dik] = 1;
        open_chat(FALSE);
        return TRUE;
    }
    if (down && dik == DIK_F10 && *(volatile BOOL *)VA_NETGAME) { g_eaten[dik] = 1; return TRUE; }   /* GTA2's own chat stays shut */
    g_game_down[dik] = down ? 1 : 0;
    scoreboard_key(dik, down);
    return FALSE;
}

/* inputgate.c: GetDeviceData of a keyboard (not blocked). The game reads one event at a time; eaten events are
 * skipped by reading again. Peeks and flushes go through untouched. */
HRESULT chat_get_data(HRESULT (WINAPI *real)(void *, DWORD, void *, DWORD *, DWORD), void *self, DWORD cb, void *data,
                      DWORD *count, DWORD flags)
{
    if (!g_on || !data || !count || flags || cb < 16 || !*count) return real(self, cb, data, count, flags);
    DWORD cap = *count;
    if (g_typing)   /* first the releases of the keys the game still thinks are held */
        for (int k = 0; k < 256; k++)
            if (g_game_down[k]) {
                g_game_down[k] = 0;
                memset(data, 0, cb);
                DIOD *e = data;
                e->ofs = (DWORD)k; e->data = 0; e->time = GetTickCount();
                *count = 1;
                return 0;
            }
    for (int tries = 0; tries < 64; tries++) {
        *count = cap;
        HRESULT r = real(self, cb, data, count, flags);
        if (FAILED(r) || !*count) return r;
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; i++) {
            DIOD *e = (DIOD *)((BYTE *)data + i * cb);
            if (filter_event(e->ofs, (e->data & 0x80) != 0)) continue;
            if (kept != i) memmove((BYTE *)data + kept * cb, e, cb);
            kept++;
        }
        *count = kept;
        if (kept || r != 0) return r;   /* DI_BUFFEROVERFLOW etc.: as it came */
    }
    return 0;
}

/* pad.c: the pad's buttons of this tick. TRUE: the chat uses the pad now (no control bits from it). */
BOOL chat_pad(WORD b, SHORT ly)
{
    scoreboard_pad(b);
    if (!g_on) return FALSE;
    WORD pressed = b & ~g_pad_prev;
    BOOL up = ly > 16000 && g_pad_ly_prev <= 16000, dn = ly < -16000 && g_pad_ly_prev >= -16000;
    g_pad_prev = b; g_pad_ly_prev = ly;
    if (g_typing) {
        if (pressed & XB_A) { close_chat(TRUE); g_pad_mute = TRUE; }
        else if (pressed & XB_B) { close_chat(FALSE); g_pad_mute = TRUE; }
        else if ((pressed & XB_UP) || up) quick_step(-1);
        else if ((pressed & XB_DOWN) || dn) quick_step(1);
        return TRUE;
    }
    if (g_pad_mute) {
        if (b) return TRUE;
        g_pad_mute = FALSE;
    }
    if ((pressed & XB_LTHUMB) && in_net_game()) { open_chat(TRUE); return TRUE; }
    return FALSE;
}

/* pad.c, every game input read: TRUE while the control word must be 0 */
BOOL chat_blocks_input(void)
{
    g_input_at = GetTickCount();
    return g_on && g_typing;
}

/* ---------------------------------------------------------------- drawing */

static void draw_line(const WCHAR *s, LONG y, WORD font, WORD pal)
{
    LONG w = ((TextWidth_t)VA_TEXTWIDTH)(s, font);
    LONG x = w > 630 ? 635 - w : 5;   /* a long line: its end stays in view */
    LONG type = 8;                    /* font remap palettes */
    widehud_text((DWORD)(ULONG_PTR)s, x << 14, y << 14, font, (DWORD)(ULONG_PTR)&type, pal, 0, 0);   /* placed like the HUD on wide screens */
}

static void __fastcall draw_hook(void *chat, void *edx)
{
    ((ThisNoArgs)VA_CHATDRAW)(chat, edx);
    if (!*(volatile BOOL *)VA_NETGAME) { g_nline = 0; return; }
    if (g_typing && GetTickCount() - g_input_at > 1000) close_chat(FALSE);   /* left the game while typing */
    WORD font = *(volatile WORD *)VA_CHAT_FONT;
    LONG sp = ((LineSpacing_t)VA_LINESPACING)(font);
    if (sp <= 0 || sp > 60) sp = 16;
    LONG y = 480 - sp - 4;
    WCHAR s[160];
    if (g_typing) {
        BOOL blink = (GetTickCount() / 400) & 1;
        swprintf(s, 160, L"Say: %ls%ls", g_buf, blink ? L"_" : L" ");
        draw_line(s, y, font, 4);
        y -= sp;
        if (g_by_pad) { draw_line(L"Up/Down: other message   A: send   B: cancel", y, font, 2); y -= sp; }
    }
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_lock);
    while (g_nline && now - g_line[0].at > SHOW_MS) { memmove(&g_line[0], &g_line[1], sizeof g_line[0] * (NLINES - 1)); g_nline--; }
    for (int i = g_nline - 1; i >= 0; i--) {
        if (g_line[i].name[0]) swprintf(s, 160, L"%ls: %ls", g_line[i].name, g_line[i].text);
        else swprintf(s, 160, L"%ls", g_line[i].text);   /* a notice: player joined / left */
        draw_line(s, y, font, g_line[i].name[0] ? 5 : 2);
        y -= sp;
    }
    LeaveCriticalSection(&g_lock);
    scoreboard_draw();
}

/* ---------------------------------------------------------------- init */

void chat_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_CHAT", v, sizeof v) && v[0] == '0') { gl_log("chat: off (GTA2_CHAT=0)"); return; }
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    BYTE *at = (BYTE *)VA_CHATDRAW_CALL;
    if (at[0] != 0xE8 || *(DWORD *)(at + 1) + VA_CHATDRAW_CALL + 5 != VA_CHATDRAW) { gl_log("chat: unknown gta2.exe, off"); return; }
    InitializeCriticalSection(&g_lock);
    DWORD rel = (DWORD)(ULONG_PTR)draw_hook - (VA_CHATDRAW_CALL + 5), old;
    VirtualProtect(at + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD *)(at + 1) = rel;
    VirtualProtect(at + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    g_on = TRUE;
    gl_log("chat: on (T / F10 / left stick click in network games)");
}
