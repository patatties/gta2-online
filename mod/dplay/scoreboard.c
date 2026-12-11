/* Scoreboard in network games (gta2.exe 9.6f): while Tab (or the pad's Back) is held, a dark panel in the middle of
 * the screen lists every player in the game: name in the player's own HUD colour, the game's score (frags; money in
 * a points game; time "it" in a tag game), frags, deaths and ping. The own row is marked, dead players and the one
 * who is "it" get a note. Idea from the reG2 project's scoreboard; this is our own code.
 *
 * Only reads: the scores are GTA2's own game state (identical on every machine in lockstep), the ping comes from
 * session.c (beside the lockstep). Nothing here changes the simulation, and Tab still reaches the game (it is
 * GTA2's Special 1 key by default).
 *  - GameSession 0x5EC070: game type +0x43B (1 frags, 2 points, 3 tag), FragsByVictim +0x448 (s16[6][6], killer
 *    row, victim column; every player death passes UpdateFrags 0x4C5CD0, a death without a killing player as a
 *    suicide), frags +0x490 (s16[6]), points +0x49C (s32[6]).
 *  - TagGame 0x665704: the player who is "it" +0, seconds "it" per player +4 (s32[6]), quit flags +0x20.
 *  - Game 0x5EB4FC: players +0x04 (Player*[6]), local player +0x38. Player: index +0x2E, in use +0x8E, wasted +0x28,
 *    HUD colour +0x78C / +0x790 (as the names above the peds use them, 0x4C796B), name +0x83C.
 *  - Drawn after the chat lines (chat.c's DrawChatMessages hook, inside Hud::DrawGui) with the game's text
 *    (0x4CC100, screen pixels) at the HUD's scale; the panel is one alpha-blended quad on d3ddll's Direct3D device (states put back).
 * Test: GTA2_TEST=1 + GTA2_TEST_SCOREBOARD=1 shows it all the time (screenshots; a test window has no real Tab). */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define VA_NETGAME      0x673E2C
#define VA_GAME         0x5EB4FC
#define VA_SESSION      0x5EC070
#define VA_TAGGAME      0x665704
#define VA_VIEW_CAMERA  0x5E3CC4
#define CAM_W           0x68
#define CAM_H           0x6C
#define VA_DRAW_TEXT    0x4CC100   /* stdcall (str, x, y, font, scale, &pal_type, pal, alpha, flag): screen pixels, Fix16 */
#define VA_TEXTWIDTH    0x4CB0C0   /* stdcall (str, font) -> width in 640x480 units */
#define VA_CHAT_FONT    0x672F38   /* u16: the chat's font (has lower case) */
#define VA_NAME_FONT    0x672F14   /* u16: the font of the names above the peds */

#define SES_TYPE        0x43B
#define SES_FRAGS_BY    0x448
#define SES_FRAGS       0x490
#define SES_POINTS      0x49C
#define GAME_PLAYERS    0x04
#define GAME_LOCAL_PL   0x38
#define PL_WASTED       0x28
#define PL_INDEX        0x2E
#define PL_IN_USE       0x8E
#define PL_HUD_TYPE     0x78C
#define PL_HUD_PAL      0x790
#define PL_NAME         0x83C

#define ONE             (1 << 14)
#define MAXP            6

typedef void (__stdcall *DrawText_t)(const WCHAR *, LONG, LONG, DWORD, LONG, const LONG *, DWORD, LONG, DWORD);
typedef LONG (__stdcall *TextWidth_t)(const WCHAR *, DWORD);
typedef struct { float x, y, z, w; DWORD diff, spec; float u, v; } Vert;

static BOOL g_on, g_test, g_test_show;
static volatile BOOL g_key, g_pad;     /* Tab held (keyboard events), Back held (pad) */
static BOOL g_logged;

/* layout, in 640x480 units around the screen's centre */
#define LEFT   70
#define RIGHT  570
#define TOP    90
#define ROW    18

static LONG g_s;                       /* Fix16 screen pixels per layout unit */
static LONG g_cx, g_cw, g_ch;          /* screen centre x, size (pixels) */

static LONG sx(int x) { return (LONG)(g_cx * (long long)ONE + (long long)(x - 320) * g_s); }   /* Fix16 screen x */
static LONG sy(int y) { return (LONG)((long long)y * g_s); }

static void text(const WCHAR *s, int x, int y, DWORD font, LONG type, DWORD pal)
{
    ((DrawText_t)VA_DRAW_TEXT)(s, sx(x), sy(y), font, g_s, &type, pal, 0, 0);
}

