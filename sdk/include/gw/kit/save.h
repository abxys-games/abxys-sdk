/* Kit, save data with a version number: the struct that is saved starts with a gw_save_tag. Its version is checked when
 * reading, and save data of an older version is given to the game's upgrade function to be changed into the new one.
 *     typedef struct save { gw_save_tag tag; int32_t best; uint8_t sound; } save;   // version 2 added sound
 *     static int upgrade(void *data, uint32_t size, uint32_t from) {
 *         if (from == 1) ((save *)data)->sound = 1;
 *         return 0;
 *     }
 *     static save s;
 *     if (gw_save_read(0, &s, sizeof(s), 2, upgrade) <= 0) { use the defaults }
 *     gw_save_write(0, &s, sizeof(s), 2);
 * The system takes care of power loss and checksums (gw_save); this is only about versions. */
#ifndef GW_KIT_SAVE_H
#define GW_KIT_SAVE_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

#define GW_SAVE_TAG_MAGIC 0x56535747u /* "GWSV" */

typedef struct gw_save_tag {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t size;               /* Size of the struct when it was written */
} gw_save_tag;

/* Results of gw_save_read */
#define GW_SAVE_NONE     0  /* No save data: data is unchanged */
#define GW_SAVE_LOADED   1  /* Read save data of the current version */
#define GW_SAVE_UPGRADED 2  /* Read save data of an older version and upgraded it */
#define GW_SAVE_BAD      (-1) /* Not in this format, a newer version than the game's, or the upgrade failed: the content
                               * of data must not be used */

/* Upgrade function: data holds the content of the old version (its size when written is in the gw_save_tag at the
 * start, and the rest is filled with 0), size is the size of the current struct; change data into the current version
 * and return 0 on success. */
typedef int (*gw_save_upgrade)(void *data, uint32_t size, uint32_t from_version);

/* data is a struct that starts with a gw_save_tag (size bytes), version is the current save version of the game (from
 * 1).
 * Calls upgrade for save data of an older version (if upgrade is NULL, old save data counts as GW_SAVE_BAD). */
int32_t gw_save_read(uint32_t slot, void *data, uint32_t size, uint32_t version, gw_save_upgrade upgrade);
/* Fills in the gw_save_tag at the start and saves; returns the number of bytes written, or a negative number on
 * failure. */
int32_t gw_save_write(uint32_t slot, void *data, uint32_t size, uint32_t version);

GW_EXTERN_C_END

#endif
