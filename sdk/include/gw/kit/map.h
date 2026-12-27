/* Kit, maps: read map assets, which are compiled from text maps (map blocks of .txt files in assets).
 * The size of a map is in the generated assets.h (ASSET_LEVEL_W, _H, _OBJECTS), so static arrays can be used directly:
 *     static uint16_t cells[ASSET_LEVEL_W * ASSET_LEVEL_H];
 *     static gw_map_object things[ASSET_LEVEL_OBJECTS];
 *     gw_map_load(ASSET_LEVEL, cells, ASSET_LEVEL_W * ASSET_LEVEL_H);
 *     gw_map_objects(ASSET_LEVEL, things, ASSET_LEVEL_OBJECTS);
 * The cells can be drawn directly with gw_draw_map / gw_draw_layer, and can be used for collision as cells of
 * gw_tilemap. */
#ifndef GW_KIT_MAP_H
#define GW_KIT_MAP_H

#include "../gw_api.h"
#include "../gwa.h"

GW_EXTERN_C_BEGIN

/* An object: a character marked as object in the text map (kind), and the column and row where it is. */
typedef gwa_map_object gw_map_object;

/* Number of columns and rows of the map; both are 0 if map is not a map asset. */
uint32_t gw_map_width(gw_handle map);
uint32_t gw_map_height(gw_handle map);
/* Read the cells into cells (at most max, stored row by row). Returns the number of cells; returns -1 and leaves cells
 * unchanged if map is not a map or the cells do not fit. */
int32_t gw_map_load(gw_handle map, uint16_t *cells, uint32_t max);
/* Read the objects into out (at most max, in row order). Returns how many were read, or -1 if map is not a map. */
int32_t gw_map_objects(gw_handle map, gw_map_object *out, uint32_t max);

GW_EXTERN_C_END

#endif
