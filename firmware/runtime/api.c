#include "runtime/api.h"

#include "gw/gw_math.h"
#include "gw/gwa.h"
#include "gw_crc32.h"
#include "hal/hal.h"
#include "runtime/heap.h"
#include "runtime/layouts.h"
#include "runtime/records.h"
#include "runtime/stream.h"
#include "services/audio.h"
#include "services/log.h"
#include "services/save.h"
#include "services/screen.h"
#include "services/settings.h"

#include <string.h>

/* 导出的状态：最多 256 个键，每项最多 256 字节，全部数据合计不超过 16KB（共用一块数据区，按导出的先后分配）。
 * 原因：导出值绝大多数是 4 字节的整数，按每项 256 字节预留太浪费；共用数据区能放下更多的键。 */
#define MAX_STATE  256u
#define STATE_LEN  256u
#define STATE_POOL (16u * 1024u)

/* 资源目录、每个资源的缓存指针和导出的状态是大块数据，位置由平台决定（G&W 上在 AHB SRAM，不占 DTCM）。 */
HAL_BULK_BSS static gwa_entry entries[API_MAX_ASSETS];
HAL_BULK_BSS static void *cache[API_MAX_ASSETS]; /* 图像：gwr_image*；音效：数据 */
#define CACHE_FAILED ((void *)1) /* 堆不够、缓存失败，以后不再尝试（桌面相同） */
HAL_BULK_BSS static struct {
    char key[32];
    uint16_t off, len, cap; /* 数据在 state_pool 里的位置、现在的长度、分到的空间 */
} states[MAX_STATE];
HAL_BULK_BSS static uint8_t state_pool[STATE_POOL];
static uint32_t pool_used;
/* 放不下而被丢掉的导出：次数和第一个被丢掉的键（gw test 据此报错）。 */
static uint32_t state_dropped;
static char state_dropped_key[32];

static hal_file pack;
static int pack_open; /* 游戏没有资源时不打开游戏包 */
static uint32_t assets_base, entry_count, state_count;
static gwr_canvas *canvas;
static gw_main_fn entry_fn;
static uint32_t frame_count, buttons_now, buttons_prev, fps, audio_base;
static int exit_requested;
static gw_rng rng;
static uint32_t rng_seed;
static uintptr_t mem_base, mem_end; /* 游戏的代码、数据、BSS 和堆（回退重算时整块存下来） */
static uint8_t game_volume = 255;
static uint8_t music_volume; /* set_music_volume，每个游戏开始时是 255 */

static void logf_game(const char *what, const char *name)
{
    log_printf("game: %s %s\n", what, name);
}

static int read_at(uint32_t off, void *buf, uint32_t len)
{
    uint32_t n;
    return hal_file_seek(&pack, off) == 0 && hal_file_read(&pack, buf, len, &n) == 0 && n == len;
}

/* ---- 高清内存（docs/sdk-and-abi.md 的“高清按倍数画”）----
 * 倍数大于 1 的高清画布和高清图像不占游戏的堆，从这块内存里分。原因：兼容 G&W 的游戏只有一个堆的数，G&W 也按它检查，
 * 而高清的数据按物理像素存，比 G&W 上同样的东西大好几倍。画布从底下往上分（首次适配，可以释放），图像从顶上往下分
 * （读进来就留到游戏结束）；块按 64 字节对齐。游戏开始时整块收回。 */
#if HAL_SCALED_SCREEN
#define HD_POOL_SIZE (32u * 1024u * 1024u)
HAL_BULK_BSS static uint8_t hd_pool[HD_POOL_SIZE];
static uint64_t pool_top = HD_POOL_SIZE;
static uint64_t pool_canvas_end(void);
static void *pool_alloc_top(uint32_t bytes)
{
    uint64_t need = ((uint64_t)bytes + 63u) & ~(uint64_t)63u;
    if (need > pool_top || pool_top - need < pool_canvas_end()) {
        return 0;
    }
    pool_top -= need;
    return hd_pool + pool_top;
}
#endif

/* ---- 资源 ---- */

static const gwa_entry *entry(gw_handle h, uint32_t type)
{
    if (h == 0 || h > entry_count || (type != 0 && entries[h - 1].type != type)) {
        return 0;
    }
    return &entries[h - 1];
}

/* 第一次用到时把整个资源读进堆里，前面留 extra 字节；失败时记为 CACHE_FAILED。 */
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
    cache[h - 1] = p;
    return p;
}

#if HAL_SCALED_SCREEN
/* 高清图像（gwa.h 的 GWA_IMAGE_RGBA_MAGIC）：只读 1 倍和本机密度（screen_game_density）的两份，连同这个结构放在高清内存里，
 * 不占游戏的堆。v[0] 是 1 倍，它的大小就是逻辑大小（image_info 照常用）；v[1] 是本机密度的一份，没有那么高的密度时取包里
 * 最高的一份。按目标的倍数挑（image_for）。 */
typedef struct hd_image {
    gwr_image v[2];
    uint16_t dn[2], dd[2]; /* 这一份的倍数 dn / dd */
} hd_image;