static int width(const WCHAR *s, DWORD font)
{
    LONG w = ((TextWidth_t)VA_TEXTWIDTH)(s, font);
    return w < 0 || w > 2000 ? 0 : (int)w;
}

static void rtext(const WCHAR *s, int right, int y, DWORD font, LONG type, DWORD pal) { text(s, right - width(s, font), y, font, type, pal); }

/* d3ddll's Direct3D device (as explo.c finds it: the globals pointer in the code of gbh_DrawQuad) */
#define D3D_RVA_DRAWPRIM 0x31A4
#define D3D_GLOB_DEVICE  0x28
#define VT(obj, i) ((*(void ***)(obj))[i])
typedef HRESULT (__stdcall *F1)(void *);
typedef HRESULT (__stdcall *F3)(void *, DWORD, DWORD);
typedef HRESULT (__stdcall *F4)(void *, DWORD, DWORD, DWORD);
typedef HRESULT (__stdcall *GetRS_t)(void *, DWORD, DWORD *);
typedef HRESULT (__stdcall *GetTSS_t)(void *, DWORD, DWORD, DWORD *);
typedef HRESULT (__stdcall *GetTex_t)(void *, DWORD, void **);
typedef HRESULT (__stdcall *FDraw)(void *, DWORD, DWORD, void *, DWORD, DWORD);
enum { DEV_GETRS = 21, DEV_SETRS = 22, DEV_DRAWPRIM = 28, DEV_GETTEX = 37, DEV_SETTEX = 38, DEV_GETTSS = 39, DEV_SETTSS = 40 };

static void **g_glob_ptr;
static BOOL g_d3d_bad;

static void *device(void)
{
    if (g_d3d_bad) return NULL;
    if (!g_glob_ptr) {
        BYTE *m = (BYTE *)GetModuleHandleA("d3ddll.dll");
        static const BYTE tail[7] = { 0x68, 0xC4, 0x01, 0x00, 0x00, 0x6A, 0x06 };
        if (!m || m[D3D_RVA_DRAWPRIM] != 0xA1 || memcmp(m + D3D_RVA_DRAWPRIM + 0x0D, tail, sizeof tail)) {
            g_d3d_bad = TRUE;
            gl_log("scoreboard: unknown d3ddll.dll, no panel behind the scores");
            return NULL;
        }
        g_glob_ptr = *(void ***)(m + D3D_RVA_DRAWPRIM + 1);
    }
    BYTE *g = *(BYTE **)g_glob_ptr;
    return g ? *(void **)(g + D3D_GLOB_DEVICE) : NULL;
}

/* a translucent rectangle (colour 0xAARRGGBB) in layout units; the device's states are put back afterwards, so
 * d3ddll's own state caching stays right */
static void panel(int l, int t, int r, int b, DWORD colour)
{
    static const DWORD rs[] = { 7, 14, 15, 19, 20, 22, 27, 28, 29, 41 };   /* Z, ZWRITE, ALPHATEST, blend, CULL, ALPHABLEND, FOG, SPECULAR, COLORKEY */
    static const DWORD tss[] = { 1, 2, 3, 4, 5, 6 };                        /* COLOROP..ALPHAARG2 */
    DWORD srs[10], stss[6];
    void *dev = device(), *stex = NULL;
    if (!dev) return;
    for (int i = 0; i < 10; i++) { srs[i] = 0; ((GetRS_t)VT(dev, DEV_GETRS))(dev, rs[i], &srs[i]); }
    for (int i = 0; i < 6; i++) { stss[i] = 0; ((GetTSS_t)VT(dev, DEV_GETTSS))(dev, 0, tss[i], &stss[i]); }
    ((GetTex_t)VT(dev, DEV_GETTEX))(dev, 0, &stex);
    F3 set = (F3)VT(dev, DEV_SETRS);
    F4 st = (F4)VT(dev, DEV_SETTSS);
    set(dev, 7, 0); set(dev, 14, 0); set(dev, 15, 0); set(dev, 22, 1); set(dev, 28, 0); set(dev, 29, 0); set(dev, 41, 0);
    set(dev, 27, 1); set(dev, 19, 5 /* SRCALPHA */); set(dev, 20, 6 /* INVSRCALPHA */);
    st(dev, 0, 1, 2 /* SELECTARG1 */); st(dev, 0, 2, 0 /* DIFFUSE */); st(dev, 0, 3, 0);
    st(dev, 0, 4, 2); st(dev, 0, 5, 0); st(dev, 0, 6, 0);
    ((F3)VT(dev, DEV_SETTEX))(dev, 0, 0);
    Vert v[4];
    memset(v, 0, sizeof v);
    float x0 = (float)sx(l) / ONE, x1 = (float)sx(r) / ONE, y0 = (float)sy(t) / ONE, y1 = (float)sy(b) / ONE;
    v[0].x = v[3].x = x0; v[1].x = v[2].x = x1;
    v[0].y = v[1].y = y0; v[2].y = v[3].y = y1;
    for (int i = 0; i < 4; i++) { v[i].w = 1.0f; v[i].diff = colour; }
    ((FDraw)VT(dev, DEV_DRAWPRIM))(dev, 6 /* TRIANGLEFAN */, 0x1C4, v, 4, 8);
    for (int i = 0; i < 10; i++) set(dev, rs[i], srs[i]);
    for (int i = 0; i < 6; i++) st(dev, 0, tss[i], stss[i]);
    ((F3)VT(dev, DEV_SETTEX))(dev, 0, (DWORD)(ULONG_PTR)stex);
    if (stex) ((F1)VT(stex, 2))(stex);
}

