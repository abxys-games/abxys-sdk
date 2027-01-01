#include "runtime/api.h"
#include "runtime/draw.h"

#include "gw/gw_math.h"
#include "gw/gwa.h"
#include "gw_crc32.h"
#include "gw_inflate.h"
#include "hal/hal.h"
#include "runtime/heap.h"
#include "runtime/layouts.h"
#include "runtime/effects.h"
#include "runtime/pace.h"
#include "runtime/pack.h"
#include "runtime/records.h"
#include "runtime/stream.h"
#include "services/audio.h"
#include "services/log.h"
#include "services/save.h"
#include "services/screen.h"
#include "services/settings.h"

#include <string.h>

/* Exported state: at most 256 keys, at most 256 bytes for each item, and not more than 16 KB of data in total (one
 * shared data area, allocated in the order of export).
 * Reason: most exported values are 4-byte integers, so reserving 256 bytes for each item would be too wasteful, and a
 * shared data area has room for more keys. */
#define MAX_STATE  256u
#define STATE_LEN  256u
#define STATE_POOL (16u * 1024u)

/* The asset directory, the cache pointers of the assets and the exported state are large blocks of data; the platform
 * decides where they go (AHB SRAM on the G&W, so they take no DTCM). */
HAL_BULK_BSS static gwa_entry entries[API_MAX_ASSETS];
HAL_BULK_BSS static void *cache[API_MAX_ASSETS]; /* images: gwr_image*; sound effects: the data */
#define CACHE_FAILED ((void *)1) /* not enough heap, caching failed: not tried again (the same on the desktop) */
HAL_BULK_BSS static struct {
    char key[32];
    uint16_t off, len, cap; /* position of the data in state_pool, current length, space allocated */
} states[MAX_STATE];
HAL_BULK_BSS static uint8_t state_pool[STATE_POOL];
static uint32_t pool_used;
/* Exports that were dropped because they did not fit: how many, and the first key that was dropped (gw test
 * reports an error from them). */
static uint32_t state_dropped;
static char state_dropped_key[32];

static hal_file pack;
static int pack_is_open; /* the game package is not opened when the game has no assets */
static uint32_t assets_base, entry_count, state_count;
static gwr_canvas *canvas;
static gw_main_fn entry_fn;
static uint32_t frame_count, buttons_now, buttons_prev, fps, audio_base;
static int exit_requested;
static gw_rng rng;
static uint32_t rng_seed;
static uintptr_t mem_start, mem_end; /* data, BSS and heap of the game (saved as one block for
                                      * recomputing after a rollback) */
static uint8_t game_volume = 255;
static uint8_t music_volume; /* set_music_volume, 255 at the start of every game */

static void logf_game(const char *what, const char *name)
{
    log_printf("game: %s %s\n", what, name);
}

static int read_at(uint32_t off, void *buf, uint32_t len)
{
    if (pack_read(&pack, off, buf, len)) {
        return 1;
    }
    if (pack_bad()) {
        draw_end();
        pack_stop(); /* a damaged asset: stop here, before the game goes on without it and saves */
    }
    return 0;
}

/* Off-screen canvas slots (how they are used: see the off-screen canvas section below). */
#define MAX_CANVASES 16u
#define CANVAS_BASE  0x10000u /* canvas handles start here, clear of asset handles (at most 1024) */
typedef struct {
    void *pixels;                   /* same pixel format as the screen canvas (canvas->bpp), physical pixels */
    uint16_t width, height;         /* logical size */
    uint16_t snum, sden;            /* scale snum / sden: that of the picture for HD canvases (may be fractional), 1 for the rest */
    uint8_t pooled;                 /* the pixels are in hd_pool (not in the game heap); bytes is the space taken */
    uint32_t bytes;
} canvas_slot_t;
static canvas_slot_t canvases[MAX_CANVASES];

/* ---- HD memory (docs/sdk-and-abi.md, drawing HD at the screen scale) ----
 * HD canvases and HD images at a scale above 1 come from this memory, not from the game heap. Why: a game that also runs on
 * the G&W declares one heap size, which is checked on the G&W too, while HD data is stored in physical pixels and is several
 * times larger than the same thing there. Canvases take the first gap that fits from the bottom up; images and smooth glyphs
 * search from the top down. An image released with assets->close stays until its space is needed (pool_evict). Blocks are 64-byte aligned.
 * Everything is reclaimed when a game starts.
 * For an asset that needs several blocks (or temporary memory while it is drawn), pool_open finds one gap that holds them
 * all, pool_alloc_top hands it out from the top down (restore pool_top to give a block back), and pool_commit records which
 * asset owns the part that stays. Without a commit nothing was allocated. */
#if HAL_SCALED_SCREEN
#define HD_POOL_UNIT (128u * 1024u * 1024u)
#define POOL_BLOCKS (API_MAX_ASSETS + 192u) /* one per image; up to three per smooth font (character table, glyphs at 1x and at the device scale) */
HAL_BULK_BSS static struct {
    uint32_t off, end;
    gw_handle owner;
    uint32_t idle; /* 0: in use. Otherwise the game has closed the image and nothing has needed the space yet; the lowest was closed first */
} pool_blocks[POOL_BLOCKS];
static uint32_t pool_block_count, pool_closed; /* pool_closed numbers the closes, for idle */
static uint64_t pool_top, pool_low, pool_high; /* the gap found by pool_open is [pool_low, pool_high), handed out down to pool_top */
static uint32_t pool_peak;                     /* highest total use by canvases, images and smooth glyphs, without the closed images */
static uint32_t pool_reads;                    /* how many times an HD image was read from the package */
static uint64_t pool_round(uint64_t bytes) { return (bytes + 63u) & ~(uint64_t)63u; }
static uint8_t *hd_pool(void) { return hal_device_info()->hd_memory; }
static int in_pool(const void *p)
{
    const uint8_t *base = hd_pool();
    return base != 0 && (const uint8_t *)p >= base && (const uint8_t *)p < base + hal_device_info()->hd_memory_max;
}
/* How much of it the game can use. Every game is made to fit in 128 MB at the scales gw test uses (HD 2x, native 1x). HD
 * data grows with the square of the scale, so above those the size grows too, plus 64 MB: a fractional scale keeps the 1x
 * pixels next to the scaled ones and needs room for the source while it scales. What fits there fits on every larger
 * screen. A machine with more memory to spare gives more (hd_memory_share). */
static uint32_t pool_size(void)
{
    const hal_device *dev = hal_device_info();
    uint32_t n, d;
    screen_game_scale(&n, &d);
    d *= screen_best_mode() == GW_SCREEN_NATIVE ? 1u : 2u;
    uint64_t size = HD_POOL_UNIT;
    if (n > d) {
        size = size * n / d * n / d + 64u * 1024u * 1024u;
    }
    size = size < dev->hd_memory_share ? dev->hd_memory_share : size;
    return (uint32_t)(size < dev->hd_memory_max ? size : dev->hd_memory_max) & ~63u; /* blocks are handed out from the top: keep it aligned */
}
static int pool_taken(uint32_t i, uint64_t *a, uint64_t *b);

/* Forgets the image that was closed longest ago; returns 0 when there is none. */
static int pool_evict(void)
{
    uint32_t k = pool_block_count;
    for (uint32_t i = 0; i < pool_block_count; i++) {
        if (pool_blocks[i].idle != 0 && (k == pool_block_count || pool_blocks[i].idle < pool_blocks[k].idle)) {
            k = i;
        }
    }
    if (k == pool_block_count) {
        return 0;
    }
    draw_flush(); /* it may have been drawn in this frame, and the recorded command still reads it */
    pool_blocks[k] = pool_blocks[--pool_block_count];
    return 1;
}

static void pool_find(uint64_t need)
{
    uint64_t top = pool_size();
    for (;;) {
        /* of the blocks that start below top, the one that ends highest: between it and top is free */
        uint64_t a, b, end = 0, off = 0;
        int found = 0;
        for (uint32_t i = 0; i < MAX_CANVASES + pool_block_count; i++) {
            if (pool_taken(i, &a, &b) && a < top && (!found || b > end)) {
                end = b;
                off = a;
                found = 1;
            }
        }
        if (!found || (end < top && top - end >= need)) {
            pool_low = found ? end : 0;
            pool_top = pool_high = top;
            return;
        }
        top = off;
    }
}
static void pool_open(uint64_t need)
{
    do {
        pool_find(need);
    } while (pool_top - pool_low < need && pool_evict());
}
static void *pool_alloc_top(uint32_t bytes)
{
    uint64_t need = pool_round(bytes);
    if (pool_low > pool_top || pool_top - pool_low < need) {
        return 0;
    }
    pool_top -= need;
    draw_forget(hd_pool() + pool_top, (uint32_t)need);
    return hd_pool() + pool_top;
}
static void pool_note_peak(void)
{
    uint64_t a, b, used = 0;
    for (uint32_t i = 0; i < MAX_CANVASES + pool_block_count; i++) {
        int idle = i >= MAX_CANVASES && pool_blocks[i - MAX_CANVASES].idle != 0;
        used += !idle && pool_taken(i, &a, &b) ? b - a : 0u;
    }
    pool_peak = used > pool_peak ? (uint32_t)used : pool_peak;
}
/* Returns 0 when there is no slot left to record it; the caller treats that as out of memory. */
static int pool_commit(gw_handle owner)
{
    if (pool_top == pool_high) {
        return 1;
    }
    if (pool_block_count == POOL_BLOCKS && !pool_evict()) {
        return 0;
    }
    pool_blocks[pool_block_count].off = (uint32_t)pool_top;
    pool_blocks[pool_block_count].end = (uint32_t)pool_high;
    pool_blocks[pool_block_count].idle = 0;
    pool_blocks[pool_block_count++].owner = owner;
    pool_high = pool_top;
    pool_note_peak();
    return 1;
}
static void pool_drop(gw_handle owner)
{
    for (uint32_t i = 0; i < pool_block_count;) {
        if (pool_blocks[i].owner == owner) {
            pool_blocks[i] = pool_blocks[--pool_block_count];
        } else {
            i++;
        }
    }
}
#endif

/* ---- Assets ---- */

static const gwa_entry *entry(gw_handle h, uint32_t type)
{
    if (h == 0 || h > entry_count || (type != 0 && entries[h - 1].type != type)) {
        return 0;
    }
    return &entries[h - 1];
}

/* Reads the whole asset into the heap when it is first used, with extra bytes left free in front; on failure it is
 * marked as CACHE_FAILED. */
static void *load_asset(gw_handle h, const gwa_entry *e, uint32_t extra)
{
    uint8_t *p = heap_alloc(extra + e->size);
    if (p == 0) {
        log_printf("game: no heap left to cache asset %s (%u bytes)\n", e->name, (unsigned)e->size);
        cache[h - 1] = CACHE_FAILED;
        return 0;
    }
    if (!read_at(assets_base + e->offset, p + extra, e->size)) {
        heap_free(p);
        logf_game("cannot read asset", e->name);
        return 0;
    }
    draw_forget(p, extra + e->size);
    cache[h - 1] = p;
    return p;
}

#if HAL_SCALED_SCREEN
/* HD image (GWA_IMAGE_RGBA_MAGIC in gwa.h): only two variants are read, 1x and the one for the density of this device
 * (screen_game_density). They are placed in HD memory together with this structure and take none of the game's heap.
 * v[0] is 1x, and its size is the logical size (image_info works as usual); v[1] is the variant for this device, taken
 * from the highest density in the package if there is none that high. Chosen by the scale of the target (image_for). */
typedef struct hd_image {
    gwr_image v[2];
    uint16_t dn[2], dd[2]; /* the scale dn / dd of this variant */
} hd_image;

/* Reads one variant into px (need bytes, already computed from its size): as stored, or unpacked while reading. */
static int read_variant(void *ctx, uint32_t off, void *buf, uint32_t len) { return read_at(*(const uint32_t *)ctx + off, buf, len); }

static int hd_pixels(uint32_t base, const gwa_image *hdr, const gwa_image_variant *v, void *px, uint32_t need)
{
    uint32_t at = base + v->offset;
    if (v->encoding == GWA_ENCODING_RAW) {
        return read_at(at, px, need);
    }
    return gwz_image(read_variant, &at, v->size, px, (uint32_t)hdr->width * v->density, (uint32_t)hdr->height * v->density * hdr->frames);
}

/* The structure is handed out first, so it is at the end of the block. */
#define HD_IMAGE_SPACE ((uint32_t)pool_round(sizeof(hd_image)))
/* The image was closed and is still there: take it back without reading it again. */
static const gwr_image *hd_image_again(gw_handle h)
{
    for (uint32_t i = 0; i < pool_block_count; i++) {
        if (pool_blocks[i].owner == h && pool_blocks[i].idle != 0) {
            hd_image *hi = (hd_image *)(void *)(hd_pool() + pool_blocks[i].end - HD_IMAGE_SPACE);
            pool_blocks[i].idle = 0;
            pool_note_peak();
            cache[h - 1] = hi;
            return &hi->v[0];
        }
    }
    return 0;
}

