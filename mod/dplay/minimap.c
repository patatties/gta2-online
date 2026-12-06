/* Minimap (2027 edition, gta2.exe 9.6f): a small north-up map of the streets around the player in the bottom
 * right corner, drawn right after the HUD. Local only: it reads the map and the drawn player's position and draws
 * flat rectangles, nothing of the simulation changes (network games too). Switch: GTA2 Manager Video tab,
 * "Minimap" (setting Minimap, default on).
 *
 * - Drawing: the only call of Hud::DrawGui (0x4CA440, thiscall) at 0x45A61F goes to hud_hook, which calls it and
 *   then draws. Rectangles through d3ddll.dll's gbh_DrawFlatRect(Vert[4], 0xRRGGBB) (stdcall; Vert is the
 *   32-byte transformed vertex: x, y, z, ...; screen pixels), as the frame profiler's bars (0x474110) do.
 * - Map: gMap (0x662C08) -> dmap: base[256][256] column index, columns (+0x40008), blocks (+0x4000C, 12 bytes:
 *   left, right, top, bottom, lid (u16), arrows, slope_type: low 2 bits air / road / pavement / field). The
 *   colour of a block column is its highest block: road, pavement, field, or (any lid) a roof.
 * - Player: the drawn player (Game+0x1C) -> ped (+0x2C4) -> position (+0x1AC x, +0x1B0 y, Fix16; 1.0 = a block),
 *   rotation of the ped's Char (+0x168 -> +0x40, Ang16 0..1439) or of its car's sprite.
 * The grid is recomputed when the player enters another block; each row is drawn as runs of one colour. */
#include "gta2online.h"
#include <math.h>
#include <string.h>

#define VA_DRAWGUI_CALL 0x45A61F
#define VA_DRAWGUI      0x4CA440
#define VA_MAP          0x662C08
#define VA_VIEW_CAMERA  0x5E3CC4
#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define GAME_DRAW_PLAYER 0x1C
#define PL_PED          0x2C4
#define PED_CHAR        0x168
#define PED_CAR         0x16C
#define PED_X           0x1AC
#define PED_Y           0x1B0
#define PED_Z           0x1B4
#define CHAR_ROT        0x40
#define CAR_SPRITE      0x50
#define CAM_W           0x68
#define CAM_H           0x6C

#define N      41          /* blocks across (odd: the player in the middle) */
#define PX     2.5f        /* pixels per block at 640 wide */
#define MARGIN 8.0f

typedef struct { float x, y, z, w; DWORD diff, spec; float u, v; } Vert;
typedef int (__stdcall *FlatRect_t)(Vert *, int);
typedef void (__fastcall *ThisNoArgs)(void *, void *);

static FlatRect_t g_rect;
static BOOL g_on;
static DWORD g_grid[N][N];
static int g_gx = -9999, g_gy = -9999, g_gz;
static void *g_gmap;

enum { C_NONE = 0x101418, C_ROAD = 0x55555E, C_PAVE = 0x9A9A90, C_FIELD = 0x356B2E, C_ROOF = 0x18181E,
       C_BORDER = 0xD8D8D8, C_PLAYER = 0xFFFFFF, C_HEAD = 0xFFD000, C_TARGET = 0xFF3C3C };

static DWORD column_colour(BYTE *dmap, int x, int y, int ground)
{
    if (x < 0 || y < 0 || x > 255 || y > 255) return C_NONE;
    DWORD col = ((DWORD *)dmap)[y * 256 + x];
    BYTE *cols = *(BYTE **)(dmap + 0x40008), *blocks = *(BYTE **)(dmap + 0x4000C);
    if (!cols || !blocks) return C_NONE;
    BYTE *c = cols + col * 4;
    int h = c[0], off = c[1];
    for (int z = h - 1; z >= off; z--) {
        BYTE *b = blocks + 12 * ((DWORD *)(c + 4))[z - off];
        int type = b[11] & 3;
        if (!type && !*(WORD *)(b + 8)) continue;   /* air without a lid */
        if (type == 1) return C_ROAD;                /* also raised roads and bridges */
        if (z > ground) return C_ROOF;               /* above the player's level: a building */
        return type == 2 ? C_PAVE : type == 3 ? C_FIELD : C_ROOF;
    }
    return C_NONE;
}

static void build_grid(int cx, int cy, int cz)
{
    BYTE *map = *(BYTE **)VA_MAP, *dmap = map ? *(BYTE **)map : NULL;
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++)
            g_grid[j][i] = dmap ? column_colour(dmap, cx - N / 2 + i, cy - N / 2 + j, cz) : C_NONE;
    g_gx = cx; g_gy = cy; g_gz = cz; g_gmap = map;
}

static void rect(float l, float t, float r, float b, DWORD colour)
{
    Vert v[4];
    memset(v, 0, sizeof v);
    v[0].x = l; v[0].y = t; v[1].x = r; v[1].y = t; v[2].x = r; v[2].y = b; v[3].x = l; v[3].y = b;
    for (int i = 0; i < 4; i++) v[i].w = 1.0f;
    g_rect(v, (int)colour);
}

