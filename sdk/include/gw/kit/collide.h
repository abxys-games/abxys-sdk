/* 工具库·碰撞：矩形和圆的相交，以及盒子在瓦片地图里的移动。只用整数和定点数。 */
#ifndef GW_KIT_COLLIDE_H
#define GW_KIT_COLLIDE_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* 两个矩形（左上角加宽高，像素）有没有重叠；只是边挨着不算。宽或高不大于 0 的矩形不和任何东西重叠。 */
int gw_overlap(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t bx, int32_t by, int32_t bw, int32_t bh);
/* 点在不在矩形里。 */
int gw_point_in(int32_t px, int32_t py, int32_t x, int32_t y, int32_t w, int32_t h);
/* 两个圆（圆心加半径）有没有重叠或相切。 */
int gw_circles_overlap(int32_t ax, int32_t ay, int32_t ar, int32_t bx, int32_t by, int32_t br);

/* 瓦片地图的碰撞信息。格子二选一：tiles 是 8 位的（与 gw_tiles 的地图相同），cells 是 16 位的
 * （与 gw_draw_map、gw_map_load 的相同，只看低 12 位、不看翻转位）；值 0 是空。 */
typedef struct gw_tilemap {
    const uint8_t *tiles;
    int32_t map_w, map_h;   /* 地图的列数和行数 */
    int32_t tile_w, tile_h; /* 一块瓦片的像素数 */
    int32_t x, y;           /* 地图左上角的位置（像素），与画它时给 gw_tiles 的相同 */
    uint8_t solid_min;      /* 值不小于它的瓦片是实心的；0 当作 1（非空的都实心） */
    uint8_t solid_max;      /* 值大于它的瓦片不是实心的；0 表示不设上限。实心的瓦片排在一起就不用表 */
    uint8_t edges;          /* 地图外面哪几边当作墙：GW_EDGE_*，其余的方向是空的（可以掉出去） */
    uint8_t reserved;
    const uint16_t *cells;  /* 16 位的格子；不为 NULL 时用它，不看 tiles */
} gw_tilemap;

#define GW_EDGE_LEFT   (1u << 0)
#define GW_EDGE_RIGHT  (1u << 1)
#define GW_EDGE_TOP    (1u << 2)
#define GW_EDGE_BOTTOM (1u << 3)
#define GW_EDGE_ALL    0x0Fu

/* 第 col 列、第 row 行是不是实心的（地图外面按 edges）。 */
int gw_tile_solid(const gw_tilemap *map, int32_t col, int32_t row);
/* 像素盒子 (x, y, w, h) 有没有碰到实心的瓦片。 */
int gw_box_hits(const gw_tilemap *map, int32_t x, int32_t y, int32_t w, int32_t h);

/* gw_move_box 的返回值：这次移动在哪些方向上被挡住。 */
#define GW_HIT_LEFT  (1u << 0)
#define GW_HIT_RIGHT (1u << 1)
#define GW_HIT_UP    (1u << 2)
#define GW_HIT_DOWN  (1u << 3)

/* 把盒子移动 (dx, dy)：先横着走，再竖着走，被实心瓦片挡住时贴着它停下。
 * *x、*y 是盒子左上角，dx、dy 是这一帧的位移，都是 16.16 定点数的像素；w、h 是盒子的像素大小。
 * 盒子占据的像素从 floor(*x)、floor(*y) 算起。被挡住的方向上，位置的小数部分清零（正好贴住）。
 * 返回 GW_HIT_* 掩码：落地是 GW_HIT_DOWN，撞头是 GW_HIT_UP。一帧的位移大小不限，不会穿墙。
 * 出发时盒子已经在墙里的话，往哪边走都会被立刻挡住。 */
uint32_t gw_move_box(const gw_tilemap *map, gw_fixed *x, gw_fixed *y, int32_t w, int32_t h, gw_fixed dx, gw_fixed dy);
/* 盒子脚下（正下方 1 像素）是不是实心的：能不能起跳。 */
int gw_box_on_ground(const gw_tilemap *map, gw_fixed x, gw_fixed y, int32_t w, int32_t h);

GW_EXTERN_C_END

#endif