static const gwr_image *hd_image_load(gw_handle h, const gwa_entry *e)
{
    const gwr_image *again = hd_image_again(h);
    if (again != 0) {
        return again;
    }
    uint8_t head[16];
    gwa_image_variant dir[8];
    gwa_image hdr;
    uint32_t base = assets_base + e->offset, n = 0, px_size[8]; /* unpacked bytes: the only size used to allocate */
    if (e->size >= sizeof(head) && read_at(base, head, sizeof(head))) {
        memcpy(&hdr, head, sizeof(hdr));
        n = head[sizeof(hdr)];
    }
    int ok = n >= 1 && n <= 8 && e->size >= sizeof(head) + n * sizeof(dir[0]) &&
             read_at(base + sizeof(head), dir, n * (uint32_t)sizeof(dir[0])) && dir[0].density == 1 && hdr.frames != 0;
    /* The scale sn / sd of HD on this device (can be fractional). At a whole-number scale exactly that variant is
     * used (or, without it, the highest one that is not above the scale). At a fractional scale the lowest variant
     * that is not below it is taken (or, without one, the highest) and resampled to the scale of this device after
     * reading (docs/sdk-and-abi.md). */
    uint32_t sn, sd, k = 0, top = 0;
    screen_game_scale(&sn, &sd);
    for (uint32_t i = 0; ok && i < n; i++) {
        uint64_t need = (uint64_t)hdr.width * dir[i].density * hdr.height * dir[i].density * hdr.frames * 4u;
        ok = dir[i].density >= 1 && dir[i].density <= 4 && need != 0 && need <= HAL_HD_MEMORY_MAX &&
             (dir[i].encoding == GWA_ENCODING_RAW ? dir[i].size == need : dir[i].encoding == GWA_ENCODING_DEFLATE) &&
             (uint64_t)dir[i].offset + dir[i].size <= e->size;
        px_size[i] = (uint32_t)need;
        top = ok && dir[i].density > dir[top].density ? i : top;
    }
    int frac = sd > 1u;
    for (uint32_t i = 0; ok && i < n; i++) {
        uint32_t di = dir[i].density;
        if (!frac) {
            k = di <= sn && di > dir[k].density ? i : k;
        } else if (di * sd >= sn && (dir[k].density * sd < sn || di < dir[k].density)) {
            k = i;
        }
    }
    if (frac && dir[k].density * sd < sn) {
        k = top;
    }
    if (ok) { /* all blocks this image needs: struct, 1x, device variant (fractional scales: the scaled result and a temporary source) */
        uint64_t tw = ((uint64_t)hdr.width * sn * 2u + sd) / (2u * sd), th = ((uint64_t)hdr.height * sn * 2u + sd) / (2u * sd);
        pool_open(pool_round(sizeof(hd_image)) + pool_round(px_size[0]) + (frac || k != 0 ? pool_round(px_size[k]) : 0u) +
                  (frac ? pool_round(tw * th * hdr.frames * 4u) : 0u));
    }
    hd_image *hi = ok ? pool_alloc_top(sizeof(hd_image)) : 0;
    if (hi != 0) {
        memset(hi, 0, sizeof(*hi));
    }
    for (uint32_t s = 0; hi != 0 && s < (frac ? 1u : 2u); s++) {
        uint32_t i = s == 0 ? 0u : k, d = dir[i].density;
        uint8_t *px = s == 1 && k == 0 ? (uint8_t *)hi->v[0].pixels : pool_alloc_top(px_size[i]);
        if (px == 0 || (px != hi->v[0].pixels && !(ok = hd_pixels(base, &hdr, &dir[i], px, px_size[i])))) {
            hi = 0;
            break;
        }
        gwr_image_pixels(&hi->v[s], px, hdr.width * d, hdr.height * d, 4u);
        hi->v[s].frames = hdr.frames;
        hi->v[s].colors = GWR_RGBA;
        hi->dn[s] = (uint16_t)d;
        hi->dd[s] = 1;
    }
    if (hi != 0 && frac) {
        /* Fractional scale: each frame is resampled to round(frame width * scale) x round(frame height *
         * scale), and is then copied 1:1 at whole logical positions. The block for the result is allocated
         * first and the source is placed below it temporarily; after resampling, the block of the source is
         * given back (it was allocated last) */
        uint32_t d = dir[k].density, fw = hdr.width * d, fh = hdr.height * d;
        uint32_t tw = (uint32_t)(((uint64_t)hdr.width * sn * 2u + sd) / (2u * sd));
        uint32_t th = (uint32_t)(((uint64_t)hdr.height * sn * 2u + sd) / (2u * sd));
        uint32_t *dst = tw <= 2048u && fw <= 2048u ? pool_alloc_top(tw * th * hdr.frames * 4u) : 0;
        uint64_t mark = pool_top;
        uint32_t *src = dst != 0 ? pool_alloc_top(px_size[k]) : 0;
        if (src == 0 || !(ok = hd_pixels(base, &hdr, &dir[k], src, px_size[k]))) {
            hi = 0;
        } else {
            for (uint32_t f = 0; f < hdr.frames; f++) {
                gwr_resample_rgba(src + (uint64_t)f * fw * fh, fw, fh, dst + (uint64_t)f * tw * th, tw, th);
            }
            pool_top = mark;
            gwr_image_pixels(&hi->v[1], dst, tw, th, 4u);
            hi->v[1].frames = hdr.frames;
            hi->v[1].colors = GWR_RGBA;
            hi->dn[1] = (uint16_t)sn;
            hi->dd[1] = (uint16_t)sd;
        }
    }
    if (hi == 0 || !pool_commit(h)) {
        if (ok) {
            log_printf("game: cannot load the HD image %s (no room left in the %u MB for HD data)\n", e->name, (unsigned)(pool_size() >> 20));
        } else {
            log_printf("game: cannot load the HD image %s (damaged)\n", e->name);
        }
        cache[h - 1] = CACHE_FAILED;
        return 0;
    }
    cache[h - 1] = hi;
    pool_reads++;
    return &hi->v[0];
}
#endif

/* Image cache: gwr_image is placed in front of the data and allocated together with it, taking HEAP_COST(asset size +
 * 16) (the desktop counts the same number). */
#define IMAGE_EXTRA 16u
_Static_assert(sizeof(gwr_image) <= IMAGE_EXTRA, "gwr_image must fit in IMAGE_EXTRA");
static const gwr_image *image(gw_handle h)
{
    const gwa_entry *e = entry(h, GWA_TYPE_IMAGE);
    if (e == 0 || cache[h - 1] == CACHE_FAILED) {
        return 0;
    }
#if HAL_SCALED_SCREEN
    uint32_t magic = 0;
    if (cache[h - 1] == 0 && e->size >= 4u && read_at(assets_base + e->offset, &magic, 4) && magic == GWA_IMAGE_RGBA_MAGIC) {
        return hd_image_load(h, e);
    }
#endif
    if (cache[h - 1] == 0) {
        uint8_t *p = load_asset(h, e, IMAGE_EXTRA);
        if (p == 0) {
            return 0;
        }
        if (gwr_image_parse((gwr_image *)p, p + IMAGE_EXTRA, e->size) != 0) {
            logf_game("asset is not a valid image:", e->name);
            /* An invalid image also stays in the cache (the desktop also counts it only once) and is
             * skipped from then on. */
            ((gwr_image *)p)->frames = 0;
        }
    }
    const gwr_image *img = cache[h - 1];
    return img->frames != 0 ? img : 0;
}

/* ---- gfx ---- */
static void gfx_clear(gw_color c) { DRAW(canvas, gwr_list_clear(l_, c), gwr_clear(canvas, c)); }
static void gfx_fill_rect(gw_rect r, gw_color c) { DRAW(canvas, gwr_list_fill_rect(l_, r, c), gwr_fill_rect(canvas, r, c)); }
static void gfx_set_clip(gw_rect r) { DRAW(canvas, gwr_list_clip(l_, r), gwr_set_clip(canvas, r)); }
static void gfx_set_palette(const gw_color *c, uint32_t first, uint32_t n)
{
    DRAW(canvas, gwr_list_palette(l_, c, first, n), gwr_set_palette(canvas, c, first, n));
}
/* The variant to use for drawing an image, and its scale: an HD image that is drawn enlarged in physical pixels (the
 * scale of the target times the scaling of this draw is greater than 1) uses the variant for this device, otherwise
 * the 1x variant; all other images have scale 1. Reason: native versions of games often draw images at 2x in native
 * mode (scale 1), and those are only sharp with the 2x variant. */
static const gwr_image *image_for(gw_handle h, const gw_image_draw *d, uint32_t *scale, uint32_t *scale_den)
{
    const gwr_image *img = image(h);
    *scale = 1;
    *scale_den = 1;
    (void)d; /* there are no HD images on the G&W */
#if HAL_SCALED_SCREEN
    if (img != 0 && img->first_char == 0 && img->colors == GWR_RGBA) {
        const hd_image *hi = (const hd_image *)(const void *)img;
        int64_t zoom = GW_FX_ONE;
        if (d != 0 && d->size >= GW_IMAGE_DRAW_LEAST) {
            int64_t ax = d->scale_x < 0 ? -(int64_t)d->scale_x : d->scale_x, ay = d->scale_y < 0 ? -(int64_t)d->scale_y : d->scale_y;
            ax = ax == 0 ? GW_FX_ONE : ax; /* 0 means not scaled */
            ay = ay == 0 ? GW_FX_ONE : ay;
            zoom = ax > ay ? ax : ay;
        }
        uint32_t s = (int64_t)canvas->snum * zoom > (int64_t)canvas->sden * GW_FX_ONE ? 1u : 0u;
        *scale = hi->dn[s];
        *scale_den = hi->dd[s];
        return &hi->v[s];
    }
#endif
    return img;
}
#if HAL_SCALED_SCREEN
/* The number of an image for the list of commands (draw.h): the two variants of an HD image have one each. */
static uint32_t image_ref(gw_handle h, const gwr_image *img)
{
    return img == 0 ? 0u : DRAW_REF_ASSET(h, img != cache[h - 1] ? 1u : 0u); /* v[0] is at the start of hd_image */
}
#endif
static void gfx_draw_image(gw_handle h, uint32_t frame, int32_t x, int32_t y, uint32_t flags)
{
    uint32_t s;
    uint32_t sden;
    const gwr_image *img = image_for(h, 0, &s, &sden);
    if (img != 0 && img->first_char == 0 && img->colors == GWR_RGBA) {
        gw_image_draw d;
        memset(&d, 0, sizeof(d));
        d.size = sizeof(d);
        d.x = x;
        d.y = y;
        d.flags = flags & (GW_FLIP_X | GW_FLIP_Y);
        DRAW(canvas, gwr_list_image_ex(l_, draw_image(image_ref(h, img), img, s, sden), frame, &d),
             gwr_draw_image_scaled(canvas, img, s, sden, frame, &d));
        return;
    }
    DRAW(canvas, gwr_list_image(l_, draw_image(image_ref(h, img), img, 1, 1), frame, x, y, flags), gwr_draw_image(canvas, img, frame, x, y, flags));
}
/* Font cache: gwr_font is placed in front of the data and takes HEAP_COST(asset size + 16), like images. */
_Static_assert(sizeof(gwr_font) <= IMAGE_EXTRA, "gwr_font must fit in IMAGE_EXTRA");
static const gwr_font *font_asset(gw_handle h)
{
    const gwa_entry *e = entry(h, GWA_TYPE_FONT);
    if (e == 0 || cache[h - 1] == CACHE_FAILED) {
        return 0;
    }
    if (cache[h - 1] == 0) {
        uint8_t *p = load_asset(h, e, IMAGE_EXTRA);
        if (p == 0) {
            return 0;
        }
        if (gwr_font_parse((gwr_font *)p, p + IMAGE_EXTRA, e->size) != 0) {
            logf_game("asset is not a valid font:", e->name);
            ((gwr_font *)p)->data = 0;
        }
    }
    const gwr_font *f = cache[h - 1];
    return f->data != 0 ? f : 0;
}
/* Cache for smooth text: when a font is first used, only the header and the character table are read, with gwr_tfont
 * in front of them (64 bytes). The glyphs are prepared when they are first drawn (see tfont_for). On devices with HD
 * memory running the modern profile, all of this goes into HD memory like HD images (allocated from the top down,
 * kept until the game ends) and takes no heap. On the classic profile (on the G&W, and on other devices when they run
 * in the classic profile) it goes into the heap and takes HEAP_COST(64 + header and character table) and
 * HEAP_COST(size of the 1x glyph table).
 * Reason: native versions often have several large font sizes; in the heap they would push out the game's own data,
 * and a game that is compatible with the G&W has only one heap, sized for the G&W. What is used on the G&W does not
 * change. A block that cannot be read is not tried again. */
#define TFONT_EXTRA 64u
_Static_assert(sizeof(gwr_tfont) <= TFONT_EXTRA, "gwr_tfont must fit in TFONT_EXTRA");
/* Smooth text goes into HD memory (see above). */
static int tfont_pooled(void)
{
#if HAL_SCALED_SCREEN
    return canvas->bpp == 4u;
#else
    return 0;
#endif
}
static void *tfont_alloc(gw_handle h, uint32_t bytes)
{
#if HAL_SCALED_SCREEN
    if (tfont_pooled()) {
        pool_open(pool_round(bytes));
        void *p = pool_alloc_top(bytes);
        return p != 0 && pool_commit(h) ? p : 0;
    }
#endif
    (void)h;
    return heap_alloc(bytes);
}
static gwr_tfont *tfont_asset(gw_handle h)
{
    const gwa_entry *e = entry(h, GWA_TYPE_TFONT);
    if (e == 0 || cache[h - 1] == CACHE_FAILED) {
        return 0;
    }
    if (cache[h - 1] == 0) {
        gwa_tfont hdr;
        if (e->size < sizeof(hdr) || !read_at(assets_base + e->offset, &hdr, sizeof(hdr)) || hdr.magic != GWA_TFONT_MAGIC) {
            logf_game("asset is not a valid smooth font:", e->name);
            cache[h - 1] = CACHE_FAILED;
            return 0;
        }
        uint32_t head = (uint32_t)sizeof(hdr) + (uint32_t)hdr.glyphs * (uint32_t)sizeof(gwa_tfont_char);
        uint8_t *p = head <= e->size ? tfont_alloc(h, TFONT_EXTRA + head) : 0;
        if (p == 0 || !read_at(assets_base + e->offset, p + TFONT_EXTRA, head) ||
            gwr_tfont_parse((gwr_tfont *)p, p + TFONT_EXTRA, head) != 0) {
            if (p != 0 && !tfont_pooled()) {
                heap_free(p);
            }
#if HAL_SCALED_SCREEN
            pool_drop(h); /* a block it already has would stay taken after close and leak on every retry */
#endif
            log_printf("game: cannot cache smooth font %s\n", e->name);
            cache[h - 1] = CACHE_FAILED;
            return 0;
        }
        cache[h - 1] = p;
    }
    return (gwr_tfont *)cache[h - 1];
}
/* Smooth text with the glyphs needed for the current target prepared: at scale 1 the 1x glyph table is read. At a
 * greater scale, if the font has outlines, all glyphs are drawn at exactly that scale (gwr_tfont_raster) into HD
 * memory, with the outlines and the temporary accumulation table below them, which are given back after drawing;
 * without outlines the 1x glyph table is read (and drawn enlarged). What cannot be read or drawn is not tried again
 * (only the hollow boxes are drawn). */
