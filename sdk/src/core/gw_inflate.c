#include "gw_inflate.h"

#include <string.h>

#define IN_SIZE   16384u
#define FAST_BITS 10u
#define MAX_BITS  15u

/* A Huffman table: codes of up to 10 bits are looked up in fast (symbol << 4 | length, 0 for none), longer ones bit by bit. */
typedef struct {
    uint16_t fast[1u << FAST_BITS];
    uint16_t count[MAX_BITS + 1];
    uint16_t symbol[288];
} huff_t;

/* Static, because a game declares at most 32 KB of stack */
static struct {
    huff_t lit, dist;
    uint8_t in[IN_SIZE];
    uint8_t row[GWZ_MAX_WIDTH * 4u];
    gwz_read_fn read;
    void *ctx;
    uint32_t base, left; /* where the next block starts, and how much is still unread */
    uint32_t at, have;   /* position in in[], and how many bytes it holds */
    uint64_t bits;
    uint32_t nbits, over; /* over: zero bytes added after the end of the input */
    int bad;
} z;

/* Fills up to more than 48 bits. Past the end of the input it adds zeros; how many are left tells whether data was cut off. */
static void refill(void)
{
    while (z.nbits <= 48u) {
        if (z.at == z.have) {
            uint32_t n = z.left < IN_SIZE ? z.left : IN_SIZE;
            if (n == 0 || z.bad) {
                z.over++;
                z.nbits += 8u;
                continue;
            }
            if (!z.read(z.ctx, z.base, z.in, n)) {
                z.bad = 1;
                continue;
            }
            z.base += n;
            z.left -= n;
            z.at = 0;
            z.have = n;
        }
        z.bits |= (uint64_t)z.in[z.at++] << z.nbits;
        z.nbits += 8u;
    }
}

static uint32_t take(uint32_t n)
{
    uint32_t v = (uint32_t)(z.bits & ((1ull << n) - 1u));
    z.bits >>= n;
    z.nbits -= n;
    return v;
}

/* More bits were used than the input had, so it was cut off. */
static int truncated(void) { return z.bad || z.over * 8u > z.nbits; }

static uint32_t reversed(uint32_t code, uint32_t len)
{
    uint32_t r = 0;
    for (uint32_t i = 0; i < len; i++) {
        r = r << 1 | (code >> i & 1u);
    }
    return r;
}

/* Builds a table from code lengths. Over-subscribed codes are invalid; the only incomplete one allowed is that of RFC 1951: a
 * single code of length 1 (or no code at all). */
static int build(huff_t *h, const uint8_t *len, uint32_t n)
{
    uint16_t offs[MAX_BITS + 2];
    memset(h->fast, 0, sizeof(h->fast));
    memset(h->count, 0, sizeof(h->count));
    for (uint32_t i = 0; i < n; i++) {
        h->count[len[i]]++;
    }
    uint32_t used = n - h->count[0];
    h->count[0] = 0;
    int32_t room = 1;
    offs[1] = 0;
    for (uint32_t b = 1; b <= MAX_BITS; b++) {
        room = room * 2 - (int32_t)h->count[b];
        if (room < 0) {
            return 0;
        }
        offs[b + 1] = (uint16_t)(offs[b] + h->count[b]);
    }
    if (room > 0 && !(used == 0 || (used == 1 && h->count[1] == 1))) {
        return 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (len[i] != 0) {
            h->symbol[offs[len[i]]++] = (uint16_t)i;
        }
    }
    uint32_t code = 0, k = 0;
    for (uint32_t b = 1; b <= FAST_BITS; b++, code <<= 1) {
        for (uint32_t i = 0; i < h->count[b]; i++, code++, k++) {
            for (uint32_t f = reversed(code, b); f < 1u << FAST_BITS; f += 1u << b) {
                h->fast[f] = (uint16_t)(h->symbol[k] << 4 | b);
            }
        }
    }
    return 1;
}

/* Takes one symbol; 0xFFFF when there is no such code. Needs at least 15 bits on entry. */
static uint32_t decode(const huff_t *h)
{
    uint32_t e = h->fast[z.bits & ((1u << FAST_BITS) - 1u)];
    if (e != 0) {
        z.bits >>= e & 15u;
        z.nbits -= e & 15u;
        return e >> 4;
    }
    uint32_t code = 0, first = 0, index = 0;
    for (uint32_t b = 1; b <= MAX_BITS; b++) {
        code |= (uint32_t)(z.bits >> (b - 1u)) & 1u;
        uint32_t n = h->count[b];
        if (code < first + n) {
            z.bits >>= b;
            z.nbits -= b;
            return h->symbol[index + code - first];
        }
        index += n;
        first = (first + n) << 1;
        code <<= 1;
    }
    return 0xFFFFu;
}

