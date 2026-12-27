#include "gw_save.h"

#include "gw_crc32.h"

/* Checks one copy of the save data; when it is valid, fills in h and returns 1. */
static int check_copy(const gw_save_io *io, uint32_t copy, gw_save_header *h)
{
    if (io->read(io->ctx, copy, 0, h, sizeof(*h)) != (int32_t)sizeof(*h) || h->magic != GW_SAVE_MAGIC ||
        h->len > GW_SAVE_MAX) {
        return 0;
    }
    uint8_t chunk[256];
    uint32_t crc = 0;
    for (uint32_t off = 0; off < h->len; off += sizeof(chunk)) {
        uint32_t n = h->len - off < sizeof(chunk) ? h->len - off : (uint32_t)sizeof(chunk);
        if (io->read(io->ctx, copy, (uint32_t)sizeof(*h) + off, chunk, n) != (int32_t)n) {
            return 0;
        }
        crc = gw_crc32_update(crc, chunk, n);
    }
    return crc == h->crc;
}

/* Returns the number of the newest valid copy, or -1 when there is none. */
static int newest(const gw_save_io *io, gw_save_header *best)
{
    gw_save_header h[2];
    int ok0 = check_copy(io, 0, &h[0]), ok1 = check_copy(io, 1, &h[1]);
    int pick = -1;
    if (ok0 && ok1) {
        /* Sequence numbers are compared with wraparound: the difference is taken as a signed number. */
        pick = (int32_t)(h[1].seq - h[0].seq) > 0 ? 1 : 0;
    } else if (ok0) {
        pick = 0;
    } else if (ok1) {
        pick = 1;
    }
    if (pick >= 0) {
        *best = h[pick];
    }
    return pick;
}

int32_t gw_save_load(const gw_save_io *io, void *buf, uint32_t len)
{
    gw_save_header h;
    int copy = newest(io, &h);
    if (copy < 0) {
        return -1;
    }
    uint32_t n = h.len < len ? h.len : len;
    if (n != 0 && io->read(io->ctx, (uint32_t)copy, (uint32_t)sizeof(h), buf, n) != (int32_t)n) {
        return -1;
    }
    return (int32_t)h.len;
}

int32_t gw_save_store(const gw_save_io *io, const void *buf, uint32_t len)
{
    if (len > GW_SAVE_MAX || (buf == 0 && len != 0)) {
        return -1;
    }
    gw_save_header cur;
    int copy = newest(io, &cur);
    gw_save_header h = {GW_SAVE_MAGIC, copy < 0 ? 1u : cur.seq + 1u, len, gw_crc32_update(0, buf, len)};
    uint32_t target = copy == 0 ? 1u : 0u; /* overwrite the other copy; when neither is valid, write A */
    if (io->write(io->ctx, target, 0, &h, sizeof(h)) != (int32_t)sizeof(h)) {
        return -1;
    }
    if (len != 0 && io->write(io->ctx, target, (uint32_t)sizeof(h), buf, len) != (int32_t)len) {
        return -1;
    }
    return (int32_t)len;
}