static const gwr_tfont *tfont_for(gw_handle h)
{
    gwr_tfont *f = tfont_asset(h);
    if (f == 0) {
        return 0;
    }
    const gwa_entry *e = entry(h, GWA_TYPE_TFONT);
    uint32_t off, len, n = canvas->snum, d = canvas->sden;
#if HAL_SCALED_SCREEN
    if (n > d && f->hd == 0 && f->hd_len == 0 && gwr_tfont_block_range(f, 1, e->size, &off, &len) == 0) {
        uint32_t need, scratch;
        pool_open(pool_round(len));
        uint8_t *outline = pool_alloc_top(len);
        uint8_t *out = 0, *tmp = 0;
        if (outline != 0 && read_at(assets_base + e->offset + off, outline, len) &&
            gwr_tfont_raster_size(f, outline, len, n, d, &need, &scratch) == 0) {
            /* The drawn glyph stays: find a new gap, put the glyph at its top, and the outline and coverage table below it for now */
            scratch = scratch > 0u ? scratch : 4u;
            pool_open(pool_round(need) + pool_round(len) + pool_round(scratch));
            out = pool_alloc_top(need);
            uint64_t keep = pool_top;
            outline = out != 0 ? pool_alloc_top(len) : 0;
            tmp = outline != 0 ? pool_alloc_top(scratch) : 0;
            if (tmp != 0 && read_at(assets_base + e->offset + off, outline, len) &&
                gwr_tfont_raster(f, outline, len, n, d, out, need, tmp, scratch) == 0) {
                pool_top = keep;
                if (pool_commit(h)) {
                    return f;
                }
                f->hd = 0; /* not recorded: this memory will be handed out again */
            }
        }
        log_printf("game: no memory left to cache the HD glyphs of smooth font %s\n", e->name);
        f->hd_len = 1; /* remember the failure: hd is NULL and the length is not 0 */
    }
    if (n > d && f->hd != 0) {
        return f;
    }
#else
    (void)n;
    (void)d;
#endif
    if (f->block == 0 && f->block_len == 0) {
        uint8_t *p = 0;
        int pooled = tfont_pooled();
        if (gwr_tfont_block_range(f, 0, e->size, &off, &len) == 0) {
            p = tfont_alloc(h, len);
        }
        if (p != 0 && read_at(assets_base + e->offset + off, p, len) && gwr_tfont_set_block(f, p, len) == 0) {
            return f;
        }
        if (p != 0 && !pooled) {
            heap_free(p);
        }
        log_printf("game: no memory left to cache density 1 of smooth font %s\n", e->name);
        f->block_len = 1; /* remember the failure: block is NULL and the length is not 0 */
    }
    return f;
}
static void gfx_draw_text(gw_handle font, int32_t x, int32_t y, const char *text, gw_color color)
{
    const gwr_font *f;
    const gwr_tfont *t;
    if (font != 0 && font != GW_FONT_LARGE && (t = tfont_for(font)) != 0) {
        gw_text_draw d = {sizeof(gw_text_draw), x * 65536, y * 65536, color, 0, 0, 0, 0, 0, 0};
        DRAW(canvas, gwr_list_text_ex(l_, draw_tfont(DRAW_REF_ASSET(font, 0), t), text, &d), gwr_draw_text_tfont(canvas, t, text, &d));
    } else if (font == GW_FONT_LARGE) {
        DRAW(canvas, gwr_list_text(l_, GWR_REF_LARGE, x, y, text, color), gwr_draw_text_large(canvas, x, y, text, color));
    } else if (font != 0 && (f = font_asset(font)) != 0) {
        DRAW(canvas, gwr_list_text(l_, draw_font(DRAW_REF_ASSET(font, 0), f), x, y, text, color), gwr_draw_text_font(canvas, f, x, y, text, color));
    } else {
        const gwr_image *img = font != 0 ? image(font) : 0;
        DRAW(canvas, gwr_list_text(l_, draw_image(image_ref(font, img), img, 1, 1), x, y, text, color),
             gwr_draw_text_image(canvas, img, x, y, text, color));
    }
}
static int32_t gfx_text_width(gw_handle font, const char *text)
{
    const gwr_font *f;
    const gwr_tfont *t;
    if (font != 0 && font != GW_FONT_LARGE && (t = tfont_asset(font)) != 0) {
        return (int32_t)(((int64_t)gwr_text_width_tfont(t, text) + 65535) >> 16);
    }
    if (font != 0 && font != GW_FONT_LARGE && (f = font_asset(font)) != 0) {
        return gwr_text_width_font(f, text);
    }
    /* Monospaced: the system font, the large system font and image fonts (counted in bytes) */
    const gwr_image *img = font != 0 && font != GW_FONT_LARGE ? image(font) : 0;
    int64_t advance = font == GW_FONT_LARGE ? GW_FONT_LARGE_WIDTH : img != 0 ? img->width : GW_FONT_WIDTH;
    int64_t widest = 0, n = 0;
    for (; text != 0 && *text != '\0'; text++) {
        n = *text == '\n' ? 0 : n + 1;
        widest = n * advance > widest ? n * advance : widest;
    }
    return (int32_t)(widest > INT32_MAX ? INT32_MAX : widest);
}
static void gfx_draw_tiles(gw_handle t, const uint8_t *m, uint32_t w, uint32_t h, int32_t x, int32_t y)
{
    const gwr_image *img = image(t);
    DRAW(canvas, gwr_list_tiles(l_, draw_image(image_ref(t, img), img, 1, 1), m, w, h, x, y), gwr_draw_tiles(canvas, img, m, w, h, x, y));
}
static void gfx_set_origin(int32_t x, int32_t y) { DRAW(canvas, gwr_list_origin(l_, x, y), gwr_set_origin(canvas, x, y)); }
static void gfx_set_blend(uint32_t mode, uint32_t alpha)
{
    DRAW(canvas, gwr_list_blend(l_, mode, alpha), gwr_set_blend(canvas, mode, alpha));
}
static void gfx_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color c)
{
    DRAW(canvas, gwr_list_line(l_, x0, y0, x1, y1, c), gwr_draw_line(canvas, x0, y0, x1, y1, c));
}
static void gfx_draw_rect(gw_rect r, gw_color c) { DRAW(canvas, gwr_list_rect(l_, r, c), gwr_draw_rect(canvas, r, c)); }
static void gfx_draw_circle(int32_t cx, int32_t cy, int32_t r, gw_color c, uint32_t fill)
{
    DRAW(canvas, gwr_list_circle(l_, cx, cy, r, c, fill), gwr_draw_circle(canvas, cx, cy, r, c, fill));
}
static void gfx_fill_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color c)
{
    DRAW(canvas, gwr_list_triangle(l_, ((const int32_t[6]){x0, y0, x1, y1, x2, y2}), c), gwr_fill_triangle(canvas, x0, y0, x1, y1, x2, y2, c));
}
static int32_t gfx_image_info(gw_handle h, gw_image_info *info)
{
    const gwr_image *img = image(h);
    if (img == 0 || info == 0) {
        return -1;
    }
    info->width = img->width;
    info->height = img->height;
    info->frames = img->frames;
    info->reserved = 0;
    return 0;
}
/* Whether d asks for light: games built before ABI 2.20 have a shorter gw_image_draw. */
static int is_lit(const gw_image_draw *d)
{
    return d != 0 && d->size >= offsetof(gw_image_draw, light_count) + sizeof(d->light_count) && d->normal != 0 && d->lights != 0 &&
           d->light_count != 0;
}
static void gfx_draw_image_ex(gw_handle img, uint32_t frame, const gw_image_draw *d)
{
    uint32_t s, sden, ns, nden;
    const gwr_image *im = image_for(img, d, &s, &sden), *normal = is_lit(d) ? image_for(d->normal, d, &ns, &nden) : 0;
    if (normal != 0 && im != 0 && ns == s && nden == sden) {
        DRAW(canvas, gwr_list_image_lit(l_, draw_image(image_ref(img, im), im, s, sden), draw_image(image_ref(d->normal, normal), normal, s, sden), frame, d),
             gwr_draw_image_lit(canvas, im, normal, s, sden, frame, d));
        return;
    }
    DRAW(canvas, gwr_list_image_ex(l_, draw_image(image_ref(img, im), im, s, sden), frame, d), gwr_draw_image_scaled(canvas, im, s, sden, frame, d));
}

/* ---- Off-screen canvases: the pixels are allocated from the game's heap. Switching the drawing target changes only
 * the pixels, the size, the scale and the clip rectangle in the canvas structure; the palette, the drawing origin,
 * the blend mode and the draw cost stay in the same structure and are therefore shared by all targets. ---- */
/* Whether the game has asked for anything that differs between devices (the set of buttons, capability queries): gw
 * test uses it to decide whether to check again on other platforms. */
static uint8_t device_queried;
/* Whether the game has asked for the system language: gw test then checks again in the other languages
 * declared in game.json. */
static uint8_t language_queried;

#if HAL_SCALED_SCREEN
/* Range i in use in HD memory (canvases first, then images and smooth glyphs); 0 when that canvas is not in use. */
static int pool_taken(uint32_t i, uint64_t *a, uint64_t *b)
{
    if (i >= MAX_CANVASES) {
        *a = pool_blocks[i - MAX_CANVASES].off;
        *b = pool_blocks[i - MAX_CANVASES].end;
        return 1;
    }
    if (canvases[i].pixels == 0 || !canvases[i].pooled) {
        return 0;
    }
    *a = (uint64_t)((uint8_t *)canvases[i].pixels - hd_pool());
    *b = *a + pool_round(canvases[i].bytes);
    return 1;
}
/* Canvases are allocated from the bottom up: first fit, starting at 0, moving behind any block it overlaps
 * until there is no overlap; closed images make way if there is no room otherwise. */
static void *pool_alloc(uint32_t bytes)
{
    uint64_t at, a, b, need = pool_round(bytes);
    do {
        at = 0;
        for (int moved = 1; moved;) {
            moved = 0;
            for (uint32_t i = 0; i < MAX_CANVASES + pool_block_count; i++) {
                if (pool_taken(i, &a, &b) && a < at + need && at < b) {
                    at = b;
                    moved = 1;
                }
            }
        }
        if (at + need <= pool_size()) {
            return hd_pool() + at;
        }
    } while (pool_evict());
    return 0;
}
#else
static uint32_t pool_size(void) { return 0; }
static void *pool_alloc(uint32_t bytes)
{
    (void)bytes;
    return 0;
}
#endif
static gw_handle target;            /* the current drawing target, 0 is the screen */
static void *screen_pixels;         /* pixels, physical size and scale of the screen, saved when switching to a canvas
                                     * and restored when switching back */
static int32_t screen_pw, screen_ph, screen_lw, screen_lh;
static uint16_t screen_snum, screen_sden;
/* Number of physical pixels of the logical length v at the scale n / d: round(v * n / d), the same as gwr_px. */
static int32_t frac_px(uint32_t v, uint32_t n, uint32_t d) { return (int32_t)(((uint64_t)v * n * 2u + d) / (2u * d)); }
static int32_t screen_w, screen_h;  /* logical size of the screen (gw_width, gw_height) */

static uint32_t canvas_slot(gw_handle h)
{
    uint32_t i = h - CANVAS_BASE - 1u;
    return h > CANVAS_BASE && i < MAX_CANVASES && canvases[i].pixels != 0 ? i : MAX_CANVASES;
}
/* Switch the drawing target: pixels, physical size, scale and logical size, with the clip rectangle
 * reset to the whole target. */
static void retarget(void *pixels, int32_t width, int32_t height, uint32_t num, uint32_t den, int32_t lw, int32_t lh)
{
    canvas->pixels = pixels;
    canvas->width = width;
    canvas->height = height;
    gwr_set_scale(canvas, num, den, lw, lh, num > den ? screen_stage() : 0);
}
#if HAL_SCALED_SCREEN
static uint32_t canvas_ref(uint32_t i)
{
    return draw_canvas(i, canvases[i].pixels, canvases[i].width, canvases[i].height, canvases[i].snum, canvases[i].sden);
}
#endif
static uint32_t layer_pixels; /* physical pixels of the picture of the game */

