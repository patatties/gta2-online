/* FPS / tick counter (gta2.exe 9.6f): a small, subtle dark box in the bottom right corner with the frames drawn
 * and the game ticks run in the last second on one line, "FPS: 60  TICK: 30". The font pixel grows with the
 * screen height in whole steps (1 up to 959 lines, 3 at 1440, 4 at 2160), so it stays small on any resolution
 * and aspect ratio (0.4.25; it was 2x as large and top right before). Local only (drawing, counting): network games
 * too. Switch: GTA2 Manager Video tab, "FPS counter" (setting FpsCounter, default off); GTA2_FPSCOUNTER=1/0.
 *
 * - Drawing: the only call of Hud::DrawGui (0x4CA440, thiscall) at 0x45A61F goes to hud_hook, which calls it and
 *   then draws: every drawn frame (also fps.c's extra ones) passes here once, so it is also the frame count.
 *   Rectangles through d3ddll.dll's gbh_DrawFlatRect(Vert[4], 0xRRGGBB) (stdcall; 32-byte transformed vertex,
 *   screen pixels); the text is a 3x5 pixel font made of those rectangles.
 * - Ticks: tick.c's callback before every game tick. */
#include "gta2online.h"
#include <string.h>

#define VA_DRAWGUI_CALL 0x45A61F
#define VA_DRAWGUI      0x4CA440
#define VA_VIEW_CAMERA  0x5E3CC4
#define CAM_W           0x68
#define CAM_H           0x6C

typedef struct { float x, y, z, w; DWORD diff, spec; float u, v; } Vert;
typedef int (__stdcall *FlatRect_t)(Vert *, int);
typedef void (__fastcall *ThisNoArgs)(void *, void *);

static FlatRect_t g_rect;
static BOOL g_on;
static volatile LONG g_ticks;
static LONG g_frames, g_show_fps = -1, g_show_ticks = -1;
static DWORD g_window;

#define BG_COLOUR 0x80000000   /* box: black; d3ddll ignores the alpha byte, so it is drawn opaque (checked 0.4.26) */
#define FG_COLOUR 0xFFE0E0E0   /* text: light grey, opaque */

/* 3x5 font: 5 rows of 3 bits (bit 2 = left) */
static const BYTE *glyph(char c)
{
    static const BYTE digits[10][5] = {
        {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
        {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,2,2}, {7,5,7,5,7}, {7,5,7,1,7} };
    static const BYTE F[5] = {7,4,6,4,4}, P[5] = {6,5,6,4,4}, S[5] = {7,4,7,1,7}, T[5] = {7,2,2,2,2},
                      I[5] = {7,2,2,2,7}, C[5] = {7,4,4,4,7}, K[5] = {5,5,6,5,5}, Q[5] = {7,1,2,0,2}, COLON[5] = {0,2,0,2,0};
    if (c >= '0' && c <= '9') return digits[c - '0'];
    switch (c) { case 'F': return F; case 'P': return P; case 'S': return S; case 'T': return T;
                 case 'I': return I; case 'C': return C; case 'K': return K; case '?': return Q; case ':': return COLON; }
    return NULL;
}

static void rect(float l, float t, float r, float b, DWORD colour)
{
    Vert v[4];
    memset(v, 0, sizeof v);
    v[0].x = l; v[0].y = t; v[1].x = r; v[1].y = t; v[2].x = r; v[2].y = b; v[3].x = l; v[3].y = b;
    for (int i = 0; i < 4; i++) v[i].w = 1.0f;
    g_rect(v, (int)colour);
}

static void text(float x, float y, float px, const char *s)
{
    for (; *s; s++, x += 4 * px) {
        const BYTE *g = glyph(*s);
        if (!g) continue;
        for (int row = 0; row < 5; row++)
            for (int col = 0; col < 3; col++) {
                if (!(g[row] & (4 >> col))) continue;
                int run = 1;   /* runs of lit pixels in a row as one rectangle */
                while (col + run < 3 && (g[row] & (4 >> (col + run)))) run++;
                rect(x + col * px, y + row * px, x + (col + run) * px, y + (row + 1) * px, FG_COLOUR);
                col += run - 1;
            }
    }
}

static void number(char *out, const char *label, LONG n)
{
    if (n < 0) { strcpy(out, label); strcat(out, " ?"); return; }
    if (n > 999) n = 999;
    char d[4];
    int k = 0;
    do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n);
    strcpy(out, label);
    char *p = out + strlen(out);
    *p++ = ' ';
    while (k) *p++ = d[--k];
    *p = 0;
}

