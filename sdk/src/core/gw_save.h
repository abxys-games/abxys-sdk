/* Save data that survives a power loss. Each save slot has two copies, A and B; each copy is a header followed by the
 * data, and the header has a sequence number and a CRC.
 * Writing overwrites the older (or damaged) copy; reading takes the copy with the highest sequence number that passes
 * the check. So a power loss in the middle of a write loses at most that write, and the previous save data stays
 * intact.
 * Shared by the Host Runtime and the firmware; the caller provides the storage backend. */
#ifndef GW_SAVE_H
#define GW_SAVE_H

#include <stdint.h>

#define GW_SAVE_MAGIC 0x56535747u /* "GWSV" */
#define GW_SAVE_MAX   (64u * 1024u)

typedef struct gw_save_header {
    uint32_t magic;
    uint32_t seq;   /* goes up by one with every write */
    uint32_t len;   /* number of data bytes */
    uint32_t crc;   /* CRC-32 of the data */
} gw_save_header;

/* The storage backend. copy is 0 (A) or 1 (B).
 * read: reads len bytes at off and returns the number of bytes read; negative when this copy does not exist.
 * write: writes len bytes at off. When off is 0 it may first empty the copy (the desktop does) or overwrite in place
 * (the device does). Returns the number of bytes written, negative on error. */
typedef struct gw_save_io {
    void *ctx;
    int32_t (*read)(void *ctx, uint32_t copy, uint32_t off, void *buf, uint32_t len);
    int32_t (*write)(void *ctx, uint32_t copy, uint32_t off, const void *buf, uint32_t len);
} gw_save_io;

/* Reads the newest valid save data, at most len bytes. Returns the size of the save data in bytes (may be larger than
 * len), or -1 when there is no valid save data. */
int32_t gw_save_load(const gw_save_io *io, void *buf, uint32_t len);
/* Writes new save data and returns len; returns -1 when len is over GW_SAVE_MAX or the write fails. */
int32_t gw_save_store(const gw_save_io *io, const void *buf, uint32_t len);

#endif