static void draw(BYTE *hud)
{
    BYTE *game = G_GAME, *cam = *(BYTE **)VA_VIEW_CAMERA;
    BYTE *pl = game ? *(BYTE **)(game + GAME_DRAW_PLAYER) : NULL;
    BYTE *ped = pl ? *(BYTE **)(pl + PL_PED) : NULL;
    if (!ped || !cam) return;
    int sw = *(int *)(cam + CAM_W), sh = *(int *)(cam + CAM_H);
    if (sw < 320 || sh < 200) return;
    double px = *(int *)(ped + PED_X) / 16384.0, py = *(int *)(ped + PED_Y) / 16384.0;
    int bx = (int)floor(px), by = (int)floor(py);
    int bz = (int)floor(*(int *)(ped + PED_Z) / 16384.0) - 1;   /* the block the player stands on */
    if (bx != g_gx || by != g_gy || bz != g_gz || *(void **)VA_MAP != g_gmap) build_grid(bx, by, bz);

    float s = PX * sh / 480.0f;                       /* block size: same share of the height at every screen */
    float size = s * N, x0 = sw - MARGIN * sh / 480.0f - size, y0 = sh - MARGIN * sh / 480.0f - size;
    float fx = (float)(px - bx) * s, fy = (float)(py - by) * s;   /* smooth scroll inside the block */
    float b = s * 0.5f;
    rect(x0 - b, y0 - b, x0 + size + b, y0 + size + b, C_BORDER);
    for (int j = 1; j < N - 1; j++) {                 /* the outer ring is only scrolled into view */
        int i = 1;
        while (i < N - 1) {
            DWORD c = g_grid[j][i];
            int k = i + 1;
            while (k < N - 1 && g_grid[j][k] == c) k++;
            float l = x0 + i * s - fx, r = x0 + k * s - fx, t = y0 + j * s - fy, bt = t + s;
            if (l < x0) l = x0;
            if (r > x0 + size) r = x0 + size;
            if (t < y0) t = y0;
            if (bt > y0 + size) bt = y0 + size;
            rect(l, t, r, bt, c);
            i = k;
        }
    }
    /* the player: a dot and a short heading mark */
    float cx = x0 + (N / 2) * s + s * 0.5f, cy = y0 + (N / 2) * s + s * 0.5f;
    int rot = 0;
    BYTE *chr = *(BYTE **)(ped + PED_CHAR), *car = *(BYTE **)(ped + PED_CAR);
    if (chr) rot = *(SHORT *)(chr + CHAR_ROT);
    else if (car && *(BYTE **)(car + CAR_SPRITE)) rot = **(SHORT **)(car + CAR_SPRITE);
    double a = rot * (3.14159265358979 / 720.0);
    float hx = cx + (float)sin(a) * s * 1.8f, hy = cy + (float)cos(a) * s * 1.8f;   /* forward = (sin, cos) on the map */
    rect(cx - s, cy - s, cx + s, cy + s, C_PLAYER);
    /* the HUD's target arrows (Hud+0x1F18, 17 x 0x7C: traces at +0x30 / +0x54 with their target type at +0x10,
       shown flag +0x2D, current trace +0x78 -> aim x +0x14, y +0x18), as dots; on the edge when further away */
    for (int k = 0; k < 17 && hud; k++) {
        BYTE *ar = hud + 0x1F18 + k * 0x7C, *tr = *(BYTE **)(ar + 0x78);
        if ((!*(int *)(ar + 0x30 + 0x10) && !*(int *)(ar + 0x54 + 0x10)) || !ar[0x2D] || !tr) continue;
        float tx = cx + (float)((*(int *)(tr + 0x14) / 16384.0 - px) * s), ty = cy + (float)((*(int *)(tr + 0x18) / 16384.0 - py) * s);
        float lo = s * 1.5f;
        if (tx < x0 + lo) tx = x0 + lo; else if (tx > x0 + size - lo) tx = x0 + size - lo;
        if (ty < y0 + lo) ty = y0 + lo; else if (ty > y0 + size - lo) ty = y0 + size - lo;
        rect(tx - s * 1.3f, ty - s * 1.3f, tx + s * 1.3f, ty + s * 1.3f, 0x000000);
        rect(tx - s * 0.9f, ty - s * 0.9f, tx + s * 0.9f, ty + s * 0.9f, C_TARGET);
    }
    rect(hx - s * 0.6f, hy - s * 0.6f, hx + s * 0.6f, hy + s * 0.6f, C_HEAD);
}

static void __fastcall hud_hook(void *hud, void *edx)
{
    ((ThisNoArgs)VA_DRAWGUI)(hud, edx);
    if (g_on && !g_rect) {   /* the game loads its renderer itself; looked up at the first draw */
        HMODULE d3d = GetModuleHandleA("d3ddll.dll");
        g_rect = d3d ? (FlatRect_t)GetProcAddress(d3d, "gbh_DrawFlatRect") : NULL;
        if (!g_rect) { g_on = FALSE; gl_log("minimap: no gbh_DrawFlatRect in d3ddll.dll, off"); }
    }
    if (g_on && g_rect) draw((BYTE *)hud);
}

void minimap_init(void)
{
    char exe[MAX_PATH], v[4];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    BYTE *at = (BYTE *)VA_DRAWGUI_CALL;
    if (at[0] != 0xE8 || *(DWORD *)(at + 1) + VA_DRAWGUI_CALL + 5 != VA_DRAWGUI) { gl_log("minimap: unknown gta2.exe"); return; }
    g_on = portreg_get_own("Minimap", 1) != 0;
    if (GetEnvironmentVariableA("GTA2_MINIMAP", v, sizeof v)) g_on = v[0] != '0';
    if (!g_on) { gl_log("minimap: off"); return; }
    DWORD rel = (DWORD)(ULONG_PTR)hud_hook - (VA_DRAWGUI_CALL + 5), old;
    VirtualProtect(at + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD *)(at + 1) = rel;
    VirtualProtect(at + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    gl_log("minimap: on");
}
