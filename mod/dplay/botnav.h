/* botnav.c: the bots' map and route finding (plain C, no game code) */
#ifndef BOTNAV_H
#define BOTNAV_H
#include <stdint.h>

typedef struct {
    const uint32_t *base;      /* [256 * 256]: column of cell y * 256 + x, in 32-bit words into cols */
    uint32_t colwords;
    const uint32_t *cols;
    uint32_t nblocks;
    const uint8_t *blocks;     /* 12 bytes each */
} NavSrc;
typedef struct { int cell; uint8_t way; } NavAvoid;

#define NAV_NONE 255
enum { NAV_N = 1, NAV_S = 2, NAV_W = 4, NAV_E = 8 };
extern uint8_t nav_h[65536];       /* ground level of a cell, NAV_NONE: nothing to walk on */
extern uint8_t nav_ways[65536];    /* NAV_N.. : the neighbours a ped can step to */
extern uint8_t nav_kind[65536];    /* 1 road, 2 pavement, 3 field */

void nav_build(const NavSrc *s, int (*water)(unsigned tile));
int nav_path(int from, int to, int *out, int cap, const NavAvoid *avoid, int navoid, int max_cells);
int nav_line_clear(float x0, float y0, float x1, float y1);
int nav_nearest(int x, int y, int r);

#endif