typedef struct { int idx, score, frags, deaths, ping; BOOL you, dead, it; LONG type; DWORD pal; WCHAR name[17]; } Row;

static void clock_text(WCHAR *out, int n, int secs) { swprintf(out, n, L"%d:%02d", secs / 60, secs % 60); }

static void draw(void)
{
    BYTE *game = *(BYTE *volatile *)VA_GAME, *ses = (BYTE *)VA_SESSION, *tag = (BYTE *)VA_TAGGAME;
    BYTE *cam = *(BYTE **)VA_VIEW_CAMERA;
    if (!game || !cam) return;
    g_cw = *(int *)(cam + CAM_W); g_ch = *(int *)(cam + CAM_H);
    if (g_cw < 320 || g_ch < 200) return;
    LONG s1 = (LONG)((long long)g_cw * ONE / 640), s2 = (LONG)((long long)g_ch * ONE / 480);
    g_s = s1 < s2 ? s1 : s2;           /* the HUD's scale: height / 480 on wide screens */
    g_cx = g_cw / 2;
    int type = ses[SES_TYPE];
    BYTE *local = *(BYTE **)(game + GAME_LOCAL_PL);
    BYTE *it = *(BYTE **)tag;
    Row rows[MAXP];
    int n = 0;
    for (int i = 0; i < MAXP; i++) {
        BYTE *p = ((BYTE **)(game + GAME_PLAYERS))[i];
        if (!p || !p[PL_IN_USE]) continue;
        int k = p[PL_INDEX];
        if (k < 0 || k >= MAXP) continue;
        Row *r = &rows[n++];
        memset(r, 0, sizeof *r);
        r->idx = k;
        r->frags = *(SHORT *)(ses + SES_FRAGS + k * 2);
        for (int j = 0; j < MAXP; j++) r->deaths += *(SHORT *)(ses + SES_FRAGS_BY + j * 12 + k * 2);
        r->score = type == 2 ? *(LONG *)(ses + SES_POINTS + k * 4) : type == 3 ? *(LONG *)(tag + 4 + k * 4) : r->frags;
        r->ping = ses_ping_of_index(k);
        r->you = p == local;
        r->dead = p[PL_WASTED] != 0;
        r->it = type == 3 && p == it;
        r->type = *(LONG *)(p + PL_HUD_TYPE) == 7 ? 8 : 2;          /* as GTA2 colours the name above the ped */
        r->pal = (DWORD)(WORD)(*(WORD *)(p + PL_HUD_PAL) - 1);
        memcpy(r->name, p + PL_NAME, 16 * sizeof(WCHAR));
        r->name[16] = 0;
        if (!r->name[0]) swprintf(r->name, 17, L"Player %d", k + 1);
    }
    if (!n) return;
    for (int a = 1; a < n; a++)                                       /* best score first, then fewer deaths */
        for (int b = a; b > 0 && (rows[b].score > rows[b - 1].score
                                  || (rows[b].score == rows[b - 1].score && rows[b].deaths < rows[b - 1].deaths)); b--) {
            Row t = rows[b]; rows[b] = rows[b - 1]; rows[b - 1] = t;
        }
    DWORD font = *(volatile WORD *)VA_CHAT_FONT, nfont = *(volatile WORD *)VA_NAME_FONT;
    if (!nfont) nfont = font;
    int head = TOP + 30, first = head + ROW + 2, bottom = first + n * ROW + 8;
    panel(LEFT, TOP, RIGHT, bottom, 0xB0000000);
    const WCHAR *title = type == 2 ? L"Points game" : type == 3 ? L"Tag game" : L"Frag game";
    text(title, 320 - width(title, font) / 2, TOP + 6, font, 8, 4);
    /* columns, right edges */
    const int gap = 18, c_ping = RIGHT - 12, c_deaths = c_ping - width(L"Ping", font) - gap, c_frags = c_deaths - width(L"Deaths", font) - gap,
              c_score = c_frags - width(L"Frags", font) - gap;   /* right edges, from the headings' widths */
    BOOL extra = type == 2 || type == 3;                              /* money / time "it" before frags */
    text(L"Player", LEFT + 12, head, font, 8, 4);
    if (extra) rtext(type == 2 ? L"Money" : L"It", c_score, head, font, 8, 4);
    rtext(L"Frags", c_frags, head, font, 8, 4);
    rtext(L"Deaths", c_deaths, head, font, 8, 4);
    rtext(L"Ping", c_ping, head, font, 8, 4);
    for (int i = 0; i < n; i++) {
        Row *r = &rows[i];
        int y = first + i * ROW;
        if (r->you) panel(LEFT + 4, y - 1, RIGHT - 4, y + ROW - 1, 0x30FFFFFF);
        WCHAR s[48];
        text(r->name, LEFT + 12, y, nfont, r->type, r->pal);
        const WCHAR *note = r->it ? L"IT" : r->dead ? L"dead" : NULL;
        if (note) text(note, LEFT + 12 + width(r->name, nfont) + 8, y, font, 8, 5);
        if (extra) {
            if (type == 2) swprintf(s, 48, L"$%d", r->score); else clock_text(s, 48, r->score);
            rtext(s, c_score, y, font, 8, 2);
        }
        swprintf(s, 48, L"%d", r->frags); rtext(s, c_frags, y, font, 8, 2);
        swprintf(s, 48, L"%d", r->deaths); rtext(s, c_deaths, y, font, 8, 2);
        if (r->ping >= 0) swprintf(s, 48, L"%d", r->ping); else lstrcpyW(s, r->ping == -2 ? L"open" : L"-");
        rtext(s, c_ping, y, font, 8, 2);
    }
    if (!g_logged || g_test_show) {
        static DWORD last;
        if (!g_logged || GetTickCount() - last > 5000) {
            last = GetTickCount();
            char line[400]; int at = 0;
            for (int i = 0; i < n && at < 340; i++)
                at += _snprintf(line + at, sizeof line - at, " [%d %s score %d frags %d deaths %d ping %d%s]", rows[i].idx,
                                rows[i].you ? "you" : "", rows[i].score, rows[i].frags, rows[i].deaths, rows[i].ping, rows[i].it ? " it" : "");
            gl_log("scoreboard: type %d, %d players:%s", type, n, at ? line : "");
        }
        g_logged = TRUE;
    }
}