static void draw(void)
{
    BYTE *cam = *(BYTE **)VA_VIEW_CAMERA;
    if (!cam) return;
    int sw = *(int *)(cam + CAM_W), sh = *(int *)(cam + CAM_H);
    if (sw < 320 || sh < 200) return;
    float px = (float)(sh / 480 > 1 ? sh / 480 : 1);   /* font pixel: 1 up to 959 lines, 2 at 1080, 3 at 1440 */
    char a[16], b[16], line[40];
    number(a, "FPS:", g_show_fps);
    number(b, "TICK:", g_show_ticks);
    strcpy(line, a);
    strcat(line, "  ");
    strcat(line, b);
    float w = (float)strlen(line) * 4 * px + 3 * px, h = 9 * px;   /* 2 px border, 5 px text, 2 px border */
    float x0 = sw - w - 4 * px, y0 = sh - h - 4 * px;              /* bottom right corner */
    rect(x0, y0, x0 + w, y0 + h, BG_COLOUR);
    text(x0 + 2 * px, y0 + 2 * px, px, line);
}

static void __fastcall hud_hook(void *hud, void *edx)
{
    ((ThisNoArgs)VA_DRAWGUI)(hud, edx);
    if (!g_on) return;
    if (!g_rect) {   /* the game loads its renderer itself; looked up at the first draw */
        HMODULE d3d = GetModuleHandleA("d3ddll.dll");
        g_rect = d3d ? (FlatRect_t)GetProcAddress(d3d, "gbh_DrawFlatRect") : NULL;
        if (!g_rect) { g_on = FALSE; gl_log("fps counter: no gbh_DrawFlatRect in d3ddll.dll, off"); return; }
    }
    DWORD now = GetTickCount();
    g_frames++;
    if (!g_window) g_window = now;
    if (now - g_window >= 1000) {   /* counts of the last whole second */
        DWORD ms = now - g_window;
        g_show_fps = (LONG)((g_frames * 1000 + ms / 2) / ms);
        LONG t = InterlockedExchange(&g_ticks, 0);
        g_show_ticks = (LONG)((t * 1000 + ms / 2) / ms);
        g_frames = 0;
        g_window = now;
    }
    draw();
}

static void count_tick(void) { if (!g_rb_predicting) InterlockedIncrement(&g_ticks); }   /* real ticks only */

void fpscounter_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    g_on = portreg_get_own("FpsCounter", 0) != 0;
    if (GetEnvironmentVariableA("GTA2_FPSCOUNTER", v, sizeof v)) g_on = v[0] != '0';
    if (!g_on) return;
    BYTE *at = (BYTE *)VA_DRAWGUI_CALL;
    if (at[0] != 0xE8 || *(DWORD *)(at + 1) + VA_DRAWGUI_CALL + 5 != VA_DRAWGUI) { gl_log("fps counter: unknown gta2.exe"); g_on = FALSE; return; }
    if (!tick_add(count_tick, NULL)) { gl_log("fps counter: no tick hook, off"); g_on = FALSE; return; }
    DWORD rel = (DWORD)(ULONG_PTR)hud_hook - (VA_DRAWGUI_CALL + 5), old;
    VirtualProtect(at + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD *)(at + 1) = rel;
    VirtualProtect(at + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    gl_log("fps counter: on");
}