static const gwr_image *hd_image_load(gw_handle h, const gwa_entry *e)
{
    uint8_t head[16];
    gwa_image_variant dir[8];
    gwa_image hdr;
    uint32_t base = assets_base + e->offset, n = 0;
    if (e->size >= sizeof(head) && read_at(base, head, sizeof(head))) {
        memcpy(&hdr, head, sizeof(hdr));
        n = head[sizeof(hdr)];
    }
    int ok = n >= 1 && n <= 8 && e->size >= sizeof(head) + n * sizeof(dir[0]) &&
             read_at(base + sizeof(head), dir, n * (uint32_t)sizeof(dir[0])) && dir[0].density == 1 && hdr.frames != 0;
    /* 本机高清的倍数 sn / sd（可以是小数）。整数倍时用正好那一份（没有就用不超过它的最高一份）；小数倍时取不小于它的
     * 最低一份（没有就取最高的），读进来后按本机倍数缩好（docs/sdk-and-abi.md 的“性能”）。 */
    uint32_t sn, sd, k = 0, top = 0;
    screen_game_scale(&sn, &sd);
    for (uint32_t i = 0; ok && i < n; i++) {
        uint64_t need = (uint64_t)hdr.width * dir[i].density * hdr.height * dir[i].density * hdr.frames * 4u;
        ok = dir[i].density >= 1 && dir[i].density <= 4 && dir[i].size == need && (uint64_t)dir[i].offset + dir[i].size <= e->size;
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
    hd_image *hi = ok ? pool_alloc_top(sizeof(hd_image)) : 0;
    if (hi != 0) {
        memset(hi, 0, sizeof(*hi));
    }
    for (uint32_t s = 0; hi != 0 && s < (frac ? 1u : 2u); s++) {
        uint32_t i = s == 0 ? 0u : k, d = dir[i].density;
        uint8_t *px = s == 1 && k == 0 ? (uint8_t *)hi->v[0].pixels : pool_alloc_top(dir[i].size);
        if (px == 0 || (px != hi->v[0].pixels && !read_at(base + dir[i].offset, px, dir[i].size))) {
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
        /* 小数倍：每一帧缩成 round(帧宽 × 倍数) × round(帧高 × 倍数)，之后在逻辑整数位置上 1:1 复制。先分缩好的那块，
         * 再在它下面临时放源的那一份，缩完把源的那块还回去（它是最后分的） */
        uint32_t d = dir[k].density, fw = hdr.width * d, fh = hdr.height * d;
        uint32_t tw = (uint32_t)(((uint64_t)hdr.width * sn * 2u + sd) / (2u * sd));
        uint32_t th = (uint32_t)(((uint64_t)hdr.height * sn * 2u + sd) / (2u * sd));
        uint32_t *dst = tw <= 2048u && fw <= 2048u ? pool_alloc_top(tw * th * hdr.frames * 4u) : 0;
        uint64_t mark = pool_top;
        uint32_t *src = dst != 0 ? pool_alloc_top(dir[k].size) : 0;
        if (src == 0 || !read_at(base + dir[k].offset, src, dir[k].size)) {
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
    if (hi == 0) {
        log_printf("game: cannot load the HD image %s (%s)\n", e->name, ok ? "no room left in the 32 MB for HD data" : "damaged");
        cache[h - 1] = CACHE_FAILED;
        return 0;
    }
    cache[h - 1] = hi;
    return &hi->v[0];
}
#endif

/* 图像缓存：gwr_image 放在数据前面，和数据一起分配，占用 HEAP_COST(资源大小 + 16)（桌面按同样的数记账）。 */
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
            /* 不合法的图像也留在缓存里（桌面同样只记一次账），以后直接跳过。 */
            ((gwr_image *)p)->frames = 0;
        }
    }
    const gwr_image *img = cache[h - 1];
    return img->frames != 0 ? img : 0;
}

/* ---- gfx ---- */
static void gfx_clear(gw_color c) { gwr_clear(canvas, c); }
static void gfx_fill_rect(gw_rect r, gw_color c) { gwr_fill_rect(canvas, r, c); }
static void gfx_set_clip(gw_rect r) { gwr_set_clip(canvas, r); }
static void gfx_set_palette(const gw_color *c, uint32_t first, uint32_t n) { gwr_set_palette(canvas, c, first, n); }
/* 画图像时用的那一份和它的倍数：高清图像在物理像素上放大画时（目标的倍数乘这次画的缩放大于 1）用本机密度的一份，
 * 否则用 1 倍的一份；其余的图像倍数是 1。原因：原生模式（倍数 1）的专属版常把图按 2 倍画，这时用 2 倍的一份才清楚。 */
static const gwr_image *image_for(gw_handle h, const gw_image_draw *d, uint32_t *scale, uint32_t *scale_den)
{
    const gwr_image *img = image(h);
    *scale = 1;
    *scale_den = 1;
    (void)d; /* G&W 上没有高清图像 */
#if HAL_SCALED_SCREEN
    if (img != 0 && img->first_char == 0 && img->colors == GWR_RGBA) {
        const hd_image *hi = (const hd_image *)(const void *)img;
        int64_t zoom = GW_FX_ONE;
        if (d != 0 && d->size >= sizeof(gw_image_draw)) {
            int64_t ax = d->scale_x < 0 ? -(int64_t)d->scale_x : d->scale_x, ay = d->scale_y < 0 ? -(int64_t)d->scale_y : d->scale_y;
            ax = ax == 0 ? GW_FX_ONE : ax; /* 0 是不缩放 */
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
        gwr_draw_image_scaled(canvas, img, s, sden, frame, &d);
        return;
    }
    gwr_draw_image(canvas, img, frame, x, y, flags);
}
/* 字体缓存：gwr_font 放在数据前面，和图像一样占 HEAP_COST(资源大小 + 16)。 */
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
/* 平滑字的缓存：第一次用到时只读文件头和字符表，gwr_tfont 放在它们前面（64 字节）；画到倍数是 d 的目标上时再读
 * 第 d 倍（没有就是 1 倍）的那一块。有高清内存的设备上运行现代档时，这些都和高清图像一样进高清内存（从顶上往下分，
 * 留到游戏结束），不占堆；经典档（G&W 和别的设备上按经典档运行时）进堆，占 HEAP_COST(64 + 文件头和字符表)
 * 和 HEAP_COST(这一块的大小)。原因：原生模式按 1 倍画，机型专属版常有几种大字号，放进堆会挤掉游戏自己的数据，
 * 而兼容 G&W 的游戏只有一个按 G&W 定的堆；G&W 上的用量不变。读不进来的块以后不再尝试。 */
#define TFONT_EXTRA 64u
_Static_assert(sizeof(gwr_tfont) <= TFONT_EXTRA, "gwr_tfont must fit in TFONT_EXTRA");
/* 平滑字放进高清内存（见上）。 */
static int tfont_pooled(void)
{
#if HAL_SCALED_SCREEN
    return canvas->bpp == 4u;
#else
    return 0;
#endif
}
static void *tfont_alloc(uint32_t bytes)
{
#if HAL_SCALED_SCREEN
    if (tfont_pooled()) {
        return pool_alloc_top(bytes);
    }
#endif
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
        uint8_t *p = head <= e->size ? tfont_alloc(TFONT_EXTRA + head) : 0;
        if (p == 0 || !read_at(assets_base + e->offset, p + TFONT_EXTRA, head) ||
            gwr_tfont_parse((gwr_tfont *)p, p + TFONT_EXTRA, head) != 0) {
            if (p != 0 && !tfont_pooled()) {
                heap_free(p);
            }
            log_printf("game: cannot cache smooth font %s\n", e->name);
            cache[h - 1] = CACHE_FAILED;
            return 0;
        }
        cache[h - 1] = p;
    }
    return (gwr_tfont *)cache[h - 1];
}
/* 平滑字，画到倍数是 scale 的目标上要用的那一块已经读进来。块读不进来时字形不画（只画空心框）。 */
/* 平滑字，画到当前的目标上要用的那一块准备好：倍数是 1 时读 1 倍的字形表；倍数大于 1、字体有轮廓时按这个倍数
 * 现画全部字形（gwr_tfont_raster），放进高清内存——轮廓和临时的累加表放在它下面，画完还回去；没有轮廓时读 1 倍的
 * 字形表（放大画）。读不进来、画不出来的以后不再尝试（只画空心框）。 */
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
        uint64_t mark = pool_top;
        uint8_t *outline = pool_alloc_top(len);
        uint8_t *out = 0, *tmp = 0;
        if (outline != 0 && read_at(assets_base + e->offset + off, outline, len) &&
            gwr_tfont_raster_size(f, outline, len, n, d, &need, &scratch) == 0) {
            /* 画好的字形要留下来：先还回轮廓，把画好的那块分在最上面，轮廓和累加表临时放在它下面 */
            pool_top = mark;
            out = pool_alloc_top(need);
            uint64_t keep = pool_top;
            outline = out != 0 ? pool_alloc_top(len) : 0;
            tmp = outline != 0 ? pool_alloc_top(scratch > 0u ? scratch : 4u) : 0;
            int ok = tmp != 0 && read_at(assets_base + e->offset + off, outline, len) &&
                     gwr_tfont_raster(f, outline, len, n, d, out, need, tmp, scratch) == 0;
            pool_top = ok ? keep : mark;
            if (ok) {
                return f;
            }
        } else {
            pool_top = mark;
        }
        log_printf("game: no memory left to cache the HD glyphs of smooth font %s\n", e->name);
        f->hd_len = 1; /* 记下失败：hd 为 NULL、长度不为 0 */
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
            p = tfont_alloc(len);
        }
        if (p != 0 && read_at(assets_base + e->offset + off, p, len) && gwr_tfont_set_block(f, p, len) == 0) {
            return f;
        }
        if (p != 0 && !pooled) {
            heap_free(p);
        }
        log_printf("game: no memory left to cache density 1 of smooth font %s\n", e->name);
        f->block_len = 1; /* 记下失败：block 为 NULL、长度不为 0 */
    }
    return f;
}
static void gfx_draw_text(gw_handle font, int32_t x, int32_t y, const char *text, gw_color color)
{
    const gwr_font *f;
    const gwr_tfont *t;
    if (font != 0 && font != GW_FONT_LARGE && (t = tfont_for(font)) != 0) {
        gw_text_draw d = {sizeof(gw_text_draw), x * 65536, y * 65536, color, 0, 0, 0, 0, 0, 0};
        gwr_draw_text_tfont(canvas, t, text, &d);
    } else if (font == GW_FONT_LARGE) {
        gwr_draw_text_large(canvas, x, y, text, color);
    } else if (font != 0 && (f = font_asset(font)) != 0) {
        gwr_draw_text_font(canvas, f, x, y, text, color);
    } else {
        gwr_draw_text_image(canvas, font != 0 ? image(font) : 0, x, y, text, color);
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
    /* 等宽：系统字体、大号系统字体、图像字体（按字节数） */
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
    gwr_draw_tiles(canvas, image(t), m, w, h, x, y);
}
static void gfx_set_origin(int32_t x, int32_t y) { gwr_set_origin(canvas, x, y); }
static void gfx_set_blend(uint32_t mode, uint32_t alpha) { gwr_set_blend(canvas, mode, alpha); }
static void gfx_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color c) { gwr_draw_line(canvas, x0, y0, x1, y1, c); }
static void gfx_draw_rect(gw_rect r, gw_color c) { gwr_draw_rect(canvas, r, c); }
static void gfx_draw_circle(int32_t cx, int32_t cy, int32_t r, gw_color c, uint32_t fill) { gwr_draw_circle(canvas, cx, cy, r, c, fill); }
static void gfx_fill_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color c)
{
    gwr_fill_triangle(canvas, x0, y0, x1, y1, x2, y2, c);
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
static void gfx_draw_image_ex(gw_handle img, uint32_t frame, const gw_image_draw *d)
{
    uint32_t s;
    uint32_t sden;
    const gwr_image *im = image_for(img, d, &s, &sden);
    gwr_draw_image_scaled(canvas, im, s, sden, frame, d);
}

/* ---- 离屏画布：像素从游戏的堆里分配；绘制目标切换时只换画布结构里的像素、大小和裁剪区，
 * 调色板、绘制原点、混合方式和绘制量都留在同一个结构里，所以在所有目标之间共用。 ---- */
/* 游戏有没有问过因设备而异的事（按键集合、能力查询）：gw test 据此决定要不要在其他平台上再核对一遍。 */
static uint8_t device_queried;
/* 游戏有没有问过系统语言：gw test 据此在 game.json 声明的其他语言下再核对一遍。 */
static uint8_t language_queried;

#define MAX_CANVASES 16u
#define CANVAS_BASE  0x10000u /* 画布句柄从这里往上，不和资源句柄（最多 1024 个）重叠 */
typedef struct {
    void *pixels;                   /* 像素格式和屏幕的画布相同（canvas->bpp），物理像素 */
    uint16_t width, height;         /* 逻辑大小 */
    uint16_t snum, sden;            /* 倍数 snum / sden：高清的画布是画面的倍数（可以是小数），其余是 1 */
    uint8_t pooled;                 /* 像素在 hd_pool 里（不占游戏的堆），bytes 是占的字节数 */
    uint32_t bytes;
} canvas_slot_t;
static canvas_slot_t canvases[MAX_CANVASES];

#if HAL_SCALED_SCREEN
/* 高清内存里画布占到哪里（最高的那块的末尾）。 */
static uint64_t pool_canvas_end(void)
{
    uint64_t end = 0;
    for (uint32_t i = 0; i < MAX_CANVASES; i++) {
        if (canvases[i].pixels != 0 && canvases[i].pooled) {
            uint64_t b = (uint64_t)((uint8_t *)canvases[i].pixels - hd_pool) + canvases[i].bytes;
            end = b > end ? b : end;
        }
    }
    return end;
}
/* 画布从底下往上分：首次适配，从 0 起，跟哪块重叠就挪到它的后面，直到不重叠。 */
static void *pool_alloc(uint32_t bytes)
{
    uint64_t at = 0, need = ((uint64_t)bytes + 63u) & ~(uint64_t)63u;
    for (int moved = 1; moved;) {
        moved = 0;
        for (uint32_t i = 0; i < MAX_CANVASES; i++) {
            if (canvases[i].pixels == 0 || !canvases[i].pooled) {
                continue;
            }
            uint64_t a = (uint64_t)((uint8_t *)canvases[i].pixels - hd_pool), b = a + canvases[i].bytes;
            if (a < at + need && at < b) {
                at = b;
                moved = 1;
            }
        }
    }
    return at + need <= pool_top ? hd_pool + at : 0;
}
#else
static void *pool_alloc(uint32_t bytes)
{
    (void)bytes;
    return 0;
}
#endif
static gw_handle target;            /* 当前的绘制目标，0 是屏幕 */
static void *screen_pixels;         /* 切到画布时记下屏幕的像素、物理大小和倍数，切回来时恢复 */
static int32_t screen_pw, screen_ph, screen_lw, screen_lh;
static uint16_t screen_snum, screen_sden;
/* 逻辑长度 v 在倍数 n / d 下的物理像素数：round(v × n / d)，和 gwr_px 一样。 */
static int32_t frac_px(uint32_t v, uint32_t n, uint32_t d) { return (int32_t)(((uint64_t)v * n * 2u + d) / (2u * d)); }
static int32_t screen_w, screen_h;  /* 屏幕的逻辑大小（gw_width、gw_height） */

static uint32_t canvas_slot(gw_handle h)
{
    uint32_t i = h - CANVAS_BASE - 1u;
    return h > CANVAS_BASE && i < MAX_CANVASES && canvases[i].pixels != 0 ? i : MAX_CANVASES;
}
/* 换绘制目标：像素、物理大小、倍数和逻辑大小，裁剪区复位成整个目标。 */
static void retarget(void *pixels, int32_t width, int32_t height, uint32_t num, uint32_t den, int32_t lw, int32_t lh)
{
    canvas->pixels = pixels;
    canvas->width = width;
    canvas->height = height;
    gwr_set_scale(canvas, num, den, lw, lh, num > den ? screen_stage() : 0);
}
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
    target = h;
    if (h == 0) {
        retarget(screen_pixels, screen_pw, screen_ph, screen_snum, screen_sden, screen_lw, screen_lh);
    } else {
        uint32_t n = canvases[i].snum, d = canvases[i].sden;
        retarget(canvases[i].pixels, frac_px(canvases[i].width, n, d), frac_px(canvases[i].height, n, d), n, d,
                 canvases[i].width, canvases[i].height);
    }
}
/* pooled：像素放在高清内存里（不占游戏的堆）。 */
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
        log_printf("game: canvas_create_hd: no room left for %ux%u (%u bytes; at most 32 MB of HD canvases and images)\n", (unsigned)width,
                   (unsigned)height, (unsigned)bytes);
        return 0;
    }
    if (p == 0) {
        log_printf("game: canvas_create: no heap left for %ux%u (%u bytes)\n", (unsigned)width, (unsigned)height,
                   (unsigned)HEAP_COST(bytes));
        return 0;
    }
    memset(p, 0, bytes);
    canvases[i].pixels = p;
    canvases[i].width = (uint16_t)width;
    canvases[i].height = (uint16_t)height;
    canvases[i].snum = (uint16_t)num;
    canvases[i].sden = (uint16_t)den;
    canvases[i].pooled = (uint8_t)hd;
    canvases[i].bytes = bytes;
    return CANVAS_BASE + 1u + i;
}
static gw_handle gfx_canvas_create(uint32_t width, uint32_t height)
{
    return canvas_new(width, height, 1, 1, 0);
}
/* 高清的画布：倍数是高于像素那一层画面的倍数（可以是小数）；倍数大于 1 时逻辑像素数不超过暂存区（853×480）。
 * 有高清内存的设备上（现代档，和平滑字一样看 tfont_pooled）不占游戏的堆，原生模式的倍数是 1 时也一样。 */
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
    if (!canvases[i].pooled) {
        (void)heap_free(canvases[i].pixels);
    }
    canvases[i].pixels = 0;
}
static void gfx_draw_canvas(gw_handle h, const gw_image_draw *d)
{
    uint32_t i = canvas_slot(h);
    gwr_image img;
    uint32_t n = i < MAX_CANVASES ? canvases[i].snum : 1u, dn = i < MAX_CANVASES ? canvases[i].sden : 1u;
    gwr_image_pixels(&img, i < MAX_CANVASES && h != target ? canvases[i].pixels : 0,
                     i < MAX_CANVASES ? (uint32_t)frac_px(canvases[i].width, n, dn) : 0,
                     i < MAX_CANVASES ? (uint32_t)frac_px(canvases[i].height, n, dn) : 0, canvas->bpp);
    gwr_draw_image_scaled(canvas, &img, n, dn, 0, d);
}
static void gfx_fill_shape(const gw_shape *s) { gwr_fill_shape(canvas, s); }
static void gfx_canvas_blur(gw_handle h, gw_fixed radius)
{
    uint32_t i = canvas_slot(h);
    if (i == MAX_CANVASES) {
        return;
    }
    uint32_t n = canvases[i].snum, d = canvases[i].sden;
    gwr_blur(canvas, canvases[i].pixels, frac_px(canvases[i].width, n, d), frac_px(canvases[i].height, n, d), canvas->bpp, n, d,
             radius);
}
static void gfx_draw_text_ex(gw_handle font, const char *text, const gw_text_draw *d)
{
    const gwr_tfont *t = font != 0 && font != GW_FONT_LARGE ? tfont_for(font) : 0;
    if (t != 0) {
        gwr_draw_text_tfont(canvas, t, text, d);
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
    gwr_draw_image_ex(canvas, &img, 0, d);
}
static void gfx_fill_gradient(gw_rect r, gw_color from, gw_color to, uint32_t flags)
{
    gwr_fill_gradient(canvas, r, from, to, flags);
}
static void gfx_draw_tile_layer(const gw_tile_layer *l)
{
    gwr_draw_tile_layer(canvas, l != 0 && l->size >= sizeof(gw_tile_layer) ? image(l->tiles) : 0, l);
}

/* ---- input ---- */
uint32_t api_buttons(void)
{
    return hal_keys() & HAL_KEY_GAME_MASK; /* 游戏按键的取值与 GW_BUTTON_* 相同，系统键在高位 */
}
static uint32_t in_held(void) { return buttons_now; }
static uint32_t in_pressed(void) { return buttons_now & ~buttons_prev; }
static uint32_t in_released(void) { return buttons_prev & ~buttons_now; }

/* 对局（ABI 2.13，docs/netplay.md 的“多人输入的 ABI”）：席位的按键、对局信息、结果和状态哈希。
 * 单机时 0 号席位就是 buttons_now，其余是 0。 */
static gw_match match;
static int in_match, match_ended;
static gw_match_result match_result;
static uint32_t seat_now[GW_MAX_SEATS], seat_prev[GW_MAX_SEATS];
static uint32_t check_chain, check_count;
static uint32_t in_seat_held(uint32_t s) { return s < GW_MAX_SEATS ? seat_now[s] : 0u; }
static uint32_t in_seat_pressed(uint32_t s) { return s < GW_MAX_SEATS ? seat_now[s] & ~seat_prev[s] : 0u; }
static uint32_t in_seat_released(uint32_t s) { return s < GW_MAX_SEATS ? seat_prev[s] & ~seat_now[s] : 0u; }

/* 回退重算的帧（api_frame_seats_ex 的 API_FRAME_QUIET）：这些帧已经播过一遍，声音和震动的命令不再发给混音器和马达，
 * 声音的账照记（游戏读得到，算进状态）。 */
static int quiet;

/* 震动：游戏给的强度和还剩几帧，api_frame 每帧交给平台（乘上设置）；不进游戏的状态，也不录。 */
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

/* 最近播放过的声音（资源句柄和声道），给测试读：gw test 的 expect sound 检查某一段时间里有没有播某个声音。
 * 只留最近 SOUND_LOG 条，读走后清空。 */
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

/* ---- audio：命令排到本帧对应的采样位置 ---- */
static uint32_t cmd_at(void)
{
    return audio_base + (uint32_t)((uint64_t)frame_count * AUDIO_RATE / fps);
}
static int32_t mem_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    memcpy(buf, (const uint8_t *)ctx + offset, len);
    return (int32_t)len;
}
/* 声道和音乐的账：只按发出的命令和帧数记，不看混音器实际播到哪，所以任何设备上、回放时都相同。 */
typedef struct {
    uint32_t end;      /* 播完的那一帧（frame_count 到它就不算在播）；循环的是 UINT32_MAX */
    uint32_t started;  /* 开始的那一帧，自动分配时挤掉最早的 */
    uint32_t left;     /* 还剩多少个源采样没播（按原速算），改速度时重新算 end 用 */
    uint32_t rate;     /* 16.16 */
    uint32_t priority;
    uint8_t playing;
} sfx_slot;
static sfx_slot sfx[GWM_SFX_VOICES];
typedef struct {
    uint32_t samples, loop_start; /* 声音的长度和循环点（采样） */
    uint32_t start;               /* 起播的采样位置 */
    uint32_t frames;              /* 起播后播了多少帧（暂停时不走） */
    uint8_t playing, paused, loop;
    uint8_t fade_from, fade_to;   /* 渐变：fade_left 帧后到 fade_to */
    uint32_t fade_total, fade_left;
} music_state;
static music_state music;