/* ---- Canvases that are drawn on again after the screen has used them, for the note of gw test (HAL_DRAW_PARTS) ----
 * A GPU of a phone has to load the whole screen from memory and store it again when the drawing on it is interrupted. The system draws
 * the screen last and in one go (docs/render-auto.md), and can't when a large canvas that is already on the screen changes in the
 * same frame. Small ones don't matter: it keeps another copy. */
#if HAL_DRAW_PARTS && HAL_SCALED_SCREEN
static uint32_t shown, redrawn, redrawn_peak, redrawn_frame; /* shown: one bit for each canvas */
static void canvas_shown(gw_handle h)
{
    uint32_t i = canvas_slot(h);
    if (target == 0 && canvas->bpp == 4u && i < MAX_CANVASES) {
        shown |= 1u << i;
    }
}
static void canvas_changes(uint32_t i)
{
    const canvas_slot_t *s = &canvases[i];
    uint32_t px = (uint32_t)frac_px(s->width, s->snum, s->sden) * (uint32_t)frac_px(s->height, s->snum, s->sden);
    /* SPARE_MAX in gw_gpu.c is 256 x 256 pixels: about a tenth of 960 x 640, and an HD canvas grows with the screen */
    int large = s->snum > s->sden ? px > layer_pixels / 10u : px > 256u * 256u;
    if ((shown & (1u << i)) != 0 && large) {
        shown = 0; /* the screen is drawn up to here, whatever it used */
        redrawn++;
    }
}
static void redrawn_reset(void) { shown = redrawn = 0; }
static void redrawn_keep(void)
{
    if (redrawn > redrawn_peak) {
        redrawn_peak = redrawn;
        redrawn_frame = frame_count;
    }
}
#else
static void canvas_shown(gw_handle h) { (void)h; }
static void canvas_changes(uint32_t i) { (void)i; }
static void redrawn_reset(void) {}
static void redrawn_keep(void) {}
#endif
static void gfx_set_target(gw_handle h)
{
    uint32_t i = canvas_slot(h);
    if (i == MAX_CANVASES) {
        h = 0;
    }
    if (h == target) {
        return;
    }
    if (target == 0) {
        screen_pixels = canvas->pixels;
        screen_pw = canvas->width;
        screen_ph = canvas->height;
        screen_snum = canvas->snum;
        screen_sden = canvas->sden;
        screen_lw = canvas->lw;
        screen_lh = canvas->lh;
    }
    if (h != 0) {
        canvas_changes(i);
    }
    draw_target(h != 0 ? canvas_ref(i) : 0u);
    target = h;
    if (h == 0) {
        retarget(screen_pixels, screen_pw, screen_ph, screen_snum, screen_sden, screen_lw, screen_lh);
    } else {
        uint32_t n = canvases[i].snum, d = canvases[i].sden;
        retarget(canvases[i].pixels, frac_px(canvases[i].width, n, d), frac_px(canvases[i].height, n, d), n, d,
                 canvases[i].width, canvases[i].height);
    }
}
/* pooled: the pixels are in HD memory (and take none of the game's heap). */
static gw_handle canvas_new(uint32_t width, uint32_t height, uint32_t num, uint32_t den, int pooled)
{
    if (width == 0 || height == 0 || width > 4096u || height > 4096u) {
        return 0;
    }
    uint32_t i = 0;
    while (i < MAX_CANVASES && canvases[i].pixels != 0) {
        i++;
    }
    if (i == MAX_CANVASES) {
        logf_game("canvas_create:", "more than 16 canvases");
        return 0;
    }
    int hd = pooled;
    uint32_t bytes = (uint32_t)frac_px(width, num, den) * (uint32_t)frac_px(height, num, den) * canvas->bpp;
    void *p = hd ? pool_alloc(bytes) : heap_alloc(bytes);
    if (p == 0 && hd) {
        log_printf("game: canvas_create_hd: no room left for %ux%u (%u bytes; at most %u MB of HD canvases and images)\n", (unsigned)width,
                   (unsigned)height, (unsigned)bytes, (unsigned)(pool_size() >> 20));
        return 0;
    }
    if (p == 0) {
        log_printf("game: canvas_create: no heap left for %ux%u (%u bytes)\n", (unsigned)width, (unsigned)height,
                   (unsigned)HEAP_COST(bytes));
        return 0;
    }
    draw_forget(p, bytes);
    memset(p, 0, bytes);
    canvases[i].pixels = p;
    canvases[i].width = (uint16_t)width;
    canvases[i].height = (uint16_t)height;
    canvases[i].snum = (uint16_t)num;
    canvases[i].sden = (uint16_t)den;
    canvases[i].pooled = (uint8_t)hd;
    canvases[i].bytes = bytes;
#if HAL_SCALED_SCREEN
    pool_note_peak();
#endif
    return CANVAS_BASE + 1u + i;
}
static gw_handle gfx_canvas_create(uint32_t width, uint32_t height)
{
    return canvas_new(width, height, 1, 1, 0);
}
/* HD canvas: the scale is that of the layer above pixel (can be fractional); if it is greater than 1, the canvas can
 * have at most as many logical pixels as the scratch area (853x480).
 * On devices with HD memory (modern profile, decided by tfont_pooled as for smooth text) it takes none of the game's
 * heap, also in native mode when the scale is 1. */
static gw_handle gfx_canvas_create_hd(uint32_t width, uint32_t height)
{
    uint32_t n = 1, d = 1;
    int pooled = 0;
    if (canvas->bpp == 4u) {
        screen_game_scale(&n, &d);
        pooled = tfont_pooled();
    }
    device_queried = 1;
    if (n > d && (uint64_t)width * height > (uint64_t)GW_NATIVE_WIDTH_16_9 * GW_NATIVE_HEIGHT) {
        logf_game("canvas_create_hd:", "larger than 853x480 logical pixels");
        return 0;
    }
    return canvas_new(width, height, n, d, pooled);
}
static void gfx_canvas_free(gw_handle h)
{
    uint32_t i = canvas_slot(h);
    if (i == MAX_CANVASES) {
        return;
    }
    if (target == h) {
        gfx_set_target(0);
    }
    draw_flush();
    draw_forget(canvases[i].pixels, canvases[i].bytes);
    if (!canvases[i].pooled) {
        (void)heap_free(canvases[i].pixels);
    }
    canvases[i].pixels = 0;
}
/* Canvas h as an image, with its scale; an empty image when it is not a canvas or is the target. */
static void canvas_image(gwr_image *img, gw_handle h, uint32_t *n, uint32_t *dn)
{
    uint32_t i = canvas_slot(h);
    *n = i < MAX_CANVASES ? canvases[i].snum : 1u;
    *dn = i < MAX_CANVASES ? canvases[i].sden : 1u;
    gwr_image_pixels(img, i < MAX_CANVASES && h != target ? canvases[i].pixels : 0,
                     i < MAX_CANVASES ? (uint32_t)frac_px(canvases[i].width, *n, *dn) : 0,
                     i < MAX_CANVASES ? (uint32_t)frac_px(canvases[i].height, *n, *dn) : 0, canvas->bpp);
}
static void gfx_draw_canvas(gw_handle h, const gw_image_draw *d)
{
    gwr_image img, normal;
    uint32_t n, dn, nn, ndn;
    canvas_image(&img, h, &n, &dn);
    canvas_shown(h);
    if (is_lit(d)) {
        canvas_image(&normal, d->normal, &nn, &ndn);
        canvas_shown(d->normal);
        if (img.frames != 0 && normal.frames != 0 && nn == n && ndn == dn) {
            DRAW(canvas, gwr_list_image_lit(l_, canvas_ref(canvas_slot(h)), canvas_ref(canvas_slot(d->normal)), 0, d),
                 gwr_draw_image_lit(canvas, &img, &normal, n, dn, 0, d));
            return;
        }
    }
    DRAW(canvas, gwr_list_image_ex(l_, img.frames != 0 ? canvas_ref(canvas_slot(h)) : 0u, 0, d),
         gwr_draw_image_scaled(canvas, &img, n, dn, 0, d));
}
static void gfx_fill_shape(const gw_shape *s) { DRAW(canvas, gwr_list_shape(l_, s), gwr_fill_shape(canvas, s)); }
static void gfx_canvas_blur(gw_handle h, gw_fixed radius)
{
    uint32_t i = canvas_slot(h);
    if (i == MAX_CANVASES) {
        return;
    }
    uint32_t n = canvases[i].snum, d = canvases[i].sden;
    canvas_changes(i);
    DRAW(canvas, gwr_list_blur(l_, canvas_ref(i), radius),
         gwr_blur(canvas, canvases[i].pixels, frac_px(canvases[i].width, n, d), frac_px(canvases[i].height, n, d), canvas->bpp, n, d,
                  radius));
}
static void gfx_draw_text_ex(gw_handle font, const char *text, const gw_text_draw *d)
{
    const gwr_tfont *t = font != 0 && font != GW_FONT_LARGE ? tfont_for(font) : 0;
    if (t != 0) {
        DRAW(canvas, gwr_list_text_ex(l_, draw_tfont(DRAW_REF_ASSET(font, 0), t), text, d), gwr_draw_text_tfont(canvas, t, text, d));
    } else if (d != 0 && d->size >= sizeof(gw_text_draw)) {
        gfx_draw_text(font, d->x >> 16, d->y >> 16, text, d->color);
    }
}
static gw_fixed gfx_text_width_ex(gw_handle font, const char *text)
{
    const gwr_tfont *t = font != 0 && font != GW_FONT_LARGE ? tfont_asset(font) : 0;
    if (t != 0) {
        return gwr_text_width_tfont(t, text);
    }
    int64_t w = (int64_t)gfx_text_width(font, text) * 65536;
    return (gw_fixed)(w > INT32_MAX ? INT32_MAX : w);
}
static void gfx_draw_pixels(const gw_color *pixels, uint32_t width, uint32_t height, const gw_image_draw *d)
{
    gwr_image img;
    gwr_image_pixels(&img, pixels, width, height, 4u);
    DRAW(canvas, gwr_list_pixels(l_, pixels, width, height, d), gwr_draw_image_ex(canvas, &img, 0, d));
}
static void gfx_fill_gradient(gw_rect r, gw_color from, gw_color to, uint32_t flags)
{
    DRAW(canvas, gwr_list_gradient(l_, r, from, to, flags), gwr_fill_gradient(canvas, r, from, to, flags));
}
static void gfx_draw_tile_layer(const gw_tile_layer *l)
{
    const gwr_image *img = l != 0 && l->size >= sizeof(gw_tile_layer) ? image(l->tiles) : 0;
    DRAW(canvas, gwr_list_tile_layer(l_, draw_image(img != 0 ? image_ref(l->tiles, img) : 0u, img, 1, 1), l, (uint32_t)canvas->lh),
         gwr_draw_tile_layer(canvas, img, l));
}

/* ---- input ---- */
uint32_t api_buttons(void)
{
    return hal_keys() & HAL_KEY_GAME_MASK; /* game buttons have the same values as GW_BUTTON_*; the system
                                            * keys are in the high bits */
}
static uint32_t in_held(void) { return buttons_now; }
static uint32_t in_pressed(void) { return buttons_now & ~buttons_prev; }
static uint32_t in_released(void) { return buttons_prev & ~buttons_now; }

/* Match (ABI 2.13, docs/netplay.md): buttons of the seats, match information, result and state hash.
 * In single player seat 0 is buttons_now and the others are 0. */
static gw_match match;
static int in_match, match_ended;
static gw_match_result match_result;
static uint32_t seat_now[GW_MAX_SEATS], seat_prev[GW_MAX_SEATS];
static uint32_t check_chain, check_count;
static uint32_t in_seat_held(uint32_t s) { return s < GW_MAX_SEATS ? seat_now[s] : 0u; }
static uint32_t in_seat_pressed(uint32_t s) { return s < GW_MAX_SEATS ? seat_now[s] & ~seat_prev[s] : 0u; }
static uint32_t in_seat_released(uint32_t s) { return s < GW_MAX_SEATS ? seat_prev[s] & ~seat_now[s] : 0u; }

/* Frames recomputed after a rollback (API_FRAME_QUIET of api_frame_seats_ex): they have already been played once, so
 * sound and rumble commands are not sent to the mixer and the motor again, but the bookkeeping for sound goes on as
 * usual (the game can read it, and it is part of the state). */
static int quiet;

/* Rumble: the strength given by the game and how many frames are left, passed to the platform every frame by
 * api_frame (combined with the setting); it is not part of the state of the game and is not recorded. */
static uint8_t rumble_strength;
static uint32_t rumble_left;
static void in_rumble(uint32_t strength, uint32_t frames)
{
    if (quiet) {
        return;
    }
    rumble_strength = (uint8_t)(strength > 255u ? 255u : strength);
    rumble_left = strength == 0u ? 0u : frames > GW_RUMBLE_MAX_FRAMES ? GW_RUMBLE_MAX_FRAMES : frames;
}
static void rumble_frame(void)
{
    if (quiet) {
        return;
    }
    hal_rumble(rumble_left > 0u && settings_rumble() ? rumble_strength : 0u);
    rumble_left -= rumble_left > 0u;
}
void api_rumble_stop(void)
{
    rumble_left = 0;
    hal_rumble(0);
}

/* The sounds played recently (asset handle and channel), for tests to read: expect sound in gw test checks whether a
 * certain sound was played within a period of time.
 * Only the latest SOUND_LOG entries are kept, and they are cleared after reading. */
