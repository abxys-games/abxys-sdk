#include "runtime/pack.h"

#include <string.h>

#include "services/log.h"

#define WEAK __attribute__((weak))

static int plain_read(hal_file *f, uint32_t off, void *buf, uint32_t len)
{
    uint32_t n;
    return hal_file_seek(f, off) == 0 && hal_file_read(f, buf, len, &n) == 0 && n == len;
}

WEAK void pack_stop(void) {}

#if !HAL_SCALED_SCREEN /* only modern profile games have a digests section */

int pack_open(hal_file *f, const char **reason)
{
    (void)f;
    (void)reason;
    return 0;
}
void pack_close(void) {}
int pack_checked(void) { return 0; }
int pack_read(hal_file *f, uint32_t off, void *buf, uint32_t len) { return plain_read(f, off, buf, len); }
void pack_ahead(hal_file *f, uint32_t off)
{
    (void)f;
    (void)off;
}
int pack_bad(void) { return 0; }

#else

WEAK int pack_sha_start(int i)
{
    (void)i;
    return -1;
}
WEAK void pack_sha_add(int i, const void *data, uint32_t len)
{
    (void)i;
    (void)data;
    (void)len;
}
WEAK void pack_sha_end(int i, uint8_t out[GWP_DIGEST_SIZE])
{
    (void)i;
    memset(out, 0, GWP_DIGEST_SIZE);
}

static uint32_t align_up(uint32_t v, uint32_t to) { return (v + to - 1u) / to * to; }

uint32_t pack_head_size(const uint8_t *start)
{
    gwp_header h;
    gwp_section s;
    memcpy(&h, start, sizeof(h));
    memcpy(&s, start + sizeof(h), sizeof(s));
    if (h.magic != GWP_MAGIC || h.section_offset != sizeof(h) || h.section_count == 0 || s.type != GWP_SECTION_DIGESTS) {
        return 0;
    }
    if (s.offset >= PACK_HEAD_MAX || s.size > PACK_HEAD_MAX - s.offset || s.offset < PACK_PROBE) {
        return UINT32_MAX;
    }
    return s.offset + s.size;
}

void pack_block(const pack_layout *l, uint32_t k, uint32_t *from, uint32_t *to)
{
    uint32_t a = k * GWP_DIGEST_BLOCK, b = a + GWP_DIGEST_BLOCK;
    *from = a > l->head ? a : l->head;
    *to = b < l->tail ? b : l->tail;
    if (*from > *to) {
        *from = *to;
    }
}

