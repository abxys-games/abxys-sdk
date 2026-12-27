/* Kit: maps (see gw/kit/map.h). */
#include "gw/gw.h"

static int header(gw_handle map, gwa_map *h)
{
    return gw->assets->read(map, 0, h, sizeof(*h)) == (int32_t)sizeof(*h) && h->magic == GWA_MAP_MAGIC;
}

uint32_t gw_map_width(gw_handle map)
{
    gwa_map h;
    return header(map, &h) ? h.width : 0u;
}

uint32_t gw_map_height(gw_handle map)
{
    gwa_map h;
    return header(map, &h) ? h.height : 0u;
}

int32_t gw_map_load(gw_handle map, uint16_t *cells, uint32_t max)
{
    gwa_map h;
    if (cells == NULL || !header(map, &h)) {
        return -1;
    }
    uint32_t n = (uint32_t)h.width * h.height;
    if (n > max || gw->assets->read(map, sizeof(h), cells, n * 2u) != (int32_t)(n * 2u)) {
        return -1;
    }
    return (int32_t)n;
}

int32_t gw_map_objects(gw_handle map, gw_map_object *out, uint32_t max)
{
    gwa_map h;
    if (!header(map, &h)) {
        return -1;
    }
    uint32_t n = h.objects < max ? h.objects : max;
    if (n == 0) {
        return 0;
    }
    if (out == NULL) {
        return -1;
    }
    uint32_t at = (uint32_t)sizeof(h) + (uint32_t)h.width * h.height * 2u;
    if (gw->assets->read(map, at, out, n * (uint32_t)sizeof(gw_map_object)) != (int32_t)(n * sizeof(gw_map_object))) {
        return -1;
    }
    return (int32_t)n;
}