#define SOUND_LOG 32u
static struct {
    uint16_t asset;
    uint8_t voice;
} sounds[SOUND_LOG];
static uint32_t sound_count;
static void sound_event(gw_handle asset, uint32_t voice)
{
    if (quiet) {
        return;
    }
    if (sound_count == SOUND_LOG) {
        memmove(&sounds[0], &sounds[1], sizeof(sounds) - sizeof(sounds[0]));
        sound_count--;
    }
    sounds[sound_count].asset = (uint16_t)asset;
    sounds[sound_count].voice = (uint8_t)voice;
    sound_count++;
}
int api_sound(uint32_t i, const char **name, uint32_t *voice)
{
    if (i >= sound_count) {
        return 0;
    }
    *name = entries[sounds[i].asset - 1u].name;
    *voice = sounds[i].voice;
    return 1;
}
void api_sounds_clear(void)
{
    sound_count = 0;
}

/* ---- audio: commands are scheduled at the sample position of this frame ---- */
static uint32_t cmd_at(void)
{
    return audio_base + (uint32_t)((uint64_t)frame_count * AUDIO_RATE / fps);
}
static int32_t mem_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    memcpy(buf, (const uint8_t *)ctx + offset, len);
    return (int32_t)len;
}
/* Bookkeeping for the channels and the music: it follows only the commands sent and the frame count, not what the
 * mixer is really playing, so it is the same on every device and in replays. */
typedef struct {
    uint32_t end;      /* the frame in which it has finished (not playing any more once frame_count gets there);
                        * UINT32_MAX when looping */
    uint32_t started;  /* the frame in which it started; automatic allocation replaces the oldest one */
    uint32_t left;     /* how many source samples are left to play (at the original speed), used to compute end again
                        * when the speed changes */
    uint32_t rate;     /* 16.16 */
    uint32_t priority;
    uint8_t playing;
} sfx_slot;
static sfx_slot sfx[GWM_SFX_VOICES];
typedef struct {
    uint32_t samples, loop_start; /* length and loop point of the sound (samples) */
    uint32_t start;               /* sample position where playback started */
    uint32_t frames;              /* how many frames have been played since then (does not advance while paused) */
    uint8_t playing, paused, loop;
    uint8_t fade_from, fade_to;   /* fade: reaches fade_to after fade_left frames */
    uint32_t fade_total, fade_left;
} music_state;
static music_state music;

/* How many frames it takes to play samples source samples at the speed rate (rounded up). */
static uint32_t frames_for(uint32_t samples, uint32_t rate)
{
    uint64_t out = ((uint64_t)samples << 16) / rate; /* number of output samples */
    return (uint32_t)((out * fps + AUDIO_RATE - 1u) / AUDIO_RATE);
}

static uint32_t sfx_is_playing(uint32_t ch)
{
    return ch < GWM_SFX_VOICES && sfx[ch].playing && frame_count < sfx[ch].end;
}

static const gwa_entry *sfx_sound(gw_handle s, gwm_sound *snd)
{
    const gwa_entry *e = entry(s, GWA_TYPE_SOUND);
    if (e == 0 || cache[s - 1] == CACHE_FAILED) {
        return 0;
    }
    if (cache[s - 1] == 0 && load_asset(s, e, 0) == 0) {
        return 0;
    }
    if (gwm_sound_open(snd, mem_read, cache[s - 1], 0) != 0) {
        logf_game("asset is not a valid sound:", e->name);
        return 0;
    }
    return e;
}

static int32_t au_play_sfx_ex(gw_handle s, const gw_sfx *p)
{
    gwm_sound snd;
    if (p == 0 || p->size < sizeof(gw_sfx) || (p->channel >= GWM_SFX_VOICES && p->channel != GW_CHANNEL_AUTO) ||
        sfx_sound(s, &snd) == 0) {
        return -1;
    }
    uint32_t ch = p->channel;
    if (ch == GW_CHANNEL_AUTO) {
        /* First look for a free one (lower numbers first); if there is none, replace the one that started earliest
         * among those whose priority is not higher than that of the new sound. */
        ch = GWM_SFX_VOICES;
        for (uint32_t i = 0; i < GWM_SFX_VOICES && ch == GWM_SFX_VOICES; i++) {
            if (!sfx_is_playing(i)) {
                ch = i;
            }
        }
        for (uint32_t i = 0; i < GWM_SFX_VOICES && !(ch < GWM_SFX_VOICES && !sfx_is_playing(ch)); i++) {
            if (sfx[i].priority <= p->priority && (ch == GWM_SFX_VOICES || sfx[i].started < sfx[ch].started)) {
                ch = i;
            }
        }
        if (ch == GWM_SFX_VOICES) {
            return -1;
        }
    }
    uint32_t rate = p->pitch <= 0 ? GWM_RATE_ONE : (uint32_t)p->pitch;
    rate = rate < GWM_RATE_MIN ? GWM_RATE_MIN : rate > GWM_RATE_MAX ? GWM_RATE_MAX : rate;
    int loop = (p->flags & GW_SOUND_LOOP) != 0;
    if (!quiet && audio_play_at(cmd_at(), ch, &snd, (uint8_t)(p->volume > 255 ? 255 : p->volume), loop, rate, 0) != 0) {
        return -1;
    }
    sfx[ch].playing = 1;
    sfx[ch].started = frame_count;
    sfx[ch].left = snd.sample_count;
    sfx[ch].rate = rate;
    sfx[ch].priority = p->priority;
    sfx[ch].end = loop ? UINT32_MAX : frame_count + frames_for(snd.sample_count, rate);
    sound_event(s, ch);
    return (int32_t)ch;
}

static int32_t au_play_sfx(gw_handle s, uint32_t ch, uint32_t vol)
{
    gw_sfx p = {sizeof(gw_sfx), ch, vol, 0, 0, 0, 0};
    return ch < GWM_SFX_VOICES && au_play_sfx_ex(s, &p) >= 0 ? 0 : -1;
}
static void au_stop_sfx(uint32_t ch)
{
    if (ch < GWM_SFX_VOICES) {
        if (!quiet) {
            (void)audio_stop_voice(cmd_at(), ch);
        }
        sfx[ch].playing = 0;
    }
}
static void au_set_sfx(uint32_t ch, uint32_t vol, gw_fixed pitch)
{
    if (!sfx_is_playing(ch)) {
        return;
    }
    if (!quiet) {
        (void)audio_voice_volume(cmd_at(), ch, (uint8_t)(vol > 255 ? 255 : vol));
    }
    if (pitch > 0) {
        uint32_t rate = (uint32_t)pitch;
        rate = rate < GWM_RATE_MIN ? GWM_RATE_MIN : rate > GWM_RATE_MAX ? GWM_RATE_MAX : rate;
        if (!quiet) {
            (void)audio_voice_rate(cmd_at(), ch, rate);
        }
        if (sfx[ch].end != UINT32_MAX) {
            /* What has been played is counted at the old speed, and the frame in which the rest finishes is computed
             * again at the new speed. */
            uint64_t played = (uint64_t)(frame_count - sfx[ch].started) * AUDIO_RATE / fps * sfx[ch].rate >> 16;
            sfx[ch].left = played < sfx[ch].left ? sfx[ch].left - (uint32_t)played : 0;
            sfx[ch].started = frame_count;
            sfx[ch].end = frame_count + frames_for(sfx[ch].left, rate);
        }
        sfx[ch].rate = rate;
    }
}
static uint32_t au_sfx_playing(uint32_t ch) { return sfx_is_playing(ch); }

/* Sample position of the music, counted in frames; when it has ended (and does not loop), returns samples. With lag,
 * the position that many samples earlier (for the position that can be heard), 0 if that is before the beginning. */
static uint32_t music_sample_lag(uint32_t lag)
{
    uint64_t pos = music.start + (uint64_t)music.frames * AUDIO_RATE / fps;
    if (pos < lag) {
        return 0;
    }
    pos -= lag;
    if (pos < music.samples) {
        return (uint32_t)pos;
    }
    if (!music.loop || music.samples <= music.loop_start) {
        return music.samples;
    }
    return music.loop_start + (uint32_t)((pos - music.samples) % (music.samples - music.loop_start));
}
static uint32_t music_sample(void) { return music_sample_lag(0); }
static uint32_t au_music_playing(void)
{
    return music.playing && music_sample() < music.samples;
}
static int32_t au_play_music_ex(gw_handle m, const gw_music *p)
{
    const gwa_entry *e = entry(m, GWA_TYPE_SOUND);
    gwm_sound snd;
    if (e == 0 || p == 0 || p->size < sizeof(gw_music)) {
        return -1;
    }
    int loop = (p->flags & GW_SOUND_LOOP) != 0;
    uint32_t start = (uint32_t)((uint64_t)p->start_ms * AUDIO_RATE / 1000u);
    /* a recomputed frame only reads the header to work out the start position and does not replace the
     * stream that is playing */
    if ((quiet ? stream_probe(&pack, assets_base + e->offset, &start, &snd) : stream_open(&pack, assets_base + e->offset, loop, &start, &snd)) != 0) {
        logf_game("asset is not a valid sound:", e->name);
        return -1;
    }
    uint8_t volume = p->fade_frames != 0 ? 0 : music_volume;
    if (!quiet && audio_play_at(cmd_at(), GWM_MUSIC_VOICE, &snd, volume, loop, GWM_RATE_ONE, start) != 0) {
        return -1;
    }
    music.samples = snd.sample_count;
    music.loop_start = snd.loop_start;
    music.start = start;
    music.frames = 0;
    music.playing = 1;
    music.paused = 0;
    music.loop = (uint8_t)loop;
    music.fade_from = 0;
    music.fade_to = music_volume;
    music.fade_total = music.fade_left = p->fade_frames;
    sound_event(m, GWM_MUSIC_VOICE);
    return 0;
}
static int32_t au_play_music(gw_handle m, uint32_t loop)
{
    gw_music p = {sizeof(gw_music), loop != 0 ? GW_SOUND_LOOP : 0u, 0, 0};
    return au_play_music_ex(m, &p);
}
static void au_stop_music(void)
{
    if (!quiet) {
        (void)audio_stop_voice(cmd_at(), GWM_MUSIC_VOICE);
    }
    music.playing = 0;
    music.fade_left = 0;
}
static void au_pause_music(uint32_t paused)
{
    if (music.playing && music.paused != (paused != 0)) {
        music.paused = paused != 0;
        if (!quiet) {
            (void)audio_voice_pause(cmd_at(), GWM_MUSIC_VOICE, music.paused);
        }
    }
}
static uint32_t au_music_position(void)
{
    if (!au_music_playing()) {
        return 0;
    }
    /* The position that can be heard: subtract the delay between mixing and the sound coming out
     * (HAL_AUDIO_LATENCY_MS of the platform). Only for drawing; it does not affect the state of the game. */
    return (uint32_t)((uint64_t)music_sample_lag(HAL_AUDIO_LATENCY_MS * AUDIO_RATE / 1000u) * 1000u / AUDIO_RATE);
}
static uint8_t master_volume(void)
{
    return (uint8_t)((uint32_t)game_volume * settings_volume() / 255u);
}
static void au_volume(uint32_t v)
{
    game_volume = (uint8_t)(v > 255 ? 255 : v);
    if (!quiet) {
        (void)audio_master(cmd_at(), master_volume());
    }
}
static void au_music_volume(uint32_t v)
{
    music_volume = (uint8_t)(v > 255 ? 255 : v);
    music.fade_left = 0; /* setting the volume directly cancels a fade in progress */
    if (!quiet) {
        (void)audio_voice_volume(cmd_at(), GWM_MUSIC_VOICE, music_volume);
    }
}
static void au_fade_music(uint32_t v, uint32_t frames)
{
    if (frames == 0) {
        au_music_volume(v);
        return;
    }
    music.fade_from = music_volume;
    music.fade_to = (uint8_t)(v > 255 ? 255 : v);
    music.fade_total = music.fade_left = frames;
}
/* Every frame before UPDATE: advance the position of the music and the volume fade. */
static void audio_frame(void)
{
    if (music.playing && !music.paused) {
        music.frames++;
    }
    if (music.fade_left != 0) {
        music.fade_left--;
        uint32_t done = music.fade_total - music.fade_left;
        music_volume = (uint8_t)(music.fade_from + ((int32_t)music.fade_to - music.fade_from) * (int32_t)done / (int32_t)music.fade_total);
        if (!quiet) {
            (void)audio_voice_volume(cmd_at(), GWM_MUSIC_VOICE, music_volume);
        }
    }
}

/* ---- assets ---- */
static gw_handle as_open(const char *name)
{
    for (uint32_t i = 0; name != 0 && i < entry_count; i++) {
        if (strncmp(entries[i].name, name, GWA_NAME_LEN) == 0) {
            return i + 1;
        }
    }
    if (name != 0) {
        log_printf("game: asset not found: %s\n", name);
    }
    return 0;
}
/* Releases a cached asset: images and bitmap fonts go back to the heap and are read from the card again when next drawn. An
 * asset that failed to cache (not enough heap) loses that mark, so it is tried again. HD images stay in HD memory until
 * something else needs the space, so an image that is drawn again soon does not have to be read again.
 * Sounds are not released: the mixer plays from a command queue and may still read that memory after a stop. Smooth fonts are
 * not released either (there are few, and they are always needed).
 * Snapshots hold the heap and the cache table together, so the two still match after a rollback; HD memory is not rolled
 * back, see api_snapshot_load. */