/* 以 rate 的速度播 samples 个源采样要多少帧（向上取整）。 */
static uint32_t frames_for(uint32_t samples, uint32_t rate)
{
    uint64_t out = ((uint64_t)samples << 16) / rate; /* 输出的采样数 */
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
        /* 先找空着的（序号小的优先）；没有就挤掉优先级不高于它的那些里最早开始的。 */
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
            /* 已经播掉的按旧速度算，剩下的按新速度重新算播完的那一帧。 */
            uint64_t played = (uint64_t)(frame_count - sfx[ch].started) * AUDIO_RATE / fps * sfx[ch].rate >> 16;
            sfx[ch].left = played < sfx[ch].left ? sfx[ch].left - (uint32_t)played : 0;
            sfx[ch].started = frame_count;
            sfx[ch].end = frame_count + frames_for(sfx[ch].left, rate);
        }
        sfx[ch].rate = rate;
    }
}
static uint32_t au_sfx_playing(uint32_t ch) { return sfx_is_playing(ch); }

/* 音乐现在的采样位置；播完（不循环）时返回 samples。 */
/* 音乐按帧数记的采样位置；lag 个采样之前的位置（听得到的位置用），不到开头时是 0。 */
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
    /* 重算的帧只读文件头算出起播位置，不换掉正在播的流 */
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
    /* 听得到的位置：减掉混音到出声的延迟（平台的 HAL_AUDIO_LATENCY_MS）。只用来画，不影响游戏的状态。 */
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
    music.fade_left = 0; /* 直接设音量：取消正在进行的渐变 */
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
/* 每帧在 UPDATE 之前：推进音乐的位置和音量的渐变。 */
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
/* 放掉缓存：堆里的图像和点阵字体还给堆，下次画到时再从存储卡读；缓存失败过的（堆不够）也清掉记号，下次再试。
 * 音效不放：混音器按命令队列播，停掉以后可能还在读那块内存。高清内存里的图像、平滑字也不放：它们不占堆，
 * 高清内存从顶上往下分、到游戏结束才收回。快照连堆带缓存表一起存，回退以后两者照样对得上。 */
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
    if ((uint8_t *)cache[h - 1] >= hd_pool && (uint8_t *)cache[h - 1] < hd_pool + HD_POOL_SIZE) {
        return;
    }
