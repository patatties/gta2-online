/* Bots (bots.c): the map as a bot sees it, and its way across it. No game code and no Windows here: plain C on
 * the map's block data, so it can be tested outside the game.
 *
 * The map (GTA2 map format, the 32-bit "DMAP" form the game keeps in memory): base[y][x] is the column of a
 * cell, a column is { height, offset, pad16, block number per level offset..height-1 }, a block is 12 bytes:
 * the faces left (west), right (east), top (north), bottom (south) and lid as 16-bit words (bits 0-9 tile,
 * bit 10 wall), arrows, and the slope byte (bits 0-1 ground type: 0 air, 1 road, 2 pavement, 3 field; bits 2-7
 * slope number, 1..44 are the ramps).
 *
 * Walkable cell: the highest block of its column that is not air is the ground, at level h (a ped on it has
 * z = h + 1; on a ramp it is inside the block). From a cell a ped can step to a neighbour (north, south, west,
 * east) of the same level, one level up or down where one of the two is a ramp, or down off a ledge of
 * up to DROP_MAX levels (one way), unless a face with the wall
 * bit stands between them on the ground level or the level above it (fences, walls). Water is no ground.
 * Everything above or below that one surface per cell (tunnels, roads under a bridge, roofs) is unknown to the
 * bots: there they walk straight at their goal.
 *
 * The way: A* over the cells, four ways per cell; a road costs a little more than pavement or grass, so bots
 * keep off the streets where they can. */
#include "botnav.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define N 256
#define CELLS (N * N)
#define F_WALL 0x400
#define DROP_MAX 2        /* levels a ped steps down off a ledge unharmed (one way: it cannot climb back) */

uint8_t nav_h[CELLS];
uint8_t nav_ways[CELLS];
uint8_t nav_kind[CELLS];

static const int DX[4] = { 0, 0, -1, 1 }, DY[4] = { -1, 1, 0, 0 };   /* north, south, west, east */

static const uint8_t *block_at(const NavSrc *s, int x, int y, int z)
{
    if (x < 0 || y < 0 || x >= N || y >= N || z < 0) return NULL;
    uint32_t c = s->base[y * N + x];
    if (c + 1 >= s->colwords) return NULL;
    const uint8_t *col = (const uint8_t *)(s->cols + c);
    int h = col[0], off = col[1];
    if (z < off || z >= h || c + 1 + (uint32_t)(h - off) > s->colwords) return NULL;
    uint32_t b = s->cols[c + 1 + (z - off)];
    return b < s->nblocks ? s->blocks + b * 12 : NULL;
}

static uint16_t face(const uint8_t *b, int d)       /* d: 0 north (top), 1 south (bottom), 2 west (left), 3 east (right) */
{
    static const int at[4] = { 4, 6, 0, 2 };
    return b ? (uint16_t)(b[at[d]] | b[at[d] + 1] << 8) : 0;
}

static int walled(const NavSrc *s, int x, int y, int z, int d)
{
    for (int level = z; level <= z + 1; level++) {
        uint16_t out = face(block_at(s, x, y, level), d);
        uint16_t in = face(block_at(s, x + DX[d], y + DY[d], level), d ^ 1);
        if ((out | in) & F_WALL) return 1;
    }
    return 0;
}

void nav_build(const NavSrc *s, int (*water)(unsigned tile))
{
    static uint8_t ramp[CELLS];
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int i = y * N + x;
            nav_h[i] = NAV_NONE; nav_kind[i] = 0; nav_ways[i] = 0; ramp[i] = 0;
            uint32_t c = s->base[i];
            if (c + 1 >= s->colwords) continue;
            const uint8_t *col = (const uint8_t *)(s->cols + c);
            for (int z = col[0] - 1; z >= col[1]; z--) {
                const uint8_t *b = block_at(s, x, y, z);
                if (!b || !(b[11] & 3)) continue;
                unsigned lid = (unsigned)(b[8] | b[9] << 8) & 0x3FF;
                if (z >= 254 || (water && water(lid))) break;
                nav_h[i] = (uint8_t)z; nav_kind[i] = b[11] & 3;
                ramp[i] = (b[11] >> 2) >= 1 && (b[11] >> 2) <= 44;
                break;
            }
        }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int i = y * N + x, h = nav_h[i];
            if (h == NAV_NONE) continue;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX[d], ny = y + DY[d];
                if (nx < 0 || ny < 0 || nx >= N || ny >= N) continue;
                int j = ny * N + nx, nh = nav_h[j];
                if (nh == NAV_NONE) continue;
                int step = abs(nh - h);
                if (step == 1 && (ramp[i] || ramp[j])) {          /* a ramp up or down */
                    if (!walled(s, x, y, h < nh ? h : nh, d)) nav_ways[i] |= (uint8_t)(1 << d);
                } else if (!step) {
                    if (!walled(s, x, y, h, d)) nav_ways[i] |= (uint8_t)(1 << d);
                } else if (nh < h && step <= DROP_MAX) {           /* off a ledge: one way only, down */
                    if (!walled(s, x, y, h + 1, d)) nav_ways[i] |= (uint8_t)(1 << d);
                }
            }
        }
}

/* ---------------------------------------------------------------- A* */

static uint16_t g_cost[CELLS];
static uint8_t g_from[CELLS];          /* the way we came by (0..3), 4 = start */
static uint16_t g_seen[CELLS], g_gen;  /* g_seen == g_gen: g_cost valid; g_done marks closed cells */
static uint8_t g_done[CELLS];
static struct { uint32_t f; int cell; } g_heap[CELLS];
static int g_nheap;