static void as_close(gw_handle h)
{
    const gwa_entry *e = entry(h, 0);
    if (e == 0 || cache[h - 1] == 0) {
        return;
    }
    if (cache[h - 1] == CACHE_FAILED) {
        cache[h - 1] = 0;
        return;
    }
    if (e->type != GWA_TYPE_IMAGE && e->type != GWA_TYPE_FONT) {
        return;
    }
#if HAL_SCALED_SCREEN
    if (in_pool(cache[h - 1])) {
        for (uint32_t i = 0; i < pool_block_count; i++) {
            if (pool_blocks[i].owner == h) {
                pool_blocks[i].idle = ++pool_closed;
            }
        }
        cache[h - 1] = 0;
        return;
    }
#endif
    draw_flush();
    heap_free(cache[h - 1]);
    cache[h - 1] = 0;
}
static int32_t as_read(gw_handle h, uint32_t offset, void *buf, uint32_t len)
{
    const gwa_entry *e = entry(h, 0);
    if (e == 0 || buf == 0) {
        return -1;
    }
    if (offset >= e->size) {
        return 0;
    }
    if (len > e->size - offset) {
        len = e->size - offset;
    }
    return read_at(assets_base + e->offset + offset, buf, len) ? (int32_t)len : -1;
}
static uint32_t as_length(gw_handle h)
{
    const gwa_entry *e = entry(h, 0);
    return e != 0 ? e->size : 0;
}
/* Preload: images and sound effects are read into the cache (the same as when they are first used); streamed music,
 * palettes and data are not cached and count as successful right away. */
static int32_t as_preload(gw_handle h)
{
    const gwa_entry *e = entry(h, 0);
    if (e == 0) {
        return -1;
    }
    if (e->type == GWA_TYPE_IMAGE) {
        return image(h) != 0 ? 0 : -1;
    }
    if (e->type == GWA_TYPE_FONT) {
        return font_asset(h) != 0 ? 0 : -1;
    }
    if (e->type == GWA_TYPE_TFONT) {
        return tfont_for(h) != 0 ? 0 : -1;
    }
    if (e->type != GWA_TYPE_SOUND) {
        return 0;
    }
    gwa_sound hdr;
    if (e->size < sizeof(hdr) || !read_at(assets_base + e->offset, &hdr, sizeof(hdr)) || hdr.magic != GWA_SOUND_MAGIC) {
        return -1;
    }
    if (hdr.kind != GWA_SOUND_SFX || cache[h - 1] != 0) {
        return hdr.kind != GWA_SOUND_SFX || cache[h - 1] != CACHE_FAILED ? 0 : -1;
    }
    return load_asset(h, e, 0) != 0 ? 0 : -1;
}

/* ---- storage: the A/B logic is in services/save.c ---- */
static int32_t st_load(uint32_t slot, void *buf, uint32_t len)
{
    if (slot > 3 || (buf == 0 && len != 0)) {
        return -1;
    }
    int32_t n = save_load(slot, buf, len);
    return n < 0 ? -1 : (n < (int32_t)len ? n : (int32_t)len);
}
static int32_t st_save(uint32_t slot, const void *buf, uint32_t len)
{
    if (slot > 3) {
        return -1;
    }
    int32_t rc = save_store(slot, buf, len);
    if (rc < 0) {
        log_printf("game: save to slot %u failed\n", (unsigned)slot);
    }
    return rc;
}

/* During a match save data reads as empty, writes return success as usual but are not stored, and records
 * are not accepted: every handheld has different save data, and reading it would make the computations
 * diverge (docs/netplay.md). */
static int32_t match_load(uint32_t slot, void *buf, uint32_t len)
{
    (void)slot;
    (void)buf;
    (void)len;
    return -1;
}
static int32_t match_save(uint32_t slot, const void *buf, uint32_t len)
{
    (void)buf;
    return slot > 3 ? -1 : (int32_t)len;
}
static void match_rec_begin(uint32_t mode) { (void)mode; }
static int32_t match_rec_submit(uint32_t mode, int32_t score)
{
    (void)mode;
    (void)score;
    return -1;
}
static uint32_t match_rec_lines(uint32_t mode, gw_record_line *out, uint32_t max)
{
    (void)mode;
    (void)out;
    (void)max;
    return 0;
}
static int32_t match_rec_unlock(uint32_t a)
{
    (void)a;
    return 0;
}
static int32_t match_rec_unlocked(uint32_t a)
{
    (void)a;
    return 0;
}
static uint32_t match_rec_today(void) { return 0; }

/* ---- match ---- */
static uint32_t mt_info(gw_match *out)
{
    if (!in_match || out == 0 || out->size < 8u) {
        return 0;
    }
    uint32_t size = out->size < sizeof(match) ? out->size : (uint32_t)sizeof(match);
    memcpy((uint8_t *)out + 4, (const uint8_t *)&match + 4, size - 4u);
    return 1;
}
static void mt_end(const gw_match_result *r)
{
    if (in_match && !match_ended && r != 0 && r->size >= sizeof(gw_match_result)) {
        match_result = *r;
        match_result.size = sizeof(match_result);
        match_ended = 1;
    }
}
static int32_t mt_set_seat_data(const void *data, uint32_t len)
{
    if (in_match || len > GW_SEAT_DATA || (data == 0 && len != 0)) {
        return -1;
    }
    return save_store(5, data, len) < 0 ? -1 : 0;
}
static void mt_check(const void *state, uint32_t len)
{
    if (!in_match || state == 0 || frame_count % 30u != 0u) {
        return;
    }
    uint32_t crc = gw_crc32_update(0, state, len);
    uint8_t b[8] = {(uint8_t)frame_count, (uint8_t)(frame_count >> 8), (uint8_t)(frame_count >> 16),
                    (uint8_t)(frame_count >> 24), (uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16),
                    (uint8_t)(crc >> 24)};
    check_chain = gw_crc32_update(check_chain, b, sizeof(b));
    check_count++;
}

/* "Online play" in the start menu (ABI 2.15, docs/netplay.md): whether it is possible is decided by the platforms that
 * can go online (when the store module is compiled in, its version is linked). When the game requests it, the mode is
 * remembered, and after this frame game.c makes the game exit and hands over to the match page of the system. */
__attribute__((weak)) uint32_t api_online_status(void)
{
    return GW_ONLINE_NONE;
}
static int32_t online_mode = -1;
int32_t api_online_request(void) { return online_mode; }
static int32_t mt_online(uint32_t mode)
{
    if (in_match || mode >= 4u || api_online_status() != GW_ONLINE_READY) {
        return -1;
    }
    online_mode = (int32_t)mode;
    return 0;
}

/* ---- time ---- */
static uint32_t tm_frame(void) { return frame_count; }
static uint32_t tm_random(void) { return gw_rng_next(&rng); }
static uint32_t tm_seed(void) { return rng_seed; }

/* ---- mem ---- */
static void *mem_alloc(uint32_t bytes)
{
    void *p = heap_alloc(bytes);
    if (p == 0) {
        log_printf("game: heap: %u bytes requested, %u free\n", (unsigned)bytes, (unsigned)heap_available());
    }
    return p;
}
static void mem_free(void *p)
{
    if (heap_free(p) != 0) {
        log_printf("game: free of a pointer that is not allocated: 0x%08x\n", (unsigned)(uintptr_t)p);
    }
}
static uint32_t mem_heap_free(void) { return heap_available(); }

/* ---- sys, debug ---- */
static void sys_exit(void) { exit_requested = 1; }
static uint32_t sys_width(void) { return (uint32_t)screen_w; }
static uint32_t sys_height(void) { return (uint32_t)screen_h; }
/* Draw cost per frame (sdk/src/core/gw_render.h): that of the last frame, and that of the highest frame
 * since the game started. */
static uint32_t draw_last, draw_peak, draw_peak_frame;
static api_frame_times last_times; /* time spent in each part of the last frame, used for logging slow frames */
static pace draw_pace;             /* budget 0: the budget stays as the device has it */

static uint32_t draw_budget_now(void)
{
    return draw_pace.budget != 0u ? draw_pace.budget : (uint32_t)((uint64_t)hal_device_info()->draw_budget * 60u / fps);
}
static uint32_t heap_size;

/* The effects of the game (runtime/effects.h). While the game runs they are only turned off, because effects that come and
 * go look worse than having one less; a new screen mode starts over. */
static uint32_t effects_on, effects_seen;
static void screen_changed(void)
{
    layer_pixels = (uint32_t)canvas->width * (uint32_t)canvas->height;
    effects_seen = 0;
}
static int32_t sys_effect_on(const gw_effect_list *list, uint32_t i)
{
    device_queried = 1;
    if (list == 0 || list->size < sizeof(gw_effect_list) || list->cost == 0 || i >= list->count || i >= GW_EFFECTS_MAX || canvas->bpp != 4u) {
        return 0;
    }
    const uint32_t fixed = hal_device_info()->effects_fixed;
    const uint32_t fit = fixed != 0u ? fixed & ~EFFECTS_FIXED : effects_fit(list, layer_pixels, draw_budget_now());
    effects_on = effects_seen ? effects_on & fit : fit;
    effects_seen = 1;
    return (int32_t)(effects_on >> i & 1u);
}

int api_device_queried(void) { return device_queried; }
int api_language_queried(void) { return language_queried; }
static uint32_t sys_buttons(void)
{
    device_queried = 1;
    return hal_device_info()->buttons;
}
/* A promotional video is being recorded (GW_INFO_RECORDING): only set by headless recording in the Host Runtime. */
static uint8_t recording;
void api_set_recording(int on) { recording = on != 0; }
static uint32_t sys_info(uint32_t key)
{
    if (key == GW_INFO_RECORDING) {
        return recording; /* not a difference between devices, so there is no need to check again on other platforms */
    }
    if (key == GW_INFO_LANGUAGE) {
        language_queried = 1; /* not a difference between devices: checked in other languages, not on other platforms */
        return settings_language();
    }
    if (key == GW_INFO_ONLINE) {
        return api_online_status(); /* only decides what the menu shows; always GW_ONLINE_NONE in gw test */
    }
    device_queried = 1;
    switch (key) {
    case GW_INFO_EFFECTS:
        return hal_device_info()->effects;
    case GW_INFO_DRAW_BUDGET:
        return draw_budget_now();
    case GW_INFO_DRAW_LAST:
        return draw_last;
    case GW_INFO_DENSITY:
        return screen_game_density();
    case GW_INFO_SCREEN_MODE:
        return screen_mode_now();
    case GW_INFO_SCALE: {
        uint32_t n, d;
        screen_game_scale(&n, &d);
        return (uint32_t)((uint64_t)n * 65536u / d);
    }
    case GW_INFO_HD_MEMORY:
        return tfont_pooled() ? pool_size() : 0u;
    default:
        return 0;
    }
}
static const char *sys_device(void)
{
    device_queried = 1;
    return hal_device_info()->id != 0 ? hal_device_info()->id : "unknown";
}
static const gw_layout *sys_layout(void)
{
    device_queried = 1;
    return layout_for(hal_device_info()->id);
}
static const char *sys_menu_key(void)
{
    device_queried = 1;
    return menu_key_for(hal_device_info()->id);
}
static void dbg_log(const char *text) { log_printf("game: %s\n", text != 0 ? text : "(null)"); }
static uint32_t dbg_cycles(void) { return hal_cycles(); }
static void dbg_export(const char *key, const void *data, uint32_t len)
{
    if (key == 0 || data == 0 || strlen(key) > 31 || len > STATE_LEN) {
        log_puts("game: export_state: key must be 1..31 bytes and data at most 256 bytes\n");
        return;
    }
    uint32_t i = 0;
    while (i < state_count && strcmp(states[i].key, key) != 0) {
        i++;
    }
    int fresh = i == state_count;
    if ((fresh && state_count == MAX_STATE) || ((fresh || len > states[i].cap) && len > STATE_POOL - pool_used)) {
        /* No room: remember it (written to the log only the first time, so that the log is not flooded every frame),
         * and gw test names the key when it reports the error. */
        if (state_dropped++ == 0) {
            strcpy(state_dropped_key, key);
            log_printf("game: export_state: no room for %s (at most %u keys and %u bytes in all)\n", key, (unsigned)MAX_STATE,
                       (unsigned)STATE_POOL);
        }
        return;
    }
    if (fresh) {
        state_count++;
        strcpy(states[i].key, key);
        states[i].cap = 0;
    }
    if (len > states[i].cap) {
        /* exported for the first time, or longer than before: allocate a new piece of the data area (the old
         * piece is no longer used) */
        states[i].off = (uint16_t)pool_used;
        states[i].cap = (uint16_t)len;
        pool_used += len;
    }
    memcpy(&state_pool[states[i].off], data, len);
    states[i].len = (uint16_t)len;
}

int api_state_dropped(const char **first)
{
    *first = state_dropped_key;
    return (int)state_dropped;
}

/* ---- Breakdown of the draw cost (HAL_DRAW_PARTS, only compiled in for gw test and gw run on the desktop) ----
 * Records how much each way of drawing and each asset cost in a frame and keeps the values of the frame with the
 * highest draw cost, so that the most expensive items can be reported when the budget is exceeded.
 * Reason: with only a total, the author of a game has to switch things off layer by layer to find out what is
 * expensive. It wraps the function table, and the drawing itself does not change. */
#if HAL_DRAW_PARTS
static api_draw_part parts[API_DRAW_PARTS], peak_parts[API_DRAW_PARTS];
static void part_add(const char *what, gw_handle asset, uint32_t before)
{
    const char *name = asset != 0 && asset <= entry_count ? entries[asset - 1].name : "";
    int blended = canvas->blend != GW_BLEND_NONE;
    uint32_t i = 0;
    while (i < API_DRAW_PARTS && parts[i].calls != 0 && (parts[i].what != what || parts[i].asset != name || parts[i].blended != blended)) {
        i++;
    }
    if (i < API_DRAW_PARTS) { /* what does not fit is not recorded: by the time there are this many kinds, the first
                               * ones have long been in the table */
        parts[i].what = what;
        parts[i].asset = name;
        parts[i].blended = blended;
        parts[i].calls++;
        parts[i].cost += canvas->cost - before;
    }
}
static void parts_reset(void) { memset(parts, 0, sizeof(parts)); }
static void parts_keep(void) { memcpy(peak_parts, parts, sizeof(parts)); }
const api_draw_part *api_draw_parts(void) { return peak_parts; }
/* Wraps one drawing function: remembers the draw cost first, and after drawing assigns the
 * difference to this function. */