const char *pack_check_head(const uint8_t *head, uint32_t head_size, uint32_t size, pack_layout *out)
{
    static const uint8_t zero[GWP_DIGEST_SIZE];
    gwp_header h;
    gwp_section s, last;
    gwp_digests d;
    if (head_size < PACK_PROBE || pack_head_size(head) != head_size || size > PACK_MAX_SIZE || head_size > size) {
        return "the digests section is damaged";
    }
    memcpy(&h, head, sizeof(h));
    if (h.abi_major < 2u || (h.abi_major == 2u && h.abi_minor < GWP_DIGESTS_ABI_MINOR)) {
        return "a package with a digests section must ask for ABI 2.18 or later";
    }
    if (h.section_count < 2u || h.section_count > PACK_SECTIONS) {
        return "the section directory is damaged";
    }
    const uint8_t *dir = head + sizeof(h);
    const uint32_t dir_end = (uint32_t)(sizeof(h) + h.section_count * sizeof(s));
    memcpy(&s, dir, sizeof(s));
    if (s.profile != GW_PROFILE_ANY || s.offset != align_up(dir_end, GWP_SECTION_ALIGN) || s.size < sizeof(d)) {
        return "the digests section is in the wrong place";
    }
    memcpy(&last, dir + (h.section_count - 1u) * sizeof(last), sizeof(last));
    if (last.type != GWP_SECTION_SIGNATURE || last.size != sizeof(gwp_signature) || last.crc32 != 0 ||
        last.offset % GWP_DIGESTS_TAIL_ALIGN != 0 || last.offset < head_size || last.offset > size ||
        size - last.offset != sizeof(gwp_signature)) {
        return "the signature section is in the wrong place";
    }
    const uint32_t tail = last.offset, blocks = align_up(tail, GWP_DIGEST_BLOCK) / GWP_DIGEST_BLOCK;
    memcpy(&d, head + s.offset, sizeof(d));
    if (d.block_size != GWP_DIGEST_BLOCK || d.block_count != blocks || s.size != sizeof(d) + blocks * GWP_DIGEST_SIZE) {
        return "the digests do not cover the package";
    }
    for (uint32_t i = 0; i < sizeof(d.reserved) / sizeof(d.reserved[0]); i++) {
        if (d.reserved[i] != 0) {
            return "the digests section is damaged";
        }
    }
    for (uint32_t i = 1; i + 1u < h.section_count; i++) {
        gwp_section a, b;
        memcpy(&a, dir + i * sizeof(a), sizeof(a));
        if (a.type == GWP_SECTION_DIGESTS || a.type == GWP_SECTION_SIGNATURE || a.offset < head_size || a.offset > tail ||
            a.size > tail - a.offset) {
            return "a section is in the wrong place";
        }
        for (uint32_t k = 1; k < i; k++) {
            memcpy(&b, dir + k * sizeof(b), sizeof(b));
            if (a.size != 0 && b.size != 0 && a.offset < b.offset + b.size && b.offset < a.offset + a.size) {
                return "two sections overlap";
            }
        }
    }
    out->size = size;
    out->head = head_size;
    out->tail = tail;
    out->blocks = blocks;
    out->digests = head + s.offset + sizeof(d);
    for (uint32_t k = 0; k < blocks && (k + 1u) * GWP_DIGEST_BLOCK <= head_size; k++) {
        if (memcmp(out->digests + k * GWP_DIGEST_SIZE, zero, sizeof(zero)) != 0) {
            return "the digests section is damaged";
        }
    }
    return 0;
}

const char *pack_check_tail(const gwp_signature *s)
{
    if (s->algorithm != GWP_SIG_NONE && s->algorithm != GWP_SIG_ECDSA_P256) {
        return "unknown signature algorithm";
    }
    for (uint32_t i = 0; i < sizeof(s->reserved); i++) {
        if (s->reserved[i] != 0) {
            return "the signature section is damaged";
        }
    }
    return 0;
}

/* The package of the running game. Only the main thread reads it. */
static struct {
    int checked, bad;
    pack_layout l;
    uint8_t head[PACK_HEAD_MAX];
    uint8_t good[PACK_MAX_BLOCKS / 8u]; /* one bit per block that has been checked */
    uint8_t block[GWP_DIGEST_BLOCK];
    uint32_t ahead, ahead_at; /* the block pack_ahead is in the middle of (blocks when none), and how far it is */
} game;

enum { SHA_READ, SHA_AHEAD };

static int is_good(uint32_t k) { return game.good[k / 8u] >> (k % 8u) & 1; }

/* The digest in computation i is the one of block k. */
static int matches(int i, uint32_t k)
{
    uint8_t sum[GWP_DIGEST_SIZE];
    pack_sha_end(i, sum);
    if (memcmp(sum, game.l.digests + k * GWP_DIGEST_SIZE, sizeof(sum)) != 0) {
        log_printf("pack: block %u does not match its digest\n", (unsigned)k);
        game.bad = 1;
        return 0;
    }
    game.good[k / 8u] |= (uint8_t)(1u << (k % 8u));
    return 1;
}

void pack_close(void)
{
    game.checked = game.bad = 0;
}

int pack_open(hal_file *f, const char **reason)
{
    pack_close();
    const uint32_t size = hal_file_size(f);
    if (size < PACK_PROBE || !plain_read(f, 0, game.head, PACK_PROBE)) {
        return 0; /* the loader says what is wrong with it */
    }
    const uint32_t head = pack_head_size(game.head);
    if (head == 0) {
        return 0;
    }
    *reason = "the digests section is damaged";
    if (head > sizeof(game.head) || head > size) {
        return -1;
    }
    if (!plain_read(f, 0, game.head, head)) {
        *reason = "cannot read the digests section";
        return -1;
    }
    const char *wrong = pack_check_head(game.head, head, size, &game.l);
    gwp_signature tail;
    if (wrong == 0) {
        wrong = plain_read(f, game.l.tail, &tail, sizeof(tail)) ? pack_check_tail(&tail) : "cannot read the signature section";
    }
    if (wrong != 0) {
        *reason = wrong;
        return -1;
    }
    if (pack_sha_start(SHA_READ) != 0) {
        *reason = "this system cannot check packages with a digests section";
        return -1;
    }
    memset(game.good, 0, sizeof(game.good));
    game.ahead = game.l.blocks;
    game.checked = 1;
    return 0;
}