static void heap_push(uint32_t f, int cell)
{
    if (g_nheap >= CELLS) return;
    int i = g_nheap++;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (g_heap[p].f <= f) break;
        g_heap[i] = g_heap[p]; i = p;
    }
    g_heap[i].f = f; g_heap[i].cell = cell;
}

static int heap_pop(void)
{
    int top = g_heap[0].cell;
    uint32_t f = g_heap[--g_nheap].f;
    int cell = g_heap[g_nheap].cell, i = 0;
    for (;;) {
        int c = 2 * i + 1;
        if (c >= g_nheap) break;
        if (c + 1 < g_nheap && g_heap[c + 1].f < g_heap[c].f) c++;
        if (g_heap[c].f >= f) break;
        g_heap[i] = g_heap[c]; i = c;
    }
    g_heap[i].f = f; g_heap[i].cell = cell;
    return top;
}

static uint32_t estimate(int a, int b)
{
    return (uint32_t)(abs(a % N - b % N) + abs(a / N - b / N)) * 10;
}

/* The cells from `from` (not included) to `to`, at most cap; the count, 0 when from == to, -1 when there is no
 * way (or it is longer than cap, or the search looked at more than max_cells cells). avoid: steps (cell, way)
 * left out of the search. */
int nav_path(int from, int to, int *out, int cap, const NavAvoid *avoid, int navoid, int max_cells)
{
    if (from < 0 || to < 0 || from >= CELLS || to >= CELLS || nav_h[from] == NAV_NONE || nav_h[to] == NAV_NONE) return -1;
    if (from == to) return 0;
    if (++g_gen == 0) { memset(g_seen, 0, sizeof g_seen); g_gen = 1; }
    g_nheap = 0;
    g_seen[from] = g_gen; g_cost[from] = 0; g_from[from] = 4; g_done[from] = 0;
    heap_push(estimate(from, to), from);
    int looked = 0;
    while (g_nheap) {
        int c = heap_pop();
        if (g_done[c]) continue;
        g_done[c] = 1;
        if (c == to) break;
        if (++looked > max_cells) return -1;
        for (int d = 0; d < 4; d++) {
            if (!(nav_ways[c] & (1 << d))) continue;
            int skip = 0;
            for (int a = 0; a < navoid; a++) if (avoid[a].cell == c && avoid[a].way == d) skip = 1;
            if (skip) continue;
            int n = c + DX[d] + DY[d] * N;
            uint32_t g = (uint32_t)g_cost[c] + (nav_kind[n] == 1 ? 14 : 10);
            if (g > 60000) continue;
            if (g_seen[n] == g_gen && (g_done[n] || g_cost[n] <= g)) continue;
            g_seen[n] = g_gen; g_done[n] = 0; g_cost[n] = (uint16_t)g; g_from[n] = (uint8_t)d;
            heap_push(g + estimate(n, to), n);
        }
    }
    if (g_seen[to] != g_gen || !g_done[to]) return -1;
    int len = 0;
    for (int c = to; c != from; c -= DX[g_from[c]] + DY[g_from[c]] * N) len++;
    if (len > cap) return -1;
    int i = len;
    for (int c = to; c != from; c -= DX[g_from[c]] + DY[g_from[c]] * N) out[--i] = c;
    return len;
}

/* one step between neighbouring cells (diagonally: both ways round must be open) */
static int step_ok(int a, int b)
{
    int dx = b % N - a % N, dy = b / N - a / N;
    if (!dx && !dy) return 1;
    if (abs(dx) > 1 || abs(dy) > 1 || nav_h[a] == NAV_NONE || nav_h[b] == NAV_NONE) return 0;
    int wx = dx < 0 ? 2 : 3, wy = dy < 0 ? 0 : 1;
    if (!dy) return nav_ways[a] >> wx & 1;
    if (!dx) return nav_ways[a] >> wy & 1;
    int ax = a + dx, ay = a + dy * N;
    return (nav_ways[a] >> wx & 1) && (nav_ways[ax] >> wy & 1) && (nav_ways[a] >> wy & 1) && (nav_ways[ay] >> wx & 1);
}

/* a ped can walk (and a bullet fly) in a straight line from (x0, y0) to (x1, y1), in blocks */
int nav_line_clear(float x0, float y0, float x1, float y1)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    int steps = (int)(len / 0.2f) + 1;
    if (x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0 || x0 >= N || y0 >= N || x1 >= N || y1 >= N) return 0;
    int prev = (int)y0 * N + (int)x0;
    if (nav_h[prev] == NAV_NONE) return 0;
    for (int i = 1; i <= steps; i++) {
        float t = (float)i / (float)steps;
        int c = (int)(y0 + dy * t) * N + (int)(x0 + dx * t);
        if (c == prev) continue;
        if (!step_ok(prev, c)) return 0;
        prev = c;
    }
    return 1;
}

/* the walkable cell nearest to (x, y) within r cells that has a way out, -1 when none */
int nav_nearest(int x, int y, int r)
{
    int best = -1, bd = 1 << 30;
    for (int yy = y - r; yy <= y + r; yy++)
        for (int xx = x - r; xx <= x + r; xx++) {
            if (xx < 0 || yy < 0 || xx >= N || yy >= N) continue;
            int c = yy * N + xx, d = (xx - x) * (xx - x) + (yy - y) * (yy - y);
            if (nav_h[c] != NAV_NONE && nav_ways[c] && d < bd) { bd = d; best = c; }
        }
    return best;
}