#define PART(name, what, asset, params, args) \
    static void part_##name params \
    { \
        uint32_t before = canvas->cost; \
        gfx_##name args; \
        part_add(what, asset, before); \
    }
static const char *image_kind(const gw_image_draw *d)
{
    int moved = d != 0 && d->size >= GW_IMAGE_DRAW_LEAST &&
                (d->angle != 0 || (d->scale_x != 0 && d->scale_x != GW_FX_ONE) || (d->scale_y != 0 && d->scale_y != GW_FX_ONE));
    return moved ? "rotated or scaled image" : "image";
}
static const char *text_kind(const gw_text_draw *d) { return d != 0 && d->size >= sizeof(gw_text_draw) && (d->flags & GW_TEXT_OUTLINE) != 0 ? "text with an outline" : "text"; }
PART(clear, "clear", 0, (gw_color c), (c))
PART(fill_rect, "filled rectangle", 0, (gw_rect r, gw_color c), (r, c))
PART(draw_image, "image", h, (gw_handle h, uint32_t f, int32_t x, int32_t y, uint32_t flags), (h, f, x, y, flags))
PART(draw_text, "text", h, (gw_handle h, int32_t x, int32_t y, const char *s, gw_color c), (h, x, y, s, c))
PART(draw_tiles, "tile map", h, (gw_handle h, const uint8_t *m, uint32_t w, uint32_t n, int32_t x, int32_t y), (h, m, w, n, x, y))
PART(draw_line, "line", 0, (int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color c), (x0, y0, x1, y1, c))
PART(draw_rect, "rectangle outline", 0, (gw_rect r, gw_color c), (r, c))
PART(draw_circle, "circle", 0, (int32_t x, int32_t y, int32_t r, gw_color c, uint32_t fill), (x, y, r, c, fill))
PART(fill_triangle, "triangle", 0, (int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color c), (x0, y0, x1, y1, x2, y2, c))
PART(draw_image_ex, image_kind(d), h, (gw_handle h, uint32_t f, const gw_image_draw *d), (h, f, d))
PART(draw_canvas, "canvas", 0, (gw_handle h, const gw_image_draw *d), (h, d))
PART(draw_pixels, "pixels", 0, (const gw_color *p, uint32_t w, uint32_t h, const gw_image_draw *d), (p, w, h, d))
PART(fill_gradient, "gradient", 0, (gw_rect r, gw_color a, gw_color b, uint32_t f), (r, a, b, f))
PART(draw_tile_layer, "tile layer", l != 0 ? l->tiles : 0, (const gw_tile_layer *l), (l))
PART(fill_shape, "smooth shape", 0, (const gw_shape *s), (s))
PART(canvas_blur, "canvas blur", 0, (gw_handle h, gw_fixed r), (h, r))
PART(draw_text_ex, text_kind(d), h, (gw_handle h, const char *s, const gw_text_draw *d), (h, s, d))
#define GFX(name) part_##name
#else
#define parts_reset() ((void)0)
#define parts_keep() ((void)0)
#define GFX(name) gfx_##name
#endif

static const gw_gfx_api gfx = {sizeof(gw_gfx_api), GFX(clear), GFX(fill_rect), gfx_set_clip, gfx_set_palette,
                               GFX(draw_image), GFX(draw_text), GFX(draw_tiles),
                               gfx_set_origin, gfx_set_blend, GFX(draw_line), GFX(draw_rect), GFX(draw_circle),
                               GFX(fill_triangle), gfx_image_info, GFX(draw_image_ex), gfx_canvas_create, gfx_canvas_free,
                               gfx_set_target, GFX(draw_canvas), GFX(draw_pixels), GFX(fill_gradient), GFX(draw_tile_layer),
                               gfx_text_width, gfx_canvas_create_hd, GFX(fill_shape), GFX(canvas_blur),
                               GFX(draw_text_ex), gfx_text_width_ex};
static const gw_input_api input = {sizeof(gw_input_api), in_held, in_pressed, in_released, in_rumble,
                                   in_seat_held, in_seat_pressed, in_seat_released};
static const gw_audio_api audio = {sizeof(gw_audio_api), au_play_sfx, au_stop_sfx, au_play_music, au_stop_music,
                                   au_volume, au_music_volume, au_play_sfx_ex, au_set_sfx, au_sfx_playing,
                                   au_play_music_ex, au_pause_music, au_music_position, au_music_playing, au_fade_music};
static const gw_assets_api assets = {sizeof(gw_assets_api), as_open, as_close, as_read, as_length, as_preload};
static const gw_storage_api storage = {sizeof(gw_storage_api), st_load, st_save};
static const gw_time_api timeapi = {sizeof(gw_time_api), tm_frame, tm_random, tm_seed};
static const gw_mem_api mem = {sizeof(gw_mem_api), mem_alloc, mem_free, mem_heap_free};
static const gw_sys_api sys = {sizeof(gw_sys_api), sys_exit, sys_width, sys_height, sys_buttons, sys_info, sys_device,
                                sys_layout, sys_menu_key, sys_effect_on};
static const gw_debug_api debug = {sizeof(gw_debug_api), dbg_log, dbg_cycles, dbg_export};
static const gw_match_api match_api = {sizeof(gw_match_api), mt_info, mt_end, mt_set_seat_data, mt_check, mt_online};
static const gw_api api = {GW_ABI_MAJOR, GW_ABI_MINOR, sizeof(gw_api), &gfx, &input, &audio, &assets,
                           &storage, &timeapi, &mem, &sys, &debug, &records_api, &match_api};
/* During a match the storage and records sub-tables are replaced; the rest is the same. */
static const gw_storage_api match_storage = {sizeof(gw_storage_api), match_load, match_save};
static const gw_records_api match_records = {sizeof(gw_records_api), match_rec_begin, match_rec_submit, match_rec_lines,
                                             match_rec_unlock, match_rec_unlocked, match_rec_today};
static const gw_api api_in_match = {GW_ABI_MAJOR, GW_ABI_MINOR, sizeof(gw_api), &gfx, &input, &audio, &assets,
                                    &match_storage, &timeapi, &mem, &sys, &debug, &match_records, &match_api};
static const gw_api *cur_api = &api;

/* ---- Running ---- */

static void close_pack(void)
{
    if (pack_is_open) {
        hal_file_close(&pack);
        pack_is_open = 0;
    }
}

static int read_directory(loaded_game *g)
{
    entry_count = 0;
    assets_base = g->assets_offset;
    if (g->assets_size == 0) {
        return 0;
    }
    gwa_dir dir;
    if (g->assets_size < sizeof(dir) || !read_at(assets_base, &dir, sizeof(dir)) || dir.magic != GWA_DIR_MAGIC ||
        dir.count > (g->assets_size - sizeof(dir)) / sizeof(gwa_entry)) {
        log_format(g->reason, sizeof(g->reason), "asset directory is damaged");
        return -1;
    }
    if (dir.count > API_MAX_ASSETS) {
        log_format(g->reason, sizeof(g->reason), "%u assets, the limit is %u", (unsigned)dir.count,
                   (unsigned)API_MAX_ASSETS);
        return -1;
    }
    if (!read_at(assets_base + sizeof(dir), entries, dir.count * sizeof(gwa_entry))) {
        log_format(g->reason, sizeof(g->reason), "cannot read the asset directory");
        return -1;
    }
    for (uint32_t i = 0; i < dir.count; i++) {
        if (entries[i].offset > g->assets_size || entries[i].size > g->assets_size - entries[i].offset ||
            entries[i].name[GWA_NAME_LEN - 1] != '\0') {
            log_format(g->reason, sizeof(g->reason), "asset directory is damaged");
            return -1;
        }
    }
    entry_count = dir.count;
    return 0;
}

const gw_api *api_start(loaded_game *g, const char *path, gwr_canvas *c, uint32_t seed)
{
    pack_is_open = 0;
    if (g->assets_size != 0) {
        if (hal_file_open(&pack, path, HAL_OPEN_READ) != 0) {
            log_format(g->reason, sizeof(g->reason), "cannot open %s", path);
            return 0;
        }
        pack_is_open = 1;
    }
    if (read_directory(g) != 0) {
        close_pack();
        return 0;
    }
    memset(cache, 0, sizeof(cache));
    memset(states, 0, sizeof(states));
    state_count = 0;
    pool_used = 0;
    state_dropped = 0;
    state_dropped_key[0] = '\0';
    heap_size = (uint32_t)(g->heap_end - g->heap_start);
    heap_init(g->heap_start, heap_size);
    mem_start = g->data_start;
    mem_end = g->heap_end;
    /* For a game without an id (one linked statically into the Host Runtime) the caller chooses the save directory
     * with save_select_dir. */
    if (g->header.id[0] != '\0' && save_select(g->header.id) != 0) {
        log_printf("game: cannot create the save directory for %s\n", g->header.id);
    }
    (void)records_start(path, g->records_offset, g->records_size, g->header.fps);
    canvas = c;
    gwr_init(canvas, canvas->pixels, canvas->width, canvas->height, canvas->bpp);
    memset(canvases, 0, sizeof(canvases)); /* the pixels of the canvases were in the heap, and heap_init has
                                            * already reclaimed all of it */
#if HAL_SCALED_SCREEN
    pool_block_count = pool_peak = pool_closed = pool_reads = 0; /* reclaim all HD memory too */
#endif
    draw_reset();
    target = 0;
    screen_w = canvas->width;
    screen_h = canvas->height;
    screen_changed();
    entry_fn = g->entry;
    fps = g->header.fps;
    pace_start(&draw_pace, hal_device_info()->live_budget ? (uint32_t)((uint64_t)hal_device_info()->draw_budget * 60u / fps) : 0u);
    frame_count = 0;
    rumble_left = 0;
    buttons_now = buttons_prev = 0;
    memset(seat_now, 0, sizeof(seat_now));
    memset(seat_prev, 0, sizeof(seat_prev));
    in_match = match_ended = 0;
    memset(&match, 0, sizeof(match));
    memset(&match_result, 0, sizeof(match_result));
    check_chain = check_count = 0;
    cur_api = &api;
    exit_requested = 0;
    rng_seed = seed;
    gw_rng_seed(&rng, seed);
    game_volume = 255;
    music_volume = 255;
    memset(sfx, 0, sizeof(sfx));
    memset(&music, 0, sizeof(music));
    draw_last = draw_peak = draw_peak_frame = 0;
#if HAL_DRAW_PARTS && HAL_SCALED_SCREEN
    redrawn_peak = redrawn_frame = 0;
#endif
    sound_count = 0;
    audio_base = audio_position();
    (void)audio_master(AUDIO_ASAP, settings_volume());
    (void)audio_gains(AUDIO_ASAP, settings_sfx_gain(), settings_music_gain());
    hal_display_idle(stream_idle); /* the music stream refills in the idle time while waiting for the screen refresh */
    return &api;
}

const gw_api *api_match_start(const gw_match *m)
{
    match = *m;
    match.size = sizeof(match);
    if (match.seats == 0 || match.seats > GW_MAX_SEATS) {
        match.seats = match.seats == 0 ? 1u : GW_MAX_SEATS;
    }
    for (uint32_t s = match.seats; s < GW_MAX_SEATS; s++) {
        match.kind[s] = GW_SEAT_CPU;
    }
    in_match = 1;
    cur_api = &api_in_match;
    return cur_api;
}

int api_match_result(gw_match_result *out)
{
    if (match_ended) {
        *out = match_result;
    }
    return match_ended;
}

uint32_t api_match_check(uint32_t *count)
{
    *count = check_count;
    return check_chain;
}

void api_system_volume_changed(void)
{
    (void)audio_master(AUDIO_ASAP, master_volume());
    (void)audio_gains(AUDIO_ASAP, settings_sfx_gain(), settings_music_gain());
}

uint32_t api_screen_mode(uint32_t mode)
{
    gfx_set_target(0);
    draw_here();
    uint32_t m = screen_set_mode(mode);
    screen_w = canvas->lw;
    screen_h = canvas->lh;
    screen_changed();
    return m;
}

int32_t api_event(gw_event ev, uint32_t arg)
{
    draw_here(); /* events draw directly */
    int32_t rc = entry_fn(cur_api, ev, arg);
    gfx_set_target(0); /* back to the screen after the event: the system goes on to show it or
                        * to draw the system menu */
    return rc;
}

static int run_frame(void);
static int skip_render; /* this frame does only UPDATE, no RENDER (API_FRAME_NO_RENDER) */

int api_frame(uint32_t buttons)
{
    uint16_t seats[GW_MAX_SEATS] = {(uint16_t)buttons};
    return api_frame_seats(seats);
}

int api_frame_seats_ex(const uint16_t *in, uint32_t flags)
{
    skip_render = (flags & API_FRAME_NO_RENDER) != 0u;
    quiet = (flags & API_FRAME_QUIET) != 0u;
    int r = api_frame_seats(in);
    skip_render = 0;
    quiet = 0;
    return r;
}

