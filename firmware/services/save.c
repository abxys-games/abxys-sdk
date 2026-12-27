#include "services/save.h"

#include "gw/gwp.h"
#include "gw_save.h"
#include "hal/hal.h"
#include "services/log.h"

#include <string.h>

static char dir[7 + 1 + GWP_ID_LEN]; /* "/saves/<id>" or "/saves/~<id>" */
static size_t dir_len;
static hal_file file;

static int own_copy;

void save_own_copy(void)
{
    own_copy = 1;
}

const char *save_id(const char *game_id)
{
    static char own[1 + GWP_ID_LEN]; /* '~' plus the game id */
    if (!own_copy) {
        return game_id;
    }
    log_format(own, sizeof(own), "~%s", game_id);
    return own;
}

int save_select(const char *game_id)
{
    game_id = save_id(game_id);
    size_t n = strlen(game_id);
    dir[0] = '\0';
    if (n == 0 || n + sizeof("/saves/") > sizeof(dir)) {
        return -1;
    }
    int r = hal_mkdir("/saves");
    if (r != 0 && r != HAL_ERR_EXIST) {
        return -1;
    }
    memcpy(dir, "/saves/", 7);
    memcpy(dir + 7, game_id, n + 1);
    r = hal_mkdir(dir);
    if (r != 0 && r != HAL_ERR_EXIST) {
        dir[0] = '\0';
        return -1;
    }
    dir_len = 7 + n;
    return 0;
}

int save_select_dir(const char *path)
{
    size_t n = strlen(path);
    if (n == 0 || n + 1 > sizeof(dir)) {
        dir[0] = '\0';
        return -1;
    }
    memcpy(dir, path, n + 1);
    dir_len = n;
    return 0;
}

/* The common prefix of a pair of A/B files; ".a" or ".b" is added to it. */
typedef struct {
    char path[sizeof(dir) + 24];
    size_t len;
} ab_files;

static const char *copy_path(ab_files *f, uint32_t copy)
{
    f->path[f->len] = '.';
    f->path[f->len + 1] = copy ? 'b' : 'a';
    f->path[f->len + 2] = '\0';
    return f->path;
}

static int32_t io_read(void *ctx, uint32_t copy, uint32_t off, void *buf, uint32_t len)
{
    if (hal_file_open(&file, copy_path(ctx, copy), HAL_OPEN_READ) != 0) {
        return -1;
    }
    uint32_t got = 0;
    int r = hal_file_seek(&file, off);
    if (r == 0) {
        r = hal_file_read(&file, buf, len, &got);
    }
    hal_file_close(&file);
    return r == 0 ? (int32_t)got : -1;
}

/* Overwrites in place: the file is only extended when it is too short (extending changes the file allocation table
 * and only happens the first time the save data grows); after that, writes only change data sectors. The file is
 * closed right after writing (closing syncs it). gw_save_store writes the header first and then the data, so a power
 * loss can at most make this copy fail its check. */
static int32_t io_write(void *ctx, uint32_t copy, uint32_t off, const void *buf, uint32_t len)
{
    if (hal_file_open(&file, copy_path(ctx, copy), HAL_OPEN_UPDATE) != 0) {
        return -1;
    }
    uint32_t done = 0;
    int r = hal_file_seek(&file, off);
    if (r == 0) {
        r = hal_file_write(&file, buf, len, &done);
    }
    int c = hal_file_close(&file);
    return r == 0 && c == 0 && done == len ? (int32_t)len : -1;
}

static int set_prefix(ab_files *f, const char *prefix)
{
    f->len = strlen(prefix);
    if (f->len + 3 > sizeof(f->path)) {
        return -1;
    }
    memcpy(f->path, prefix, f->len);
    return 0;
}

int32_t save_load_files(const char *prefix, void *buf, uint32_t len)
{
    ab_files f;
    gw_save_io io = {&f, io_read, io_write};
    return set_prefix(&f, prefix) == 0 ? gw_save_load(&io, buf, len) : -1;
}

int32_t save_store_files(const char *prefix, const void *buf, uint32_t len)
{
    ab_files f;
    gw_save_io io = {&f, io_read, io_write};
    return set_prefix(&f, prefix) == 0 ? gw_save_store(&io, buf, len) : -1;
}

/* "<dir>/slot-<decimal number>". */
static void slot_prefix(char *out, uint32_t slot)
{
    char digits[10];
    int k = 0;
    do {
        digits[k++] = (char)('0' + slot % 10u);
        slot /= 10u;
    } while (slot != 0);
    char *p = out;
    memcpy(p, dir, dir_len);
    p += dir_len;
    memcpy(p, "/slot-", 6);
    p += 6;
    while (k > 0) {
        *p++ = digits[--k];
    }
    *p = '\0';
}

int32_t save_load(uint32_t slot, void *buf, uint32_t len)
{
    if (dir[0] == '\0') {
        return -1;
    }
    char prefix[sizeof(dir) + 18];
    slot_prefix(prefix, slot);
    return save_load_files(prefix, buf, len);
}

int32_t save_store(uint32_t slot, const void *buf, uint32_t len)
{
    if (dir[0] == '\0') {
        return -1;
    }
    char prefix[sizeof(dir) + 18];
    slot_prefix(prefix, slot);
    return save_store_files(prefix, buf, len);
}

void save_erase(uint32_t slot)
{
    char path[sizeof(dir) + 24];
    if (dir[0] == '\0' || slot > 4) { /* slot 4 belongs to the system: records (runtime/records.h) */
        return;
    }
    slot_prefix(path, slot);
    size_t n = strlen(path);
    path[n] = '.';
    path[n + 2] = '\0';
    path[n + 1] = 'a';
    (void)hal_remove(path);
    path[n + 1] = 'b';
    (void)hal_remove(path);
}
