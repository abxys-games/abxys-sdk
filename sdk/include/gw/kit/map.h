/* 工具库·地图：读文本地图（assets 里 .txt 文件的 map 块）编出的地图资源。
 * 地图的大小在生成的 assets.h 里（ASSET_LEVEL_W、_H、_OBJECTS），可以直接开静态数组：
 *     static uint16_t cells[ASSET_LEVEL_W * ASSET_LEVEL_H];
 *     static gw_map_object things[ASSET_LEVEL_OBJECTS];
 *     gw_map_load(ASSET_LEVEL, cells, ASSET_LEVEL_W * ASSET_LEVEL_H);
 *     gw_map_objects(ASSET_LEVEL, things, ASSET_LEVEL_OBJECTS);
 * 格子能直接交给 gw_draw_map / gw_draw_layer 画，也能给 gw_tilemap 的 cells 做碰撞。 */
#ifndef GW_KIT_MAP_H
#define GW_KIT_MAP_H

#include "../gw_api.h"
#include "../gwa.h"

GW_EXTERN_C_BEGIN

/* 一个物体：文本地图里标成 object 的字符（kind）和它所在的列、行。 */
typedef gwa_map_object gw_map_object;

/* 地图的列数和行数；map 不是地图资源时都是 0。 */
uint32_t gw_map_width(gw_handle map);
uint32_t gw_map_height(gw_handle map);
/* 把格子读进 cells（最多 max 个，按行存放）。返回格子数；map 不是地图、或者 cells 放不下时返回 -1，cells 不变。 */
int32_t gw_map_load(gw_handle map, uint16_t *cells, uint32_t max);
/* 把物体读进 out（最多 max 个，按行的顺序）。返回读到的个数；map 不是地图时返回 -1。 */
int32_t gw_map_objects(gw_handle map, gw_map_object *out, uint32_t max);

GW_EXTERN_C_END

#endif
