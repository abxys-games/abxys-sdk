/* Kit: collision (see gw/kit/collide.h). */
#include "gw/gw.h"

int gw_overlap(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t bx, int32_t by, int32_t bw, int32_t bh)
{
    return aw > 0 && ah > 0 && bw > 0 && bh > 0 && (int64_t)ax < (int64_t)bx + bw && (int64_t)bx < (int64_t)ax + aw &&
           (int64_t)ay < (int64_t)by + bh && (int64_t)by < (int64_t)ay + ah;
}

int gw_point_in(int32_t px, int32_t py, int32_t x, int32_t y, int32_t w, int32_t h)
{
    return px >= x && py >= y && (int64_t)px < (int64_t)x + w && (int64_t)py < (int64_t)y + h;
}

int gw_circles_overlap(int32_t ax, int32_t ay, int32_t ar, int32_t bx, int32_t by, int32_t br)
{
    int64_t dx = (int64_t)ax - bx, dy = (int64_t)ay - by, r = (int64_t)ar + br;
    return ar >= 0 && br >= 0 && dx * dx + dy * dy <= r * r;
}

int gw_tile_solid(const gw_tilemap *m, int32_t col, int32_t row)
{
    if (m == 0 || (m->tiles == 0 && m->cells == 0)) {
        return 0;
    }
    if (col < 0) {
        return (m->edges & GW_EDGE_LEFT) != 0;
    }
    if (col >= m->map_w) {
        return (m->edges & GW_EDGE_RIGHT) != 0;
    }
    if (row < 0) {
        return (m->edges & GW_EDGE_TOP) != 0;
    }
    if (row >= m->map_h) {
        return (m->edges & GW_EDGE_BOTTOM) != 0;
    }
    uint32_t v = m->cells != 0 ? (m->cells[row * m->map_w + col] & GW_TILE_INDEX) : m->tiles[row * m->map_w + col];
    return v >= (m->solid_min != 0 ? m->solid_min : 1u) && (m->solid_max == 0 || v <= m->solid_max);
}

/* Division rounded toward negative infinity, b > 0. */
static int32_t floor_div(int64_t a, int32_t b)
{
    return (int32_t)(a >= 0 ? a / b : -((-a + b - 1) / b));
}

int gw_box_hits(const gw_tilemap *m, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (m == 0 || m->tile_w <= 0 || m->tile_h <= 0 || w <= 0 || h <= 0) {
        return 0;
    }
    int32_t c0 = floor_div((int64_t)x - m->x, m->tile_w), c1 = floor_div((int64_t)x + w - 1 - m->x, m->tile_w);
    int32_t r0 = floor_div((int64_t)y - m->y, m->tile_h), r1 = floor_div((int64_t)y + h - 1 - m->y, m->tile_h);
    for (int32_t r = r0; r <= r1; r++) {
        for (int32_t c = c0; c <= c1; c++) {
            if (gw_tile_solid(m, c, r)) {
                return 1;
            }
        }
    }
    return 0;
}

/* Moves along one axis: pos is the position on this axis (16.16) and size the length of the box on it; on the other
 * axis the box covers [other, other + other_size). horizontal is non-zero for horizontal movement. Returns whether
 * the box was blocked.
 * How: each time the leading edge of the box enters a new column (row) of tiles, the tiles the box covers in that
 * column are checked; at a solid one the box stops right against it. */
static int move_axis(const gw_tilemap *m, gw_fixed *pos, int32_t size, int32_t other, int32_t other_size, gw_fixed d, int horizontal)
{
    int32_t tile = horizontal ? m->tile_w : m->tile_h, origin = horizontal ? m->x : m->y;
    int32_t other_tile = horizontal ? m->tile_h : m->tile_w, other_origin = horizontal ? m->y : m->x;
    int32_t o0 = floor_div((int64_t)other - other_origin, other_tile);
    int32_t o1 = floor_div((int64_t)other + other_size - 1 - other_origin, other_tile);
    int64_t target = (int64_t)*pos + d;
    int32_t from = gw_fx_floor(*pos), to = (int32_t)(target >> 16);
    if (d > 0) {
        int32_t t0 = floor_div((int64_t)from + size - 1 - origin, tile), t1 = floor_div((int64_t)to + size - 1 - origin, tile);
        /* The column the leading edge starts in is checked too: the box may already be inside a wall. */
        for (int32_t t = t0; t <= t1; t++) {
            for (int32_t o = o0; o <= o1; o++) {
                if (horizontal ? gw_tile_solid(m, t, o) : gw_tile_solid(m, o, t)) {
                    int32_t stop = origin + t * tile - size; /* the leading edge touches the near side of this tile */
                    *pos = gw_fx_from_int(stop < from ? from : stop);
                    return 1;
                }
            }
        }
    } else if (d < 0) {
        int32_t t0 = floor_div((int64_t)from - origin, tile), t1 = floor_div((int64_t)to - origin, tile);
        for (int32_t t = t0; t >= t1; t--) {
            for (int32_t o = o0; o <= o1; o++) {
                if (horizontal ? gw_tile_solid(m, t, o) : gw_tile_solid(m, o, t)) {
                    int32_t stop = origin + (t + 1) * tile;
                    *pos = gw_fx_from_int(stop > from ? from : stop);
                    return 1;
                }
            }
        }
    }
    *pos = (gw_fixed)target;
    return 0;
}

uint32_t gw_move_box(const gw_tilemap *m, gw_fixed *x, gw_fixed *y, int32_t w, int32_t h, gw_fixed dx, gw_fixed dy)
{
    if (m == 0 || x == 0 || y == 0 || m->tile_w <= 0 || m->tile_h <= 0 || w <= 0 || h <= 0) {
        return 0;
    }
    uint32_t hit = 0;
    if (move_axis(m, x, w, gw_fx_floor(*y), h, dx, 1)) {
        hit |= dx > 0 ? GW_HIT_RIGHT : GW_HIT_LEFT;
    }
    if (move_axis(m, y, h, gw_fx_floor(*x), w, dy, 0)) {
        hit |= dy > 0 ? GW_HIT_DOWN : GW_HIT_UP;
    }
    return hit;
}

int gw_box_on_ground(const gw_tilemap *m, gw_fixed x, gw_fixed y, int32_t w, int32_t h)
{
    return gw_box_hits(m, gw_fx_floor(x), gw_fx_floor(y) + h, w, 1);
}
