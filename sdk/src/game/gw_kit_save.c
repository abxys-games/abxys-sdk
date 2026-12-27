/* Kit: save data with a version number (see gw/kit/save.h). */
#include "gw/gw.h"

#include <string.h>

int32_t gw_save_read(uint32_t slot, void *data, uint32_t size, uint32_t version, gw_save_upgrade upgrade)
{
    gw_save_tag tag;
    if (data == NULL || size < sizeof(tag)) {
        return GW_SAVE_BAD;
    }
    /* First read only the tag at the start (the system can read just the first bytes of the save data); read
     * everything once it checks out */
    int32_t n = gw_load(slot, &tag, sizeof(tag));
    if (n <= 0) {
        return GW_SAVE_NONE;
    }
    if (n < (int32_t)sizeof(tag) || tag.magic != GW_SAVE_TAG_MAGIC || tag.version == 0 || tag.version > version ||
        tag.size < sizeof(tag) || tag.size > size) {
        return GW_SAVE_BAD;
    }
    if (tag.version < version && upgrade == NULL) {
        return GW_SAVE_BAD;
    }
    memset(data, 0, size);
    if (gw_load(slot, data, tag.size) != (int32_t)tag.size) {
        return GW_SAVE_BAD;
    }
    gw_save_tag *t = (gw_save_tag *)data;
    if (tag.version < version) {
        if (upgrade(data, size, tag.version) != 0) {
            return GW_SAVE_BAD;
        }
        t->version = (uint16_t)version;
        t->size = size;
        return GW_SAVE_UPGRADED;
    }
    return GW_SAVE_LOADED;
}

int32_t gw_save_write(uint32_t slot, void *data, uint32_t size, uint32_t version)
{
    if (data == NULL || size < sizeof(gw_save_tag) || version == 0 || version > 0xFFFFu) {
        return -1;
    }
    gw_save_tag *t = (gw_save_tag *)data;
    t->magic = GW_SAVE_TAG_MAGIC;
    t->version = (uint16_t)version;
    t->reserved = 0;
    t->size = size;
    return gw_save(slot, data, size);
}