int pack_checked(void) { return game.checked; }
int pack_bad(void) { return game.bad; }

void pack_content(uint8_t out[GWP_DIGEST_SIZE])
{
    (void)pack_sha_start(SHA_READ);
    pack_sha_add(SHA_READ, PACK_MESSAGE, sizeof(PACK_MESSAGE) - 1u);
    pack_sha_add(SHA_READ, game.head, game.l.head);
    pack_sha_end(SHA_READ, out);
}

/* Reads [off, off + len), which is inside the bytes of block k, [from, to). */
static int read_block(hal_file *f, uint32_t k, uint32_t from, uint32_t to, uint32_t off, uint8_t *buf, uint32_t len)
{
    const int whole = off == from && len == to - from;
    uint8_t *into = whole ? buf : game.block;
    if (!plain_read(f, from, into, to - from)) {
        return 0;
    }
    (void)pack_sha_start(SHA_READ);
    pack_sha_add(SHA_READ, into, to - from);
    if (!matches(SHA_READ, k)) {
        return 0;
    }
    if (!whole) {
        memcpy(buf, game.block + (off - from), len);
    }
    return 1;
}

int pack_read(hal_file *f, uint32_t off, void *buf, uint32_t len)
{
    if (!game.checked) {
        return plain_read(f, off, buf, len);
    }
    if (game.bad || off > game.l.tail || len > game.l.tail - off) {
        return 0;
    }
    uint8_t *p = buf;
    if (off < game.l.head) { /* the head was read once and checked: never read it from the card again */
        uint32_t n = game.l.head - off < len ? game.l.head - off : len;
        memcpy(p, game.head + off, n);
        p += n;
        off += n;
        len -= n;
    }
    while (len != 0) {
        const uint32_t k = off / GWP_DIGEST_BLOCK;
        uint32_t from, to;
        pack_block(&game.l, k, &from, &to);
        if (is_good(k)) { /* blocks that were checked: read as many as there are in a row at once */
            uint32_t end = to;
            for (uint32_t i = k + 1u; end < off + len && i < game.l.blocks && is_good(i); i++) {
                pack_block(&game.l, i, &from, &end);
            }
            uint32_t n = end - off < len ? end - off : len;
            if (!plain_read(f, off, p, n)) {
                return 0;
            }
            p += n;
            off += n;
            len -= n;
            continue;
        }
        uint32_t n = to - off < len ? to - off : len;
        if (!read_block(f, k, from, to, off, p, n)) {
            return 0;
        }
        p += n;
        off += n;
        len -= n;
    }
    return 1;
}

void pack_ahead(hal_file *f, uint32_t off)
{
    static uint8_t step[PACK_STEP];
    if (!game.checked || game.bad || off < game.l.head || off >= game.l.tail) {
        return;
    }
    uint32_t k = off / GWP_DIGEST_BLOCK, from, to;
    if (is_good(k) && ++k >= game.l.blocks) {
        return;
    }
    if (is_good(k)) {
        return;
    }
    pack_block(&game.l, k, &from, &to);
    if (game.ahead != k) {
        game.ahead = k;
        game.ahead_at = from;
        (void)pack_sha_start(SHA_AHEAD);
    }
    uint32_t n = to - game.ahead_at < sizeof(step) ? to - game.ahead_at : (uint32_t)sizeof(step);
    if (!plain_read(f, game.ahead_at, step, n)) {
        game.ahead = game.l.blocks; /* the read that needs it will say so */
        return;
    }
    pack_sha_add(SHA_AHEAD, step, n);
    game.ahead_at += n;
    if (game.ahead_at == to) {
        (void)matches(SHA_AHEAD, k);
        game.ahead = game.l.blocks;
    }
}

#endif
