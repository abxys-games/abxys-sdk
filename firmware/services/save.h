/* Save service: each slot of each game has two files on the TF card, /saves/<game id>/slot-N.a and slot-N.b, with the
 * same file names as on the desktop (build/saves/slot-N.a, .b). The A/B logic is in sdk/src/core/gw_save.c.
 * Both files are extended as needed and then overwritten in place, never truncated, so writing does not change the
 * file allocation table. Every write is synced to the card at once. */
#ifndef GWGO_SAVE_H
#define GWGO_SAVE_H

#include <stdint.h>

/* Sets the current game; later reads and writes are under /saves/<game_id>/. Returns 0 on success. */
int save_select(const char *game_id);
/* This launch runs an unsigned package the player copied to the card: its save data and this game's
 * settings are kept separately, in a directory named '~' plus the id.
 * Reason: an unsigned package can claim any id, and even one that claims another game's id cannot touch
 * that game's save data. */
void save_own_copy(void);
const char *save_id(const char *game_id); /* the name used for save data and settings: the id, or '~' plus the id */
/* Uses any directory instead (replaying a recording uses its own, so the player's save data is not touched).
 * Returns 0 on success. */
int save_select_dir(const char *path);
/* Deletes both files of a slot in the current directory. */
void save_erase(uint32_t slot);
/* Same as the storage table of gw_api: returns the size of the save data in bytes (may be larger than len), or -1
 * when there is no valid save data. */
int32_t save_load(uint32_t slot, void *buf, uint32_t len);
/* Returns len on success, -1 on failure. */
int32_t save_store(uint32_t slot, const void *buf, uint32_t len);

/* Any pair of A/B files (".a" and ".b" are added to prefix); the system settings use them too.
 * Return values as above. */
int32_t save_load_files(const char *prefix, void *buf, uint32_t len);
int32_t save_store_files(const char *prefix, const void *buf, uint32_t len);

#endif