int api_frame_seats(const uint16_t *in)
{
    uint32_t mask = hal_device_info()->buttons;
    uint32_t n = in_match ? match.seats : 1u;
    if (in_match) {
        mask &= ~GW_BUTTON_START; /* in a match START belongs to the system */
    }
    for (uint32_t s = 0; s < GW_MAX_SEATS; s++) {
        seat_prev[s] = seat_now[s];
        uint32_t v = s < n ? in[s] : 0u;
        if (in_match && (v & API_SEAT_LEFT) != 0u && match.kind[s] == GW_SEAT_HUMAN) {
            match.kind[s] = GW_SEAT_LEFT;
            api_event(GW_EVENT_SEAT_LEFT, s);
        }
        seat_now[s] = in_match && match.kind[s] != GW_SEAT_HUMAN ? 0u : v & mask;
    }
    buttons_prev = seat_prev[0];
    buttons_now = seat_now[0];
    return run_frame();
}

static int run_frame(void)
{
    if (frame_count != 0) {
        audio_frame(); /* no time has passed before frame 0 */
    }
    canvas->cost = 0;
    parts_reset();
    redrawn_reset();
    uint32_t t0 = hal_micros();
    draw_begin(canvas, hal_draw_bands(), !in_match); /* a match copies the canvases for every snapshot */
    entry_fn(cur_api, GW_EVENT_UPDATE, 0);
    rumble_frame();
    uint32_t t1 = hal_micros();
    if (!skip_render) {
        entry_fn(cur_api, GW_EVENT_RENDER, 0);
    }
    gfx_set_target(0); /* switches back to the screen automatically when RENDER ends */
    draw_end();
    uint32_t t2 = hal_micros();
    draw_last = canvas->cost;
    if (draw_last > draw_peak) {
        draw_peak = draw_last;
        draw_peak_frame = frame_count;
        parts_keep();
    }
    redrawn_keep();
    frame_count++;
    stream_service();
    if (pack_bad()) {
        pack_stop(); /* found while reading ahead */
    }
    last_times.update = t1 - t0;
    last_times.render = t2 - t1 + draw_gpu_micros();
    last_times.gpu = draw_gpu_micros();
    last_times.music = hal_micros() - t2;
    return exit_requested;
}

uint32_t api_frames(void)
{
    return frame_count;
}

void api_render(void)
{
    if (frame_count == 0) {
        return;
    }
    canvas->cost = 0;
    parts_reset();
    uint32_t t0 = hal_micros();
    frame_count--; /* RENDER sees the same frame number as in run_frame (where it has not been increased yet) */
    draw_begin(canvas, hal_draw_bands(), !in_match); /* a match copies the canvases for every snapshot */
    entry_fn(cur_api, GW_EVENT_RENDER, 0);
    frame_count++;
    gfx_set_target(0);
    draw_end();
    draw_last = canvas->cost;
    if (draw_last > draw_peak) {
        draw_peak = draw_last;
        draw_peak_frame = frame_count - 1u;
        parts_keep();
    }
    last_times.render = hal_micros() - t0;
}

/* ---- Snapshots for rollback (docs/netplay.md, local prediction) ----
 * A snapshot is the whole state of the game between two frames: the game region from the end of the instructions (they
 * never change, and in the sandbox their pages cannot be written) to the highest place of the heap used so far, plus the
 * system state that game logic depends on (snap_head below). Left out: the heap that was never used (copying it would
 * take most of the time and space, as games ask for much more than they use), the mixer and the motor (replayed frames send no commands), HD memory
 * (only a cache, see api_snapshot_load), exported state (only for tests) and statistics such as draw cost. Not supported
 * when the game is linked into the system (desktop), because its data is not in one block. */
typedef struct snap_head {
    uint32_t frame_count, buttons_now, buttons_prev;
    int32_t exit_requested;
    gw_rng rng;
    uint8_t game_volume, music_volume;
    uint32_t seat_now[GW_MAX_SEATS], seat_prev[GW_MAX_SEATS];
    gw_match match;
    int32_t match_ended;
    gw_match_result match_result;
    uint32_t check_chain, check_count;
    sfx_slot sfx[GWM_SFX_VOICES];
    music_state music;
    canvas_slot_t canvases[MAX_CANVASES];
    /* The drawing state that the game set on the screen canvas and that stays from frame to frame */
    int32_t clip[8], origin_x, origin_y;
    uint8_t blend;
    uint16_t blend_weight;
    uint32_t palette[256];
#if !HAL_STATIC_GAME
    heap_state heap;
#endif
    void *cache[API_MAX_ASSETS];
} snap_head;
#define SNAP_HEAD (((uint32_t)sizeof(snap_head) + 15u) & ~15u)

#define SNAP_SIZE(end) ((end) > mem_start ? SNAP_HEAD + (((uint32_t)((end) - mem_start) + 15u) & ~15u) : 0u)

uint32_t api_snapshot_size(void)
{
#if HAL_STATIC_GAME
    return 0;
#else
    return SNAP_SIZE(heap_reach());
#endif
}

uint32_t api_snapshot_max(void)
{
#if HAL_STATIC_GAME
    return 0;
#else
    return SNAP_SIZE(mem_end);
#endif
}

void api_snapshot_save(void *buf)
{
#if !HAL_STATIC_GAME
    snap_head *h = buf;
    h->frame_count = frame_count;
    h->buttons_now = buttons_now;
    h->buttons_prev = buttons_prev;
    h->exit_requested = exit_requested;
    h->rng = rng;
    h->game_volume = game_volume;
    h->music_volume = music_volume;
    memcpy(h->seat_now, seat_now, sizeof(seat_now));
    memcpy(h->seat_prev, seat_prev, sizeof(seat_prev));
    h->match = match;
    h->match_ended = match_ended;
    h->match_result = match_result;
    h->check_chain = check_chain;
    h->check_count = check_count;
    memcpy(h->sfx, sfx, sizeof(sfx));
    h->music = music;
    memcpy(h->canvases, canvases, sizeof(canvases));
    const int32_t clip[8] = {canvas->lclip_x0, canvas->lclip_y0, canvas->lclip_x1, canvas->lclip_y1,
                             canvas->clip_x0,  canvas->clip_y0,  canvas->clip_x1,  canvas->clip_y1};
    memcpy(h->clip, clip, sizeof(clip));
    h->origin_x = canvas->origin_x;
    h->origin_y = canvas->origin_y;
    h->blend = canvas->blend;
    h->blend_weight = canvas->blend_weight;
    memcpy(h->palette, &canvas->palette, sizeof(h->palette));
    heap_save(&h->heap);
    memcpy(h->cache, cache, sizeof(cache));
    memcpy((uint8_t *)buf + SNAP_HEAD, (const void *)mem_start, (size_t)(heap_reach() - mem_start));
#else
    (void)buf;
#endif
}

void api_snapshot_load(const void *buf)
{
#if !HAL_STATIC_GAME
    const snap_head *h = buf;
    frame_count = h->frame_count;
    buttons_now = h->buttons_now;
    buttons_prev = h->buttons_prev;
    exit_requested = h->exit_requested;
    rng = h->rng;
    game_volume = h->game_volume;
    music_volume = h->music_volume;
    memcpy(seat_now, h->seat_now, sizeof(seat_now));
    memcpy(seat_prev, h->seat_prev, sizeof(seat_prev));
    match = h->match;
    match_ended = h->match_ended;
    match_result = h->match_result;
    check_chain = h->check_chain;
    check_count = h->check_count;
    memcpy(sfx, h->sfx, sizeof(sfx));
    music = h->music;
    memcpy(canvases, h->canvases, sizeof(canvases));
    canvas->lclip_x0 = h->clip[0];
    canvas->lclip_y0 = h->clip[1];
    canvas->lclip_x1 = h->clip[2];
    canvas->lclip_y1 = h->clip[3];
    canvas->clip_x0 = h->clip[4];
    canvas->clip_y0 = h->clip[5];
    canvas->clip_x1 = h->clip[6];
    canvas->clip_y1 = h->clip[7];
    canvas->origin_x = h->origin_x;
    canvas->origin_y = h->origin_y;
    canvas->blend = h->blend;
    canvas->blend_weight = h->blend_weight;
    memcpy(&canvas->palette, h->palette, sizeof(h->palette));
    uintptr_t used_now = heap_reach();
    heap_load(&h->heap);
    for (uint32_t i = 0; i < API_MAX_ASSETS; i++) {
#if HAL_SCALED_SCREEN
        /* HD memory is not rolled back, so what it holds now is what counts: an image read since the snapshot stays (reading
         * it again would take a new block), one released since is gone (its space may hold another image) and is read when
         * next drawn */
        if (in_pool(cache[i])) {
            continue;
        }
        if (in_pool(h->cache[i])) {
            cache[i] = 0;
            continue;
        }
#endif
        cache[i] = h->cache[i];
    }
#if HAL_SCALED_SCREEN
    /* A canvas of the snapshot was freed since and an image took its space: the canvas is back, so drop the image; it is read when next drawn */
    for (uint32_t c = 0; c < MAX_CANVASES; c++) {
        uint64_t a, b;
        for (uint32_t i = 0; pool_taken(c, &a, &b) && i < pool_block_count;) {
            if (pool_blocks[i].off < b && a < pool_blocks[i].end) {
                cache[pool_blocks[i].owner - 1] = 0;
                pool_drop(pool_blocks[i].owner);
                i = 0;
            } else {
                i++;
            }
        }
    }
#endif
    memcpy((void *)mem_start, (const uint8_t *)buf + SNAP_HEAD, (size_t)(heap_reach() - mem_start));
    if (used_now > heap_reach()) {
        /* Heap that was first used after the snapshot: empty again, so a recomputed frame finds what the frame found */
        memset((void *)heap_reach(), 0, (size_t)(used_now - heap_reach()));
    }
#else
    (void)buf;
#endif
}

int api_snapshot_match(const void *buf, uint32_t *count, uint32_t *chain, gw_match_result *res)
{
    const snap_head *h = buf;
    *count = h->check_count;
    *chain = h->check_chain;
    if (h->match_ended) {
        *res = h->match_result;
    }
    return h->match_ended;
}

uint32_t api_draw_last(void)
{
    return draw_last;
}

void api_pace(uint32_t work)
{
    if (pace_frame(&draw_pace, work, last_times.render, draw_last, 1000000u / fps)) {
        log_printf("game: frames take too long, draw budget now %u\n", (unsigned)draw_pace.budget);
    }
}

uint32_t api_pace_budget(void)
{
    return (uint32_t)((uint64_t)draw_pace.budget * fps / 60u);
}

void api_last_frame_times(api_frame_times *out)
{
    *out = last_times;
}

void api_stop(void)
{
    draw_stop();
    records_flush(); /* records reported while the game was exiting */
    api_rumble_stop();
    for (uint32_t v = 0; v < GWM_VOICES; v++) {
        (void)audio_stop_voice(AUDIO_ASAP, v);
    }
    hal_display_idle(0);
    stream_close();
    close_pack();
    pack_close();
}

uint32_t api_state_hash(void)
{
    uint16_t order[MAX_STATE];
    for (uint32_t i = 0; i < state_count; i++) {
        uint32_t j = i;
        while (j > 0 && strcmp(states[order[j - 1u]].key, states[i].key) > 0) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = (uint16_t)i;
    }
    uint32_t crc = 0;
    for (uint32_t i = 0; i < state_count; i++) {
        const char *k = states[order[i]].key;
        uint32_t len = states[order[i]].len;
        uint8_t lenb[4] = {(uint8_t)len, (uint8_t)(len >> 8), (uint8_t)(len >> 16), (uint8_t)(len >> 24)};
        crc = gw_crc32_update(crc, k, (uint32_t)strlen(k) + 1u);
        crc = gw_crc32_update(crc, lenb, 4);
        crc = gw_crc32_update(crc, &state_pool[states[order[i]].off], len);
    }
    return crc;
}

int api_state(uint32_t i, const char **key, const uint8_t **data, uint32_t *len)
{
    if (i >= state_count) {
        return 0;
    }
    *key = states[i].key;
    *data = &state_pool[states[i].off];
    *len = states[i].len;
    return 1;
}

void api_dump_state(void)
{
    static const char hex[] = "0123456789abcdef";
    for (uint32_t i = 0; i < state_count; i++) {
        char line[32 + 8 + STATE_LEN * 2 + 2];
        uint32_t n = log_format(line, 48, "state %s ", states[i].key);
        const uint8_t *d = &state_pool[states[i].off];
        for (uint32_t j = 0; j < states[i].len; j++) {
            line[n++] = hex[d[j] >> 4];
            line[n++] = hex[d[j] & 15u];
        }
        line[n++] = '\n';
        log_write(line, n);
    }
    log_puts("end of state\n"); /* does not start with "state ", so it cannot be confused with an exported item (a key
                                 * can be named end, and data can be 0 bytes long) */
}

void api_peaks(api_peak_info *out)
{
    out->draw = draw_peak;
    out->draw_frame = draw_peak_frame;
    out->draw_budget = draw_budget_now();
    out->effects_on = effects_seen ? effects_on : 0u;
    out->pixels = layer_pixels;
#if HAL_DRAW_PARTS && HAL_SCALED_SCREEN
    out->redrawn = redrawn_peak;
    out->redrawn_frame = redrawn_frame;
#else
    out->redrawn = out->redrawn_frame = 0;
#endif
    out->heap = heap_peak();
    out->heap_size = heap_size;
#if HAL_SCALED_SCREEN
    out->hd = pool_peak;
    out->hd_size = pool_size();
    out->hd_reads = pool_reads;
#else
    out->hd = out->hd_size = 0;
#endif
    out->stack = hal_stack_peak();
    out->stack_limit = hal_device_info()->game_stack_max;
}
