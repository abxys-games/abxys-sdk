/* Kit, collision: intersection of rectangles and circles, and moving a box in a tile map. Uses only integers and
 * fixed-point numbers. */
#ifndef GW_KIT_COLLIDE_H
#define GW_KIT_COLLIDE_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* Whether two rectangles (top left corner, width and height, in pixels) overlap; only touching at the edges does not
 * count. A rectangle whose width or height is not greater than 0 overlaps nothing. */
int gw_overlap(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t bx, int32_t by, int32_t bw, int32_t bh);
/* Whether a point is inside a rectangle. */
int gw_point_in(int32_t px, int32_t py, int32_t x, int32_t y, int32_t w, int32_t h);
/* Whether two circles (center and radius) overlap or touch. */
int gw_circles_overlap(int32_t ax, int32_t ay, int32_t ar, int32_t bx, int32_t by, int32_t br);

/* Collision information of a tile map. The cells come in one of two forms: tiles is 8-bit (the same map as for
 * gw_tiles), cells is 16-bit (the same as for gw_draw_map and gw_map_load; only the low 12 bits are used, the flip bits
 * are ignored). The value 0 is empty. */
typedef struct gw_tilemap {
    const uint8_t *tiles;
    int32_t map_w, map_h;   /* Number of columns and rows of the map */
    int32_t tile_w, tile_h; /* Size of one tile in pixels */
    int32_t x, y;           /* Position of the top left corner of the map (pixels), the same as given to gw_tiles when
                             * drawing it */
    uint8_t solid_min;      /* Tiles whose value is not less than this are solid; 0 is treated as 1 (everything that is
                             * not empty is solid) */
    uint8_t solid_max;      /* Tiles whose value is greater than this are not solid; 0 means no upper limit. Put the
                             * solid tiles next to each other in the tile image, and no table is needed */
    uint8_t edges;          /* Which sides outside the map count as walls: GW_EDGE_*; the other sides are empty (it is
                             * possible to fall out) */
    uint8_t reserved;
    const uint16_t *cells;  /* 16-bit cells; used if not NULL, and tiles is then ignored */
} gw_tilemap;

#define GW_EDGE_LEFT   (1u << 0)
#define GW_EDGE_RIGHT  (1u << 1)
#define GW_EDGE_TOP    (1u << 2)
#define GW_EDGE_BOTTOM (1u << 3)
#define GW_EDGE_ALL    0x0Fu

/* Whether the cell at column col and row row is solid (outside the map it depends on edges). */
int gw_tile_solid(const gw_tilemap *map, int32_t col, int32_t row);
/* Whether the box (x, y, w, h) in pixels touches a solid tile. */
int gw_box_hits(const gw_tilemap *map, int32_t x, int32_t y, int32_t w, int32_t h);

/* Return value of gw_move_box: the directions in which this move was blocked. */
#define GW_HIT_LEFT  (1u << 0)
#define GW_HIT_RIGHT (1u << 1)
#define GW_HIT_UP    (1u << 2)
#define GW_HIT_DOWN  (1u << 3)

/* Move a box by (dx, dy): first horizontally, then vertically; when a solid tile blocks it, it stops right against it.
 * *x and *y are the top left corner of the box, dx and dy the movement in this frame, all in pixels as 16.16
 * fixed-point numbers; w and h are the size of the box in pixels.
 * The pixels covered by the box start at floor(*x), floor(*y). In a direction where it was blocked, the fraction of the
 * position is set to zero (it touches exactly).
 * Returns a GW_HIT_* mask: landing is GW_HIT_DOWN, hitting the head is GW_HIT_UP. The movement in one frame can be of
 * any size and never goes through walls.
 * If the box is already inside a wall at the start, it is blocked at once in whichever direction it goes. */
uint32_t gw_move_box(const gw_tilemap *map, gw_fixed *x, gw_fixed *y, int32_t w, int32_t h, gw_fixed dx, gw_fixed dy);
/* Whether what is under the feet of the box (1 pixel directly below) is solid: whether it can jump. */
int gw_box_on_ground(const gw_tilemap *map, gw_fixed x, gw_fixed y, int32_t w, int32_t h);

GW_EXTERN_C_END

#endif