/* chat.c, after the chat lines of every drawn frame */
void scoreboard_draw(void)
{
    if (!g_on || !*(volatile BOOL *)VA_NETGAME) return;
    if (g_key && !g_test) {             /* the game lost the focus (Alt+Tab): Tab's release never comes */
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid != GetCurrentProcessId()) g_key = FALSE;
    }
    BOOL show = g_test_show || g_pad || g_key;
    if (!show) return;
    draw();
}

/* chat.c: a keyboard event the game gets (not typed into the chat) */
void scoreboard_key(DWORD dik, BOOL down) { if (dik == 0x0F) g_key = down; }   /* DIK_TAB */

/* chat.c: the pad's buttons, every input read */
void scoreboard_pad(WORD buttons) { g_pad = (buttons & 0x20) != 0; }   /* Back */

void scoreboard_init(void)
{
    char exe[MAX_PATH], v[8];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (GetEnvironmentVariableA("GTA2_SCOREBOARD", v, sizeof v) && v[0] == '0') { gl_log("scoreboard: off (GTA2_SCOREBOARD=0)"); return; }
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    g_test_show = g_test && GetEnvironmentVariableA("GTA2_TEST_SCOREBOARD", v, sizeof v) && v[0] == '1';
    g_on = TRUE;
    gl_log("scoreboard: on (hold Tab or the pad's Back in network games)%s", g_test_show ? ", test: always shown" : "");
}