#endif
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
/* 预加载：图像和音效读进缓存（与第一次用到时相同）；音乐流式播放、调色板和数据不缓存，直接算成功。 */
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

/* ---- storage：A/B 逻辑在 services/save.c ---- */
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

/* 对局中存档读到空、写入照常返回成功但不落盘，纪录不收：各台掌机的存档不同，读了就会算岔（docs/netplay.md）。 */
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

/* 开始菜单的“在线对战”（ABI 2.15，docs/netplay.md 的“入口”）：能不能在线由能联网的平台决定（商店模块编进来时链接它的版本），
 * 游戏请求了就记下模式，game.c 在这一帧之后让游戏退出、交给系统的对战页。 */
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

/* ---- sys、debug ---- */
static void sys_exit(void) { exit_requested = 1; }
static uint32_t sys_width(void) { return (uint32_t)screen_w; }
static uint32_t sys_height(void) { return (uint32_t)screen_h; }
/* 每帧的绘制量（sdk/src/core/gw_render.h）：上一帧的，和从游戏启动起最多的那一帧。 */
static uint32_t draw_last, draw_peak, draw_peak_frame;
static api_frame_times last_times; /* 上一帧各部分的耗时，记慢帧时用 */
static uint32_t heap_size;

int api_device_queried(void) { return device_queried; }
int api_language_queried(void) { return language_queried; }
static uint32_t sys_buttons(void)
{
    device_queried = 1;
    return hal_device_info()->buttons;
}
/* 正在录宣传视频（GW_INFO_RECORDING）：只有 Host Runtime 的无头录制会设。 */
static uint8_t recording;
void api_set_recording(int on) { recording = on != 0; }
static uint32_t sys_info(uint32_t key)
{
    if (key == GW_INFO_RECORDING) {
        return recording; /* 不是设备差异，不用在其他平台上再核对 */
    }
    if (key == GW_INFO_LANGUAGE) {
        language_queried = 1; /* 不是设备差异：在其他语言下核对，不在其他平台上 */
        return settings_language();
    }
    if (key == GW_INFO_ONLINE) {
        return api_online_status(); /* 只决定菜单里画什么；gw test 里总是 GW_ONLINE_NONE */
    }
    device_queried = 1;
    switch (key) {
    case GW_INFO_EFFECTS:
        return hal_device_info()->effects;
    case GW_INFO_DRAW_BUDGET:
        return (uint32_t)((uint64_t)hal_device_info()->draw_budget * 60u / fps);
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
        /* 放不下：记下来（只在第一次写日志，免得每帧刷屏），gw test 报错时指出是哪个键。 */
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
        /* 第一次导出，或者比原来长：从数据区再分一块（原来那块不再用） */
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

/* ---- 绘制量的分项（HAL_DRAW_PARTS，只有桌面的 gw test 和 gw run 编进去） ----
 * 记下一帧里每种画法、每个素材花了多少，留着绘制量最高的那一帧的，超预算时报出最贵的几项。
 * 原因：只有总量时，做游戏的人要一层层关掉才知道贵在哪。包在函数表这一层，画法本身不变。 */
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
    if (i < API_DRAW_PARTS) { /* 放不下的不记：种类多到这个数时，排在前面的几项早就在里面了 */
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
/* 一个绘制函数包一层：先记下绘制量，画完把多出来的算给它。 */
#define PART(name, what, asset, params, args) \
    static void part_##name params \
    { \
        uint32_t before = canvas->cost; \
        gfx_##name args; \
        part_add(what, asset, before); \
    }
static const char *image_kind(const gw_image_draw *d)
{
    int moved = d != 0 && d->size >= sizeof(gw_image_draw) &&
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
                                sys_layout, sys_menu_key};
static const gw_debug_api debug = {sizeof(gw_debug_api), dbg_log, dbg_cycles, dbg_export};
static const gw_match_api match_api = {sizeof(gw_match_api), mt_info, mt_end, mt_set_seat_data, mt_check, mt_online};
static const gw_api api = {GW_ABI_MAJOR, GW_ABI_MINOR, sizeof(gw_api), &gfx, &input, &audio, &assets,
                           &storage, &timeapi, &mem, &sys, &debug, &records_api, &match_api};
/* 对局中换掉存档和纪录两张子表，其余相同。 */
static const gw_storage_api match_storage = {sizeof(gw_storage_api), match_load, match_save};
static const gw_records_api match_records = {sizeof(gw_records_api), match_rec_begin, match_rec_submit, match_rec_lines,
                                             match_rec_unlock, match_rec_unlocked, match_rec_today};
static const gw_api api_in_match = {GW_ABI_MAJOR, GW_ABI_MINOR, sizeof(gw_api), &gfx, &input, &audio, &assets,
                                    &match_storage, &timeapi, &mem, &sys, &debug, &match_records, &match_api};
static const gw_api *cur_api = &api;

/* ---- 运行 ---- */

static void close_pack(void)
{
    if (pack_open) {
        hal_file_close(&pack);
        pack_open = 0;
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
    pack_open = 0;
    if (g->assets_size != 0) {
        if (hal_file_open(&pack, path, HAL_OPEN_READ) != 0) {
            log_format(g->reason, sizeof(g->reason), "cannot open %s", path);
            return 0;
        }
        pack_open = 1;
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
    mem_base = g->base;
    mem_end = g->heap_end;
    /* 没有 id 的游戏（Host Runtime 里静态链接的游戏）由调用者用 save_select_dir 指定存档目录。 */
    if (g->header.id[0] != '\0' && save_select(g->header.id) != 0) {
        log_printf("game: cannot create the save directory for %s\n", g->header.id);
    }
    (void)records_start(path, g->records_offset, g->records_size, g->header.fps);
    canvas = c;
    gwr_init(canvas, canvas->pixels, canvas->width, canvas->height, canvas->bpp);
    memset(canvases, 0, sizeof(canvases)); /* 画布的像素在堆里，heap_init 已经全部收回 */
#if HAL_SCALED_SCREEN
    pool_top = HD_POOL_SIZE; /* 高清内存也整块收回 */
#endif
    target = 0;
    screen_w = canvas->width;
    screen_h = canvas->height;
    entry_fn = g->entry;
    fps = g->header.fps;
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
    sound_count = 0;
    audio_base = audio_position();
    (void)audio_master(AUDIO_ASAP, settings_volume());
    (void)audio_gains(AUDIO_ASAP, settings_sfx_gain(), settings_music_gain());
    hal_display_idle(stream_idle); /* 音乐流在等屏幕刷新的空档里补读 */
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
    uint32_t m = screen_set_mode(mode);
    screen_w = canvas->lw;
    screen_h = canvas->lh;
    return m;
}

int32_t api_event(gw_event ev, uint32_t arg)
{
    int32_t rc = entry_fn(cur_api, ev, arg);
    gfx_set_target(0); /* 事件处理完回到屏幕：系统接着要显示或画系统菜单 */
    return rc;
}

static int run_frame(void);
static int skip_render; /* 这一帧只 UPDATE，不 RENDER（API_FRAME_NO_RENDER） */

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
        mask &= ~GW_BUTTON_START; /* 对局中 START 归系统 */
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
        audio_frame(); /* 第 0 帧之前还没有时间流逝 */
    }
    canvas->cost = 0;
    parts_reset();
    uint32_t t0 = hal_micros();
    entry_fn(cur_api, GW_EVENT_UPDATE, 0);
    rumble_frame();
    uint32_t t1 = hal_micros();
    if (!skip_render) {
        entry_fn(cur_api, GW_EVENT_RENDER, 0);
    }
    gfx_set_target(0); /* RENDER 结束时自动切回屏幕 */
    uint32_t t2 = hal_micros();
    draw_last = canvas->cost;
    if (draw_last > draw_peak) {
        draw_peak = draw_last;
        draw_peak_frame = frame_count;
        parts_keep();
    }
    frame_count++;
    stream_service();
    last_times.update = t1 - t0;
    last_times.render = t2 - t1;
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
    frame_count--; /* RENDER 看到的帧号和 run_frame 里的相同（那时还没加一） */
    entry_fn(cur_api, GW_EVENT_RENDER, 0);
    frame_count++;
    gfx_set_target(0);
    draw_last = canvas->cost;
    if (draw_last > draw_peak) {
        draw_peak = draw_last;
        draw_peak_frame = frame_count - 1u;
        parts_keep();
    }
    last_times.render = hal_micros() - t0;
}

/* ---- 回退重算的快照（docs/netplay.md 的“本地先算”）----
 * 一份快照是两帧之间游戏的全部状态：游戏区里从加载基址到堆尾的整块内存（代码也在里面，原样写回），加上系统里参与
 * 逻辑的部分（下面的 snap_head）。不存的：混音器和马达（重算的帧不发命令），高清内存（只增不减的缓存，见 snap_load），
 * 导出的状态（只给测试看），绘制量这些统计。游戏和系统静态链接时（桌面）游戏的数据不在一块内存里，不支持。 */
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
    /* 屏幕画布上游戏设下、跨帧留着的绘制状态 */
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

uint32_t api_snapshot_size(void)
{
#if HAL_STATIC_GAME
    return 0;
#else
    return mem_end > mem_base ? SNAP_HEAD + (((uint32_t)(mem_end - mem_base) + 15u) & ~15u) : 0u;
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
    memcpy((uint8_t *)buf + SNAP_HEAD, (const void *)mem_base, (size_t)(mem_end - mem_base));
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
    heap_load(&h->heap);
    for (uint32_t i = 0; i < API_MAX_ASSETS; i++) {
#if HAL_SCALED_SCREEN
        /* 快照之后才读进高清内存的资源留着：高清内存不跟着回退，读好的还能用，再读一遍反而占掉新的一块 */
        if (h->cache[i] == 0 && (uint8_t *)cache[i] >= hd_pool && (uint8_t *)cache[i] < hd_pool + HD_POOL_SIZE) {
            continue;
        }
#endif
        cache[i] = h->cache[i];
    }
    memcpy((void *)mem_base, (const uint8_t *)buf + SNAP_HEAD, (size_t)(mem_end - mem_base));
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

void api_last_frame_times(api_frame_times *out)
{
    *out = last_times;
}

void api_stop(void)
{
    records_flush(); /* 游戏退出时报的纪录 */
    api_rumble_stop();
    for (uint32_t v = 0; v < GWM_VOICES; v++) {
        (void)audio_stop_voice(AUDIO_ASAP, v);
    }
    hal_display_idle(0);
    stream_close();
    close_pack();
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
    log_puts("end of state\n"); /* 不以 "state " 开头，所以不会和任何一项导出混淆（键名可以叫 end，数据可以是 0 字节） */
}

void api_peaks(api_peak_info *out)
{
    out->draw = draw_peak;
    out->draw_frame = draw_peak_frame;
    out->draw_budget = (uint32_t)((uint64_t)hal_device_info()->draw_budget * 60u / fps);
    out->heap = heap_peak();
    out->heap_size = heap_size;
    out->stack = hal_stack_peak();
    out->stack_limit = hal_device_info()->game_stack_max;
}