static const uint16_t LEN_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DIST_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int dynamic_tables(void)
{
    static const uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t len[286 + 30];
    refill();
    uint32_t nlit = take(5) + 257u, ndist = take(5) + 1u, ncode = take(4) + 4u, n = 0;
    if (nlit > 286u || ndist > 30u) {
        return 0;
    }
    memset(len, 0, 19);
    for (uint32_t i = 0; i < ncode; i++) {
        refill();
        len[ORDER[i]] = (uint8_t)take(3);
    }
    if (!build(&z.lit, len, 19)) {
        return 0;
    }
    while (n < nlit + ndist) {
        refill();
        uint32_t s = decode(&z.lit), rep, v = 0;
        if (s < 16u) {
            len[n++] = (uint8_t)s;
            continue;
        }
        if (s == 16u) {
            if (n == 0) {
                return 0;
            }
            v = len[n - 1];
            rep = take(2) + 3u;
        } else if (s == 17u) {
            rep = take(3) + 3u;
        } else if (s == 18u) {
            rep = take(7) + 11u;
        } else {
            return 0;
        }
        if (n + rep > nlit + ndist || truncated()) {
            return 0;
        }
        memset(len + n, (int)v, rep);
        n += rep;
    }
    /* there must be an end-of-block code */
    return len[256] != 0 && build(&z.dist, len + nlit, ndist) && build(&z.lit, len, nlit);
}

static void fixed_tables(void)
{
    uint8_t len[288];
    memset(len, 8, 144);
    memset(len + 144, 9, 112);
    memset(len + 256, 7, 24);
    memset(len + 280, 8, 8);
    build(&z.lit, len, 288);
    memset(len, 5, 32); /* 30 and 31 never occur; decoding one means damaged data */
    build(&z.dist, len, 32);
}

/* Fast path for runs of literals: state in local variables, 8 bytes refilled at a time, up to 4 literals per refill. It runs only
 * while input and output have room to spare, and stops at anything else (a length, end of block, a long code) for the general
 * path to handle. Full-screen pictures are mostly literals, so this halves the time. Returns the new output position. */
static uint32_t literals(uint8_t *dst, uint32_t out, uint32_t dst_size)
{
    uint64_t bits = z.bits;
    uint32_t nbits = z.nbits, at = z.at, have = z.have, e = 1;
    while (e != 0 && have - at >= 8u && dst_size - out >= 4u) {
        uint64_t more; /* all supported platforms are little-endian */
        memcpy(&more, z.in + at, 8);
        bits |= more << nbits;
        at += (63u - nbits) >> 3;
        nbits |= 56u; /* now 56 to 63 bits; 4 literals use at most 40 */
        for (uint32_t i = 0; i < 4u; i++) {
            e = z.lit.fast[bits & ((1u << FAST_BITS) - 1u)];
            if (e == 0 || e >= 256u << 4) {
                e = 0;
                break;
            }
            dst[out++] = (uint8_t)(e >> 4);
            bits >>= e & 15u;
            nbits -= e & 15u;
        }
    }
    z.bits = bits & ((1ull << nbits) - 1u); /* clear the extra bits read: refill ORs into them */
    z.nbits = nbits;
    z.at = at;
    return out;
}

int gwz_inflate(gwz_read_fn read, void *ctx, uint32_t size, uint8_t *dst, uint32_t dst_size)
{
    uint32_t out = 0, last = 0;
    z.read = read;
    z.ctx = ctx;
    z.base = z.at = z.have = z.nbits = z.over = 0;
    z.left = size;
    z.bits = 0;
    z.bad = 0;
    while (!last) {
        refill();
        last = take(1);
        uint32_t type = take(2);
        if (type == 0) { /* stored block */
            (void)take(z.nbits & 7u);
            uint32_t n = take(16), inv = take(16);
            if ((n ^ inv) != 0xFFFFu || n > dst_size - out || truncated()) {
                return 0;
            }
            while (n > 0) {
                refill();
                dst[out++] = (uint8_t)take(8);
                n--;
            }
            if (truncated()) {
                return 0;
            }
            continue;
        }
        if (type == 1u) {
            fixed_tables();
        } else if (type != 2u || !dynamic_tables()) {
            return 0;
        }
        for (;;) {
            out = literals(dst, out, dst_size);
            refill(); /* a length and a distance take at most 48 bits */
            uint32_t s = decode(&z.lit);
            if (s < 256u) {
                if (out == dst_size) {
                    return 0;
                }
                dst[out++] = (uint8_t)s;
                continue;
            }
            if (s == 256u) {
                break;
            }
            s -= 257u;
            if (s >= 29u || truncated()) {
                return 0;
            }
            uint32_t n = LEN_BASE[s] + take(LEN_EXTRA[s]), d = decode(&z.dist);
            if (d >= 30u) {
                return 0;
            }
            d = DIST_BASE[d] + take(DIST_EXTRA[d]);
            if (d > out || n > dst_size - out) {
                return 0;
            }
            uint8_t *to = dst + out;
            const uint8_t *from = to - d;
            out += n;
            if (d >= n) {
                memcpy(to, from, n);
            } else {
                while (n-- > 0) {
                    *to++ = *from++;
                }
            }
        }
        if (truncated()) {
            return 0;
        }
    }
    /* The output is exactly full and the input exactly used up (spare bits in the last byte do not matter) */
    return out == dst_size && !truncated() && z.left == 0 && z.at == z.have && z.nbits - z.over * 8u < 8u;
}

typedef struct {
    gwz_read_fn read;
    void *ctx;
    uint32_t skip;
} shifted_t;

static int read_shifted(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    const shifted_t *s = ctx;
    return s->read(s->ctx, s->skip + off, buf, len);
}

static uint32_t distance(int32_t a, int32_t b) { return (uint32_t)(a > b ? a - b : b - a); }

/* One row: puts the four separately stored channels back together and undoes the filter. prev is the row above, unfiltered but
 * with green not yet added back (see gwz_image). */
static void unfilter(uint8_t *row, const uint8_t *prev, uint32_t width, uint32_t filter)
{
    const uint8_t *in = z.row;
    uint32_t n = width * 4u;
    memcpy(z.row, row, n);
    for (uint32_t x = 0; x < width; x++) {
        row[4u * x] = in[x];
        row[4u * x + 1u] = in[width + x];
        row[4u * x + 2u] = in[2u * width + x];
        row[4u * x + 3u] = in[3u * width + x];
    }
    switch (filter) {
    case 1:
        for (uint32_t i = 4; i < n; i++) {
            row[i] = (uint8_t)(row[i] + row[i - 4u]);
        }
        break;
    case 2:
        for (uint32_t i = 0; i < n; i++) {
            row[i] = (uint8_t)(row[i] + prev[i]);
        }
        break;
    case 3:
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = i >= 4u ? row[i - 4u] : 0u;
            row[i] = (uint8_t)(row[i] + (a + prev[i]) / 2u);
        }
        break;
    case 4:
        for (uint32_t i = 0; i < n; i++) {
            int32_t a = i >= 4u ? row[i - 4u] : 0, b = prev[i], c = i >= 4u ? prev[i - 4u] : 0, p = a + b - c;
            uint32_t pa = distance(p, a), pb = distance(p, b), pc = distance(p, c);
            row[i] = (uint8_t)(row[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
        }
        break;
    default: break;
    }
}

int gwz_image(gwz_read_fn read, void *ctx, uint32_t size, uint8_t *dst, uint32_t width, uint32_t rows)
{
    static const uint8_t zero[GWZ_MAX_WIDTH * 4u];
    uint8_t filters[256];
    uint64_t need = (uint64_t)width * rows * 4u;
    if (width == 0 || width > GWZ_MAX_WIDTH || rows == 0 || need > 0xFFFFFFFFu || size <= rows) {
        return 0;
    }
    shifted_t body = {read, ctx, rows};
    if (!gwz_inflate(read_shifted, &body, size - rows, dst, (uint32_t)need)) {
        return 0;
    }
    uint32_t n = width * 4u;
    const uint8_t *prev = zero;
    for (uint32_t y = 0; y < rows; y++) {
        if (y % sizeof(filters) == 0 && !read(ctx, y, filters, rows - y < sizeof(filters) ? rows - y : (uint32_t)sizeof(filters))) {
            return 0;
        }
        if (filters[y % sizeof(filters)] > 4u) {
            return 0;
        }
        unfilter(dst + (uint64_t)y * n, prev, width, filters[y % sizeof(filters)]);
        prev = dst + (uint64_t)y * n;
    }
    /* Filtering was done after subtracting green, so green is added back once all rows are done */
    for (uint64_t i = 0; i < need; i += 4u) {
        dst[i] = (uint8_t)(dst[i] + dst[i + 1u]);
        dst[i + 2u] = (uint8_t)(dst[i + 2u] + dst[i + 1u]);
    }
    return 1;
}
