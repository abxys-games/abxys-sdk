#include "gw_render.h"

#include "gw/gw_math.h"
#include "gw/gwa.h"
#include "gw_font.h"

#include <string.h>

/* 只在加载素材时调用的函数：编译器按冷代码优化体积，G&W 的链接脚本把它们留在 Flash，ITCM 只放每帧都跑的绘制代码。 */
#if defined(__GNUC__)
#define GWR_COLD __attribute__((cold))
#else
#define GWR_COLD
#endif

static gw_color rgb(uint32_t r, uint32_t g, uint32_t b)
{
    return (gw_color)(r << 16 | g << 8 | b);
}

/* 现代档的画布（每像素 4 字节）。G&W 的固件只有经典档，编译成常量 0，那边的代码整个去掉。 */
#ifdef GWR_RGB565_ONLY
#define WIDE(c) ((void)(c), 0)
#else
#define WIDE(c) ((c)->bpp == 4u)
#endif

static inline uint32_t pack565(gw_color c)
{
    return ((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu);
}

uint32_t gwr_native(const gwr_canvas *c, gw_color color)
{
    return WIDE(c) ? (color & 0xFFFFFFu) : pack565(color);
}

gw_color gwr_color(const gwr_canvas *c, uint32_t v)
{
    if (WIDE(c)) {
        return v & 0xFFFFFFu;
    }
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return rgb(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2);
}

/* 画布上第 i 个像素（按行数）的原生值。 */
static inline uint32_t px_get(const gwr_canvas *c, int64_t i)
{
    return WIDE(c) ? ((const uint32_t *)c->pixels)[i] : ((const uint16_t *)c->pixels)[i];
}

static inline void px_set(gwr_canvas *c, int64_t i, uint32_t v)
{
    if (WIDE(c)) {
        ((uint32_t *)c->pixels)[i] = v;
    } else {
        ((uint16_t *)c->pixels)[i] = (uint16_t)v;
    }
}

/* 调色板（画布的或图像自带的）里第 i 个颜色的原生值：元素的大小和画布的像素一样。 */
static inline uint32_t pal_get(const gwr_canvas *c, const void *pal, uint32_t i)
{
    return WIDE(c) ? ((const uint32_t *)pal)[i] : ((const uint16_t *)pal)[i];
}

GWR_COLD void gwr_default_palette(gw_color out[256])
{
    /* 与 gw.h 的颜色常量和 gw pack 的调色板一致。 */
    static const uint8_t named[15][3] = {
        {0x00, 0x00, 0x00}, {0x55, 0x55, 0x60}, {0xAA, 0xAA, 0xB4}, {0xFF, 0xFF, 0xFF},
        {0xE8, 0x38, 0x38}, {0xF8, 0x90, 0x30}, {0xF8, 0xE0, 0x48}, {0x48, 0xC8, 0x48},
        {0x20, 0x78, 0x40}, {0x48, 0xD0, 0xE8}, {0x30, 0x60, 0xE0}, {0x18, 0x28, 0x78},
        {0x90, 0x48, 0xC8}, {0xF0, 0x70, 0xB8}, {0xA0, 0x68, 0x30},
    };
    out[0] = 0;
    for (uint32_t i = 0; i < 15; i++) {
        out[1 + i] = rgb(named[i][0], named[i][1], named[i][2]);
    }
    for (uint32_t i = 0; i < 216; i++) {
        out[16 + i] = rgb(i / 36 * 51, i / 6 % 6 * 51, i % 6 * 51);
    }
    for (uint32_t i = 0; i < 24; i++) {
        uint32_t v = 8 + i * 10;
        out[232 + i] = rgb(v, v, v);
    }
}

/* 各套权重：字段的意思见 gw_render.h 的“绘制量”。 */
const gwr_costs gwr_costs_table[2] = {
    /* GWR_COSTS_STD：按 RG34XX 实测定 */
    {.call = 32, .clear_div = 4, .fill = {1, 1, 1, 1}, .px = {1, 3, 3, 3}, .blit_k = 1, .xform_k = 2, .dot_k = 1, .font_k = 1, .grad_k = 2,
     .tile_k = 1, .tile_row = 8, .shape_px = 4, .shape_grad = 2, .shape_feather = 2, .shape_stroke = 2, .hd_k = 2,
     .hd_smooth = {7, 12}, .blur = 12, .tfont_k = 2, .tfont_outline = 1},
    /* GWR_COSTS_GNW：按 G&W 上 gnwcal 的实测定，1 单位约 2.3 个周期 */
    {.call = 100, .span = 40, .clear_div = 1, .fill = {1, 6, 7, 10}, .px = {1, 6, 7, 10}, .line_px = 12, .circle_row = 100, .tri_row = 75,
     .blit_k = 1, .blit_a = 3, .blit_row = 36, .xform_k = 1, .xform_a = 5, .xform_drawn = 16, .dot_k = 1, .dot_a = 22,
     .font_k = 1, .font_a = 5, .grad_k = 1, .grad_a = 4, .tile_k = 1, .tile_a = 3, .tile_run = 34, .tile_empty = 17,
     .tile_row = 40,
     .shape_px = 2, .shape_grad = 45, .shape_feather = 54, .shape_stroke = 46, .shape_sum = 1, .shape_blend = 1,
     .shape_edge = 225, .shape_line_edge = 360, .hd_k = 0, .hd_a = 6, .hd_xform = 1, .hd_smooth = {108, 160}, .blur = 40,
     .tfont_k = 1, .tfont_a = 15, .tfont_outline = 4},
};
static const gwr_costs *selected_costs = &gwr_costs_table[GWR_COSTS_STD];

GWR_COLD void gwr_select_costs(uint32_t id)
{
    selected_costs = &gwr_costs_table[id < 2u ? id : GWR_COSTS_STD];
}

GWR_COLD void gwr_init(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp)
{
    c->pixels = pixels;
    c->width = width;
    c->height = height;
    c->bpp = (uint8_t)bpp;
    c->scale = 1;
    c->snum = c->sden = 1;
    c->lw = width;
    c->lh = height;
    c->lclip_x0 = c->lclip_y0 = 0;
    c->lclip_x1 = width;
    c->lclip_y1 = height;
    c->stage = NULL;
    c->dirty_x0 = c->dirty_y0 = INT32_MAX;
    c->dirty_x1 = c->dirty_y1 = INT32_MIN;
    c->clip_x0 = 0;
    c->clip_y0 = 0;
    c->clip_x1 = width;
    c->clip_y1 = height;
    c->origin_x = 0;
    c->origin_y = 0;
    c->blend = GW_BLEND_NONE;
    c->blend_weight = WIDE(c) ? 256u : 32u;
    c->cost = 0;
    c->costs = selected_costs;
    gw_color pal[256];
    gwr_default_palette(pal);
    gwr_set_palette(c, pal, 0, 256);
}

GWR_COLD int gwr_image_parse(gwr_image *img, const void *data, uint32_t len)
{
    gwa_image h;
    if (data == NULL || len < sizeof(h)) {
        return -1;
    }
    memcpy(&h, data, sizeof(h));
    const uint8_t *body = (const uint8_t *)data + sizeof(h);
    uint64_t head = sizeof(h);
    uint32_t colors = 0;
    if (h.magic == GWA_IMAGE_PAL_MAGIC) {
        /* 颜色数（1 字节）和 3 个保留字节，然后是 colors 个颜色，每个的大小由 body[1] 给出（2 或 4，见 gwa.h）。 */
        if (len < sizeof(h) + 4u || body[0] == 0 || (body[1] != 2u && body[1] != 4u)) {
            return -1;
        }
        colors = body[0];
        head += 4u + (uint32_t)body[1] * colors;
    } else if (h.magic != GWA_IMAGE_MAGIC) {
        return -1;
    }
    uint64_t need = (uint64_t)h.width * h.height * h.frames + head;
    if (h.width == 0 || h.height == 0 || h.frames == 0 || h.first_char > 255u || need > len) {
        return -1;
    }
    img->width = h.width;
    img->height = h.height;
    img->frames = h.frames;
    img->first_char = (uint8_t)(h.first_char != 0 ? h.first_char : 32u);
    img->colors = (uint8_t)colors;
    img->pixels = (const uint8_t *)data + head;
    return 0;
}

/* 图像用的调色板：pal_get(c, pal, v) 是索引 v 的原生值。自带调色板的图像只有 1..colors 这些索引，更大的不画（limit）。
 * 自带的调色板从资源数据的偏移 16 开始，4 字节对齐；元素的大小写在偏移 13（见 gwa.h），要和画布的一样，
 * 不一样时（游戏包和设备的档位不配）什么都不画。 */
static const void *image_palette(const gwr_canvas *c, const gwr_image *img, uint32_t *limit)
{
    if (img->colors == 0 || img->first_char == 0) { /* 真彩色图的 colors 是每像素的字节数，没有调色板 */
        *limit = 255;
        return WIDE(c) ? (const void *)c->palette.p32 : (const void *)c->palette.p16;
    }
    const uint8_t *pal = img->pixels - (uint32_t)c->bpp * img->colors;
    if (pal[-3] != c->bpp) {
        *limit = 0;
        return pal;
    }
    *limit = img->colors;
    /* 索引从 1 开始：往前挪一个元素，pal_get(c, p, v) 直接用索引 v。 */
    return pal - c->bpp;
}


static int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }
static int64_t min64(int64_t a, int64_t b) { return a < b ? a : b; }

/* 坐标加上绘制原点，并限制在 ±2^29 以内：这么远的东西本来就在屏幕外，限制后后面的加减不会溢出。 */
#define COORD_MAX (1 << 29)
static int32_t shift(int32_t v, int32_t origin)
{
    return (int32_t)max64(-COORD_MAX, min64(COORD_MAX, (int64_t)v + origin));
}

/* ---- 混合（公式见 gw_api.h 的 set_blend） ----
 * 经典档：颜色展开成 0x07E0F81F 的形式（G 在高 16 位），三个分量各留出 5 位，一次乘法算完。
 * 现代档：红和蓝放在 0x00FF00FF、绿放在 0x0000FF00 里各乘一次，权重最大 256，不会溢出。 */
#define SPREAD 0x07E0F81Fu
static inline uint32_t spread(uint32_t c) { return (c | (c << 16)) & SPREAD; }

#if defined(__GNUC__)
#define ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define ALWAYS_INLINE inline
#endif

/* 一个像素按混合方式 mode、权重 a 混合：wide 表示现代档。下面专门化的循环里 wide 和 mode 是常量，只留下一种算法。 */
static ALWAYS_INLINE uint32_t blend_px(int wide, uint32_t mode, uint32_t a, uint32_t dst, uint32_t src)
{
    if (mode == GW_BLEND_NONE) {
        return src;
    }
    if (wide) {
        uint32_t na = 256u - a;
        if (mode == GW_BLEND_ALPHA) {
            uint32_t rb = (((src & 0xFF00FFu) * a + (dst & 0xFF00FFu) * na) >> 8) & 0xFF00FFu;
            uint32_t g = (((src & 0xFF00u) * a + (dst & 0xFF00u) * na) >> 8) & 0xFF00u;
            return rb | g;
        }
        /* 红蓝放在 0x00FF00FF、绿放在 0x0000FF00 里一起算（SWAR）：每个通道的中间结果不超过 255 × 256，
         * 不会进到相邻的通道，结果和逐通道计算相同。 */
        if (mode == GW_BLEND_MULTIPLY) { /* 每个通道 (((d·(s + 1)) >> 8)·a + d·(256 − a)) >> 8 */
            uint32_t mr = (((dst >> 16) & 255u) * (((src >> 16) & 255u) + 1u)) >> 8;
            uint32_t mg = (((dst >> 8) & 255u) * (((src >> 8) & 255u) + 1u)) >> 8;
            uint32_t mb = ((dst & 255u) * ((src & 255u) + 1u)) >> 8;
            uint32_t rb = (((mr << 16 | mb) * a + (dst & 0xFF00FFu) * na) >> 8) & 0xFF00FFu;
            uint32_t g = (((mg << 8) * a + (dst & 0xFF00u) * na) >> 8) & 0xFF00u;
            return rb | g;
        }
        /* 加亮：每个通道 d + ((s·a) >> 8)，超过 255 的取 255（进位位扩成整个通道的掩码） */
        uint32_t rb = (dst & 0xFF00FFu) + ((((src & 0xFF00FFu) * a) >> 8) & 0xFF00FFu);
        uint32_t g = (dst & 0xFF00u) + ((((src & 0xFF00u) * a) >> 8) & 0xFF00u);
        uint32_t over_rb = rb & 0x01000100u, over_g = g & 0x10000u;
        return ((rb | (over_rb - (over_rb >> 8))) & 0xFF00FFu) | ((g | (over_g - (over_g >> 8))) & 0xFF00u);
    }
    if (mode == GW_BLEND_ALPHA) {
        uint32_t v = ((spread(src) * a + spread(dst) * (32u - a)) >> 5) & SPREAD;
        return (uint16_t)(v | (v >> 16));
    }
    if (mode == GW_BLEND_MULTIPLY) {
        uint32_t dr = dst >> 11, dg = (dst >> 5) & 63u, db = dst & 31u;
        uint32_t mr = (dr * ((src >> 11) + 1u)) >> 5, mg = (dg * (((src >> 5) & 63u) + 1u)) >> 6, mb = (db * ((src & 31u) + 1u)) >> 5;
        return (uint16_t)(((mr * a + dr * (32u - a)) >> 5) << 11 | ((mg * a + dg * (32u - a)) >> 5) << 5 | ((mb * a + db * (32u - a)) >> 5));
    }
    uint32_t add = ((spread(src) * a) >> 5) & SPREAD;
    uint32_t r = (dst >> 11) + ((add >> 11) & 31u), g = ((dst >> 5) & 63u) + (add >> 21), b = (dst & 31u) + (add & 31u);
    return (uint16_t)((r > 31u ? 31u : r) << 11 | (g > 63u ? 63u : g) << 5 | (b > 31u ? 31u : b));
}

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(GWR_RGB565_ONLY) && !defined(GWR_NO_SIMD)
#define GWR_NEON
#include "gw_render_neon.h"
#endif

static inline uint32_t mix(const gwr_canvas *c, uint32_t dst, uint32_t src)
{
    return WIDE(c) ? blend_px(1, c->blend, c->blend_weight, dst, src) : blend_px(0, c->blend, c->blend_weight, dst, src);
}

/* ---- 一行像素的写入（绘制的内层循环） ----
 * 一次绘制里画布的像素格式和混合方式不变：按它们展开成 8 种循环（G&W 只有经典档的 4 种），循环里两者都是常量，
 * 不再逐像素判断，也不用每写一个像素就重读画布的字段。结果和逐像素调用 mix 完全相同。
 * BODY(T, W, M)：T 是像素类型，W 是否现代档，M 是混合方式。 */
#define BODY_MODES(BODY, T, W)                                                                                         \
    switch (c->blend) {                                                                                                \
    case GW_BLEND_ALPHA: BODY(T, W, GW_BLEND_ALPHA); break;                                                            \
    case GW_BLEND_ADD: BODY(T, W, GW_BLEND_ADD); break;                                                                \
    case GW_BLEND_MULTIPLY: BODY(T, W, GW_BLEND_MULTIPLY); break;                                                      \
    default: BODY(T, W, GW_BLEND_NONE); break;                                                                         \
    }
#ifdef GWR_RGB565_ONLY
#define DISPATCH(BODY) BODY_MODES(BODY, uint16_t, 0)
#else
#define DISPATCH(BODY)                                                                                                 \
    if (WIDE(c)) {                                                                                                     \
        BODY_MODES(BODY, uint32_t, 1)                                                                                  \
    } else {                                                                                                           \
        BODY_MODES(BODY, uint16_t, 0)                                                                                  \
    }
#endif

/* 从第 i 个像素起的 n 个像素写成同一个原生值 v。 */
static void row_fill(gwr_canvas *c, int64_t i, int64_t n, uint32_t v)
{
    uint32_t a = c->blend_weight;
#ifdef GWR_NEON
    if (WIDE(c)) {
        int64_t done = neon_fill((uint32_t *)c->pixels + i, n, v, c->blend, a);
        i += done;
        n -= done;
    }
#endif
#define FILL(T, W, M)                                                                                                  \
    {                                                                                                                  \
        T *d = (T *)c->pixels + i;                                                                                     \
        for (int64_t k = 0; k < n; k++) {                                                                              \
            d[k] = (T)blend_px(W, M, a, d[k], v);                                                                      \
        }                                                                                                              \
    }
    DISPATCH(FILL)
#undef FILL
}

/* 一段索引像素：从 d 起写 n 个，源从 src 起每次走 step 个字节；索引 v 满足 v − 1 < limit 的才画（0 透明），
 * 颜色是调色板 pal 的第 v 个，tinted 时都画成 tint；a 是混合的权重。limit 不能是 0（调用者先排除）。
 * 四个一组：先把四个源像素和它们的颜色都读出来，再按透明与否写。原因：顺序执行的核（Cortex-A53、M7）上，
 * “读源像素 → 查调色板 → 写”一个接一个地等，四个互不依赖的读可以叠在一起；透明的像素查的是第 1 个颜色（一定在
 * 调色板里），不写。结果和逐个处理相同。 */
#define INDEX_RUN(T, W, M)                                                                                             \
    {                                                                                                                  \
        const T *colors = (const T *)pal;                                                                              \
        int64_t k = 0;                                                                                                 \
        for (; k + 4 <= n; k += 4, src += 4 * step) {                                                                  \
            uint32_t s0 = src[0], s1 = src[step], s2 = src[2 * step], s3 = src[3 * step];                              \
            int o0 = s0 - 1u < limit, o1 = s1 - 1u < limit, o2 = s2 - 1u < limit, o3 = s3 - 1u < limit;                \
            uint32_t c0 = tinted ? tint : colors[o0 ? s0 : 1u], c1 = tinted ? tint : colors[o1 ? s1 : 1u];             \
            uint32_t c2 = tinted ? tint : colors[o2 ? s2 : 1u], c3 = tinted ? tint : colors[o3 ? s3 : 1u];             \
            if (o0) {                                                                                                  \
                d[k] = (T)blend_px(W, M, a, d[k], c0);                                                                 \
            }                                                                                                          \
            if (o1) {                                                                                                  \
                d[k + 1] = (T)blend_px(W, M, a, d[k + 1], c1);                                                         \
            }                                                                                                          \
            if (o2) {                                                                                                  \
                d[k + 2] = (T)blend_px(W, M, a, d[k + 2], c2);                                                         \
            }                                                                                                          \
            if (o3) {                                                                                                  \
                d[k + 3] = (T)blend_px(W, M, a, d[k + 3], c3);                                                         \
            }                                                                                                          \
        }                                                                                                              \
        for (; k < n; k++, src += step) {                                                                              \
            uint32_t s = *src;                                                                                         \
            if (s - 1u < limit) {                                                                                      \
                d[k] = (T)blend_px(W, M, a, d[k], tinted ? tint : colors[s]);                                          \
            }                                                                                                          \
        }                                                                                                              \
    }

/* 从第 i 个像素起画 n 个索引像素（INDEX_RUN）。 */
static void row_index(gwr_canvas *c, int64_t i, const uint8_t *src, int32_t step, int64_t n, const void *pal,
                      uint32_t limit, int tinted, uint32_t tint)
{
    if (limit == 0) {
        return;
    }
    uint32_t a = c->blend_weight;
#define INDEX(T, W, M)                                                                                                 \
    {                                                                                                                  \
        T *d = (T *)c->pixels + i;                                                                                     \
        INDEX_RUN(T, W, M)                                                                                             \
    }
    DISPATCH(INDEX)
#undef INDEX
}

void gwr_set_blend(gwr_canvas *c, uint32_t mode, uint32_t alpha)
{
    if (mode != GW_BLEND_ALPHA && mode != GW_BLEND_ADD && mode != GW_BLEND_MULTIPLY) {
        mode = GW_BLEND_NONE;
    }
    c->blend = (uint8_t)mode;
    alpha = alpha > 255u ? 255u : alpha;
    c->blend_weight = (uint16_t)(WIDE(c) ? alpha + (alpha >> 7) : (alpha + 4u) >> 3);
}

void gwr_set_origin(gwr_canvas *c, int32_t x, int32_t y)
{
    c->origin_x = (int32_t)max64(-COORD_MAX, min64(COORD_MAX, x));
    c->origin_y = (int32_t)max64(-COORD_MAX, min64(COORD_MAX, y));
}

/* 记绘制量（见 gw_render.h）：pixels 个像素，乘上权重 weight，到 UINT32_MAX 封顶。 */
static void charge(gwr_canvas *c, uint64_t pixels, uint32_t weight)
{
    uint64_t v = (uint64_t)c->cost + pixels * weight;
    c->cost = v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

/* 当前混合方式下每个像素的权重。 */
static uint32_t pixel_weight(const gwr_canvas *c)
{
    return c->costs->px[c->blend & 3u];
}

/* 一个绘制调用的固定开销。 */
static void call_cost(gwr_canvas *c)
{
    charge(c, c->costs->call, 1);
}

/* 记下一次绘制画过的范围 [x0, x1) × [y0, y1)（已经按裁剪区截好）：暂存区据此只放大画过的部分。 */
static inline void touch(gwr_canvas *c, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
    c->dirty_x0 = (int32_t)min64(c->dirty_x0, x0);
    c->dirty_y0 = (int32_t)min64(c->dirty_y0, y0);
    c->dirty_x1 = (int32_t)max64(c->dirty_x1, x1);
    c->dirty_y1 = (int32_t)max64(c->dirty_y1, y1);
}

/* 第 y 行的 [x0, x1) 画成原生值 v：按裁剪区截断，按当前的混合方式写入。坐标已经加过原点。 */
static void span(gwr_canvas *c, int64_t y, int64_t x0, int64_t x1, uint32_t v)
{
    if (y < c->clip_y0 || y >= c->clip_y1) {
        return;
    }
    x0 = max64(x0, c->clip_x0);
    x1 = min64(x1, c->clip_x1);
    if (x1 <= x0) {
        return;
    }
    touch(c, x0, y, x1, y + 1);
    charge(c, (uint64_t)(x1 - x0) * c->costs->fill[c->blend & 3u] + c->costs->span, 1);
    row_fill(c, y * c->width + x0, x1 - x0, v);
}

/* ---- 倍数大于 1 的目标上原来的绘制（gw_render.h 的 gwr_canvas）----
 * stage_begin 做一块逻辑大小、倍数 1 的替身画布：像素是暂存区，直接覆盖（混合留到放大时做），其余状态照抄；
 * 原来的绘制函数画进替身；stage_end 把画过的范围逐块放大，按目标的混合方式写进物理像素，暂存区恢复成空的。 */
#ifdef GWR_RGB565_ONLY
#define STAGED(call)                                                                                                   \
    do {                                                                                                               \
    } while (0)
#else
static void stage_begin(const gwr_canvas *c, gwr_canvas *p)
{
    *p = *c;
    p->pixels = c->stage;
    p->width = p->lw = c->lw;
    p->height = p->lh = c->lh;
    p->scale = 1;
    p->snum = p->sden = 1;
    p->stage = NULL;
    p->clip_x0 = p->lclip_x0 = c->lclip_x0;
    p->clip_y0 = p->lclip_y0 = c->lclip_y0;
    p->clip_x1 = p->lclip_x1 = c->lclip_x1;
    p->clip_y1 = p->lclip_y1 = c->lclip_y1;
    p->blend = GW_BLEND_NONE;
    p->blend_weight = 256;
    p->cost = 0;
    p->dirty_x0 = p->dirty_y0 = INT32_MAX;
    p->dirty_x1 = p->dirty_y1 = INT32_MIN;
}

static void stage_end(gwr_canvas *c, const gwr_canvas *p)
{
    uint32_t s = c->snum, a = c->blend_weight;
    uint64_t logical = p->cost > c->costs->call ? p->cost - c->costs->call : 0u;
    charge(c, c->costs->call, 1);
    charge(c, logical * c->snum * c->snum / ((uint64_t)c->sden * c->sden), 1);
    if (p->dirty_x0 >= p->dirty_x1 || p->dirty_y0 >= p->dirty_y1) {
        return;
    }
    int32_t lw = p->width;
    if (c->sden > 1u) {
        /* 小数倍数：逻辑像素 (x, y) 放大成 [px(x), px(x + 1)) × [px(y), px(y + 1)) 的块，块一宽一窄、相邻的不留缝 */
#define EXPAND_FRAC(T, W, M)                                                                                           \
        for (int32_t y = p->dirty_y0; y < p->dirty_y1; y++) {                                                          \
            uint32_t *src = c->stage + (int64_t)y * lw;                                                                \
            int64_t py0 = gwr_px(c, y), py1 = gwr_px(c, y + 1);                                                        \
            int64_t px1 = gwr_px(c, p->dirty_x0);                                                                      \
            for (int32_t x = p->dirty_x0; x < p->dirty_x1; x++) {                                                      \
                int64_t px0 = px1;                                                                                     \
                px1 = gwr_px(c, x + 1);                                                                                \
                uint32_t v = src[x];                                                                                   \
                if (v == GWR_STAGE_EMPTY) {                                                                            \
                    continue;                                                                                          \
                }                                                                                                      \
                src[x] = GWR_STAGE_EMPTY;                                                                              \
                for (int64_t yy = py0; yy < py1; yy++) {                                                               \
                    T *d = (T *)c->pixels + yy * c->width;                                                             \
                    for (int64_t xx = px0; xx < px1; xx++) {                                                           \
                        d[xx] = (T)blend_px(W, M, a, d[xx], v);                                                        \
                    }                                                                                                  \
                }                                                                                                      \
            }                                                                                                          \
        }
        BODY_MODES(EXPAND_FRAC, uint32_t, 1)
#undef EXPAND_FRAC
        return;
    }
#define EXPAND(T, W, M)                                                                                                \
    for (int32_t y = p->dirty_y0; y < p->dirty_y1; y++) {                                                              \
        uint32_t *src = c->stage + (int64_t)y * lw;                                                                    \
        for (int32_t x = p->dirty_x0; x < p->dirty_x1; x++) {                                                          \
            uint32_t v = src[x];                                                                                       \
            if (v == GWR_STAGE_EMPTY) {                                                                                \
                continue;                                                                                              \
            }                                                                                                          \
            src[x] = GWR_STAGE_EMPTY;                                                                                  \
            T *d = (T *)c->pixels + (int64_t)y * s * c->width + (int64_t)x * s;                                        \
            for (uint32_t r = 0; r < s; r++, d += c->width) {                                                          \
                for (uint32_t k = 0; k < s; k++) {                                                                     \
                    d[k] = (T)blend_px(W, M, a, d[k], v);                                                              \
                }                                                                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }
    BODY_MODES(EXPAND, uint32_t, 1)
#undef EXPAND
}

/* 原来的绘制函数开头用：目标的倍数大于 1 时，把 call（用替身 p_ 作画布再调一次自己）画进暂存区再放大，然后返回。 */
#define STAGED(call)                                                                                                   \
    do {                                                                                                               \
        if (c->scale > 1u) {                                                                                           \
            gwr_canvas p_;                                                                                             \
            stage_begin(c, &p_);                                                                                       \
            call;                                                                                                      \
            stage_end(c, &p_);                                                                                         \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)
#endif

void gwr_clear(gwr_canvas *c, gw_color color)
{
    uint32_t n = (uint32_t)(c->width * c->height), v = gwr_native(c, color);
    charge(c, c->costs->call + n / c->costs->clear_div, 1);
    if (WIDE(c)) {
        uint32_t *d = (uint32_t *)c->pixels, i = 0;
#ifdef GWR_NEON
        i = (uint32_t)neon_fill(d, n, v, GW_BLEND_NONE, 256u);
#endif
        for (; i < n; i++) {
            d[i] = v;
        }
    } else {
        uint16_t *d = (uint16_t *)c->pixels;
        for (uint32_t i = 0; i < n; i++) {
            d[i] = (uint16_t)v;
        }
    }
}

void gwr_fill_rect(gwr_canvas *c, gw_rect r, gw_color color_in)
{
    if (c->scale > 1u) {
        /* 倍数大于 1 时不经暂存区：裁剪区是倍数的整数倍，逻辑矩形截好后乘倍数直接逐行写物理像素，按混合方式写。
         * 画出来和暂存再放大逐字节相同；绘制量也照暂存的算法记：调用一次，加逻辑像素数乘倍数的平方（暂存时不混合，权重 1）。 */
        charge(c, c->costs->call, 1);
        uint32_t v = gwr_native(c, color_in);
        int64_t x = shift(r.x, c->origin_x), y = shift(r.y, c->origin_y);
        int64_t x0 = max64(x, c->lclip_x0), x1 = min64(x + r.w, c->lclip_x1);
        int64_t y0 = max64(y, c->lclip_y0), y1 = min64(y + r.h, c->lclip_y1);
        if (x0 >= x1 || y0 >= y1) {
            return;
        }
        charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0) * c->snum * c->snum / ((uint64_t)c->sden * c->sden), 1);
        int64_t px0 = gwr_px(c, x0), px1 = gwr_px(c, x1);
        for (int64_t py = gwr_px(c, y0), py1 = gwr_px(c, y1); py < py1; py++) {
            row_fill(c, py * c->width + px0, px1 - px0, v);
        }
        return;
    }
    STAGED(gwr_fill_rect(&p_, r, color_in));
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    int64_t x = shift(r.x, c->origin_x), y = shift(r.y, c->origin_y);
    int64_t y1 = min64(y + r.h, c->clip_y1);
    for (int64_t py = max64(y, c->clip_y0); py < y1; py++) {
        span(c, py, x, x + r.w, color);
    }
}

void gwr_draw_rect(gwr_canvas *c, gw_rect r, gw_color color_in)
{
    STAGED(gwr_draw_rect(&p_, r, color_in));
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    int64_t x = shift(r.x, c->origin_x), y = shift(r.y, c->origin_y);
    span(c, y, x, x + r.w, color);
    if (r.h > 1) {
        span(c, y + r.h - 1, x, x + r.w, color);
    }
    int64_t y1 = min64(y + r.h - 1, c->clip_y1);
    for (int64_t py = max64(y + 1, c->clip_y0); py < y1; py++) {
        span(c, py, x, x + 1, color);
        if (r.w > 1) {
            span(c, py, x + r.w - 1, x + r.w, color);
        }
    }
}

/* 向负无穷取整的除法，b > 0。 */
static int64_t floor_div(int64_t a, int64_t b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* a / b，a ≥ 0、b > 0：都放得进 32 位时用 32 位除法（32 位 CPU 上是一条指令，64 位的要调库函数）。 */
static inline int64_t udiv(int64_t a, int64_t b)
{
    return a <= (int64_t)UINT32_MAX && b <= (int64_t)UINT32_MAX ? (int64_t)((uint32_t)a / (uint32_t)b) : a / b;
}

/* 线段，两个端点都画。沿变化大的那个方向每走一格画一个像素：走了 i 格时，另一个方向的位置是
 * 起点 + floor((2·i·d + n) / (2·n))（n 是总格数，d 是另一个方向的总变化），即四舍五入。
 * 这个算式可以从任意一格算起，所以只遍历落在裁剪区里的那一段。 */
void gwr_draw_line(gwr_canvas *c, int32_t ax, int32_t ay, int32_t bx, int32_t by, gw_color color_in)
{
    STAGED(gwr_draw_line(&p_, ax, ay, bx, by, color_in));
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    int64_t x0 = shift(ax, c->origin_x), y0 = shift(ay, c->origin_y);
    int64_t x1 = shift(bx, c->origin_x), y1 = shift(by, c->origin_y);
    int64_t dx = x1 - x0, dy = y1 - y0;
    int64_t adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steep = ady > adx;
    /* 主方向 m（走的方向），副方向 s。 */
    int64_t m0 = steep ? y0 : x0, s0 = steep ? x0 : y0;
    int64_t n = steep ? ady : adx, d = steep ? dx : dy, dir = (steep ? dy : dx) < 0 ? -1 : 1;
    int64_t lo = steep ? c->clip_y0 : c->clip_x0, hi = steep ? c->clip_y1 : c->clip_x1;
    if (n == 0) {
        span(c, y0, x0, x0 + 1, color);
        return;
    }
    /* 主方向的坐标 m0 + dir·i 落在 [lo, hi) 里的 i 的范围。 */
    int64_t i0, i1;
    if (dir > 0) {
        i0 = max64(0, lo - m0);
        i1 = min64(n, hi - 1 - m0);
    } else {
        i0 = max64(0, m0 - (hi - 1));
        i1 = min64(n, m0 - lo);
    }
    if (i0 > i1) {
        return;
    }
    /* 副方向逐格递推：sv 和 acc 是 s0 + floor((2·i·d + n) / 2n) 和那个余数（0 ≤ acc < 2n）；|2d| ≤ 2n，每走一格
     * 最多进退一。像素的下标跟着递推（无符号的回绕，落在裁剪区里时就是真实的下标）。sv 单调，画了的格子连成一段，
     * 画过的范围和绘制量最后按第一格和最后一格一起记（和逐像素调用 span 相同）。不混合时直接写。 */
    int64_t den = 2 * n, acc = 2 * i0 * d + n, q = floor_div(acc, den), step = 2 * d, sv = s0 + q;
    int64_t slo = steep ? c->clip_x0 : c->clip_y0, shi = steep ? c->clip_x1 : c->clip_y1, first = -1, last = -1, fs = 0, ls = 0;
    uintptr_t w = (uintptr_t)c->width, m = (uintptr_t)(m0 + dir * i0);
    uintptr_t idx = steep ? m * w + (uintptr_t)sv : (uintptr_t)sv * w + m;
    uintptr_t mstep = steep ? (uintptr_t)dir * w : (uintptr_t)dir, sstep = steep ? 1u : w;
    int direct = c->blend == GW_BLEND_NONE, wide = WIDE(c);
    acc -= q * den;
    for (int64_t i = i0; i <= i1; i++) {
        if (sv >= slo && sv < shi) {
            if (!direct) {
                row_fill(c, (int64_t)idx, 1, color);
            } else if (wide) {
                ((uint32_t *)c->pixels)[idx] = color;
            } else {
                ((uint16_t *)c->pixels)[idx] = (uint16_t)color;
            }
            if (first < 0) {
                first = i;
                fs = sv;
            }
            last = i;
            ls = sv;
        }
        idx += mstep;
        acc += step;
        if (acc >= den) {
            acc -= den;
            sv++;
            idx += sstep;
        } else if (acc < 0) {
            acc += den;
            sv--;
            idx -= sstep;
        }
    }
    if (first >= 0) {
        int64_t ma = m0 + dir * first, mb = m0 + dir * last;
        int64_t mlo = min64(ma, mb), mhi = max64(ma, mb), slo2 = min64(fs, ls), shi2 = max64(fs, ls);
        if (steep) {
            touch(c, slo2, mlo, shi2 + 1, mhi + 1);
        } else {
            touch(c, mlo, slo2, mhi + 1, shi2 + 1);
        }
        charge(c, (uint64_t)(last - first + 1), pixel_weight(c) + c->costs->line_px);
    }
}

/* 圆：像素 (dx, dy)（相对圆心）在圆内的条件是 dx² + dy² ≤ r² + r。第 dy 行的半宽是满足条件的最大 dx，行在圆外时是 −1。 */
static int64_t half_width(int64_t r, int64_t dy)
{
    int64_t v = r * r + r - dy * dy;
    return v < 0 ? -1 : (int64_t)gw_isqrt((uint32_t)v);
}

void gwr_draw_circle(gwr_canvas *c, int32_t cx0, int32_t cy0, int32_t r0, gw_color color_in, uint32_t fill)
{
    STAGED(gwr_draw_circle(&p_, cx0, cy0, r0, color_in, fill));
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    if (r0 < 0) {
        return;
    }
    int64_t cx = shift(cx0, c->origin_x), cy = shift(cy0, c->origin_y), r = min64(r0, 32767);
    int64_t y1 = min64(cy + r, c->clip_y1 - 1), y0 = max64(cy - r, c->clip_y0);
    if (y0 <= y1) {
        charge(c, (uint64_t)(y1 - y0 + 1), c->costs->circle_row); /* 每行开方求半宽 */
    }
    for (int64_t y = y0; y <= y1; y++) {
        int64_t dy = y < cy ? cy - y : y - cy;
        int64_t w = half_width(r, dy);
        if (fill) {
            span(c, y, cx - w, cx + w + 1, color);
            continue;
        }
        /* 圆周：圆内的像素里，左右或上下有一个邻居在圆外的。这一行里是半宽处往里，直到下一行（离圆心更远的那行）的半宽之外。 */
        int64_t inner = min64(half_width(r, dy + 1) + 1, w);
        if (inner <= 0) {
            span(c, y, cx - w, cx + w + 1, color);
        } else {
            span(c, y, cx - w, cx - inner + 1, color);
            span(c, y, cx + inner, cx + w + 1, color);
        }
    }
}

/* 三角形：像素中心在三角形内就画；正好落在边上的像素按左上规则归属（左边和上边的算在内），
 * 所以共用一条边的两个三角形不会重画也不会漏画。顶点顺序不限。 */
void gwr_fill_triangle(gwr_canvas *c, int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t cx0, int32_t cy0, gw_color color_in)
{
    STAGED(gwr_fill_triangle(&p_, ax, ay, bx, by, cx0, cy0, color_in));
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    int64_t x[3] = {shift(ax, c->origin_x), shift(bx, c->origin_x), shift(cx0, c->origin_x)};
    int64_t y[3] = {shift(ay, c->origin_y), shift(by, c->origin_y), shift(cy0, c->origin_y)};
    int64_t area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area == 0) {
        return;
    }
    if (area < 0) { /* 统一成屏幕上顺时针（y 向下时面积为正） */
        int64_t t = x[1];
        x[1] = x[2];
        x[2] = t;
        t = y[1];
        y[1] = y[2];
        y[2] = t;
    }
    int64_t minx = max64(min64(x[0], min64(x[1], x[2])), c->clip_x0), maxx = min64(max64(x[0], max64(x[1], x[2])), c->clip_x1 - 1);
    int64_t miny = max64(min64(y[0], min64(y[1], y[2])), c->clip_y0), maxy = min64(max64(y[0], max64(y[1], y[2])), c->clip_y1 - 1);
    /* 三条边的边函数（乘 2，按像素中心取值）：E = (py − y0)·dx − (px − x0)·dy，在内侧为正。
     * 左上规则：左边（dy < 0，向上走）和上边（dy == 0 且 dx > 0）上的像素算在内，其余的边要严格为正。 */
    int64_t ex[3], ey[3], bias[3], e0[3];
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        int64_t dx = x[j] - x[i], dy = y[j] - y[i];
        ex[i] = -2 * dy; /* px 加 1 时 E 的变化 */
        ey[i] = 2 * dx;  /* py 加 1 时 E 的变化 */
        bias[i] = (dy < 0 || (dy == 0 && dx > 0)) ? 0 : 1;
        e0[i] = (2 * miny + 1 - 2 * y[i]) * dx - (2 * minx + 1 - 2 * x[i]) * dy;
    }
    /* 一行里像素 minx + k 在边 i 内侧的条件 e0 + ex·k ≥ bias 是 k 的半边区间，三个求交就是这一行画的那段：
     * 每行每条边一次除法，不逐像素试（数小时用 32 位除法，32 位 CPU 上是一条指令）。 */
    if (miny <= maxy && minx <= maxx) {
        charge(c, (uint64_t)(maxy - miny + 1), c->costs->tri_row); /* 每行三条边各一次除法 */
    }
    for (int64_t py = miny; py <= maxy; py++) {
        int64_t lo = 0, hi = maxx - minx;
        for (int i = 0; i < 3 && lo <= hi; i++) {
            int64_t a = e0[i] - bias[i], b = ex[i];
            if (b == 0) {
                if (a < 0) {
                    hi = -1;
                }
                continue;
            }
            /* b > 0：k ≥ ⌈−a / b⌉；b < 0：k ≤ ⌊a / −b⌋ */
            int64_t num = b > 0 ? -a : a, den = b > 0 ? b : -b, q;
            if (num > -(1 << 30) && num < (1 << 30) && den < (1 << 30)) {
                int32_t n = (int32_t)num, d = (int32_t)den;
                q = b > 0 ? (n > 0 ? (n + d - 1) / d : -(-n / d)) : (n >= 0 ? n / d : -((-n + d - 1) / d));
            } else {
                q = b > 0 ? -floor_div(-num, den) : floor_div(num, den);
            }
            if (b > 0) {
                lo = max64(lo, q);
            } else {
                hi = min64(hi, q);
            }
        }
        if (lo <= hi) {
            span(c, py, minx + lo, minx + hi + 1, color);
        }
        e0[0] += ey[0];
        e0[1] += ey[1];
        e0[2] += ey[2];
    }
}

void gwr_set_clip(gwr_canvas *c, gw_rect r)
{
    c->lclip_x0 = (int32_t)min64(max64(r.x, 0), c->lw);
    c->lclip_y0 = (int32_t)min64(max64(r.y, 0), c->lh);
    c->lclip_x1 = (int32_t)max64(min64((int64_t)r.x + r.w, c->lw), c->lclip_x0);
    c->lclip_y1 = (int32_t)max64(min64((int64_t)r.y + r.h, c->lh), c->lclip_y0);
    c->clip_x0 = (int32_t)gwr_px(c, c->lclip_x0);
    c->clip_y0 = (int32_t)gwr_px(c, c->lclip_y0);
    c->clip_x1 = (int32_t)gwr_px(c, c->lclip_x1);
    c->clip_y1 = (int32_t)gwr_px(c, c->lclip_y1);
}

void gwr_set_palette(gwr_canvas *c, const gw_color *colors, uint32_t first, uint32_t count)
{
    if (colors == NULL || first >= 256) {
        return;
    }
    if (count > 256 - first) {
        count = 256 - first;
    }
    /* 存成原生值，元素的大小和画布的像素一样（pal_get 按画布取）。 */
    for (uint32_t i = 0; i < count; i++) {
        uint32_t v = gwr_native(c, colors[i]);
        if (WIDE(c)) {
            c->palette.p32[first + i] = v;
        } else {
            c->palette.p16[first + i] = (uint16_t)v;
        }
    }
}

GWR_COLD void gwr_image_pixels(gwr_image *img, const void *pixels, uint32_t width, uint32_t height, uint32_t bpp)
{
    img->width = (uint16_t)width;
    img->height = (uint16_t)height;
    img->frames = pixels != NULL && width != 0 && height != 0 && width <= 0xFFFFu && height <= 0xFFFFu ? 1u : 0u;
    img->first_char = 0;
    img->colors = (uint8_t)bpp;
    img->pixels = (const uint8_t *)pixels;
}

/* 真彩色图第 i 个像素的原生值，*key 返回它是不是 GW_COLOR_KEY。4 字节的源是 0x00RRGGBB（现代档的画布或游戏给的
 * gw_color），在经典档的画布上截成 RGB565；2 字节的源是 RGB565，只出现在经典档的画布上。 */
static inline uint32_t rgb_get(const gwr_canvas *c, const gwr_image *img, uint32_t i, int *key)
{
    if (img->colors == 4u) {
        uint32_t v = ((const uint32_t *)(const void *)img->pixels)[i] & 0xFFFFFFu;
        *key = v == GW_COLOR_KEY;
        return gwr_native(c, v);
    }
    uint32_t v = ((const uint16_t *)(const void *)img->pixels)[i];
    *key = v == 0xF81Fu;
    return v;
}

/* 从第 i 个像素起画真彩色图的 n 个像素：源从第 p 个像素起每次走 step 个；keyed 时 GW_COLOR_KEY 透明，tinted 时
 * 不透明的像素都画成 tint。每个像素的取值和 rgb_get 相同。 */
static void row_rgb(gwr_canvas *c, int64_t i, const gwr_image *img, uint32_t p, int32_t step, int64_t n, int keyed,
                    int tinted, uint32_t tint)
{
    uint32_t a = c->blend_weight;
#ifdef GWR_NEON
    if (WIDE(c) && img->colors == 4u && step == 1 && !tinted) {
        int64_t done = neon_copy((uint32_t *)c->pixels + i, (const uint32_t *)(const void *)img->pixels + p, n, keyed, c->blend, a);
        i += done;
        p += (uint32_t)done;
        n -= done;
    }
#endif
#define RGB_ROW(T, W, M)                                                                                               \
    {                                                                                                                  \
        T *d = (T *)c->pixels + i;                                                                                     \
        if (img->colors == 4u) {                                                                                       \
            const uint32_t *s = (const uint32_t *)(const void *)img->pixels + p;                                       \
            for (int64_t k = 0; k < n; k++, s += step) {                                                               \
                uint32_t v = *s & 0xFFFFFFu;                                                                           \
                if (!(keyed && v == GW_COLOR_KEY)) {                                                                   \
                    d[k] = (T)blend_px(W, M, a, d[k], tinted ? tint : (W) ? v : pack565(v));                           \
                }                                                                                                      \
            }                                                                                                          \
        } else {                                                                                                       \
            const uint16_t *s = (const uint16_t *)(const void *)img->pixels + p;                                       \
            for (int64_t k = 0; k < n; k++, s += step) {                                                               \
                uint32_t v = *s;                                                                                       \
                if (!(keyed && v == 0xF81Fu)) {                                                                        \
                    d[k] = (T)blend_px(W, M, a, d[k], tinted ? tint : v);                                              \
                }                                                                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }
    DISPATCH(RGB_ROW)
#undef RGB_ROW
}

/* 真彩色图的一块：flags 里的 GW_DRAW_KEYED 让 GW_COLOR_KEY 透明，GW_DRAW_TINT 把不透明的像素都画成 tint（原生值）。 */
static void blit_rgb(gwr_canvas *c, const gwr_image *img, int32_t sx, int32_t sy, int32_t sw, int32_t sh, int64_t x, int64_t y,
                     int32_t x0, int32_t x1, int32_t y0, int32_t y1, uint32_t flags, uint32_t tint)
{
    int32_t step = (flags & GW_FLIP_X) ? -1 : 1;
    int keyed = (flags & GW_DRAW_KEYED) != 0, tinted = (flags & GW_DRAW_TINT) != 0, plain = c->blend == GW_BLEND_NONE;
    for (int32_t py = y0; py < y1; py++) {
        int32_t v = (int32_t)(py - y);
        if (flags & GW_FLIP_Y) {
            v = sh - 1 - v;
        }
        int32_t u = (int32_t)(x0 - x);
        uint32_t p = (uint32_t)((sy + v) * img->width + sx + ((flags & GW_FLIP_X) ? sw - 1 - u : u));
        int64_t row = (int64_t)py * c->width;
        if (plain && !tinted && !keyed && step == 1 && img->colors == c->bpp) {
            /* 和画布同一种格式（画布画到画布上）：整行复制。 */
            memcpy((uint8_t *)c->pixels + (row + x0) * c->bpp, img->pixels + (size_t)p * c->bpp, (size_t)(x1 - x0) * c->bpp);
            continue;
        }
        row_rgb(c, row + x0, img, p, step, x1 - x0, keyed, tinted, tint);
    }
}

/* 画一帧里的一块 [sx, sx + sw) × [sy, sy + sh)，左上角落在 (x, y)（已经加过原点），不缩放不旋转。
 * flags：GW_FLIP_X / GW_FLIP_Y 在这一块之内翻转；GW_DRAW_TINT 把非 0 的像素都画成 tint（原生值）。 */
static void blit(gwr_canvas *c, const gwr_image *img, uint32_t frame, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
                 int64_t x, int64_t y, uint32_t flags, uint32_t tint)
{
    int32_t x0 = (int32_t)max64(x, c->clip_x0), x1 = (int32_t)min64(x + sw, c->clip_x1);
    int32_t y0 = (int32_t)max64(y, c->clip_y0), y1 = (int32_t)min64(y + sh, c->clip_y1);
    if (x0 >= x1 || y0 >= y1 || (img->first_char == 0 && img->colors == GWR_RGBA)) { /* 带 alpha 的图不当瓦片、字体画 */
        return;
    }
    touch(c, x0, y0, x1, y1);
    const gwr_costs *k = c->costs;
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0), k->blit_k * pixel_weight(c) + k->blit_a);
    charge(c, (uint64_t)(y1 - y0), k->blit_row);
    if (img->first_char == 0) {
        blit_rgb(c, img, sx, sy, sw, sh, x, y, x0, x1, y0, y1, flags, tint);
        return;
    }
    const uint8_t *frame_px = img->pixels + (uint32_t)frame * (uint32_t)(img->width * img->height);
    int32_t step = (flags & GW_FLIP_X) ? -1 : 1;
    int tinted = (flags & GW_DRAW_TINT) != 0;
    uint32_t limit, a = c->blend_weight;
    const void *pal = image_palette(c, img, &limit);
    if (limit == 0) {
        return;
    }
    int64_t n = x1 - x0;
    /* 按像素格式和混合方式分派一次，行循环在里面。 */
#define BLIT_INDEX(T, W, M)                                                                                            \
    for (int32_t py = y0; py < y1; py++) {                                                                             \
        int32_t v = (int32_t)(py - y);                                                                                 \
        if (flags & GW_FLIP_Y) {                                                                                       \
            v = sh - 1 - v;                                                                                            \
        }                                                                                                              \
        int32_t u = (int32_t)(x0 - x);                                                                                 \
        const uint8_t *src = frame_px + (sy + v) * img->width + sx + ((flags & GW_FLIP_X) ? sw - 1 - u : u);           \
        T *d = (T *)c->pixels + (int64_t)py * c->width + x0;                                                           \
        INDEX_RUN(T, W, M)                                                                                             \
    }
    DISPATCH(BLIT_INDEX)
#undef BLIT_INDEX
}

void gwr_draw_image(gwr_canvas *c, const gwr_image *img, uint32_t frame, int32_t x, int32_t y, uint32_t flags)
{
    if (img != NULL && img->first_char == 0 && img->colors == GWR_RGBA) { /* 带 alpha 的图只按物理像素取样画 */
        gw_image_draw d;
        memset(&d, 0, sizeof(d));
        d.size = sizeof(d);
        d.x = x;
        d.y = y;
        d.flags = flags & (GW_FLIP_X | GW_FLIP_Y);
        gwr_draw_image_scaled(c, img, 1, 1, frame, &d);
        return;
    }
    STAGED(gwr_draw_image(&p_, img, frame, x, y, flags));
    call_cost(c);
    if (img == NULL || frame >= img->frames) {
        return;
    }
    blit(c, img, frame, 0, 0, img->width, img->height, shift(x, c->origin_x), shift(y, c->origin_y),
         flags & (GW_FLIP_X | GW_FLIP_Y), 0u);
}

/* 缩放的上下限：小于 1/256 的不画，大于 256 的按 256 算。 */
#define SCALE_MIN 256
#define SCALE_MAX (256 * 65536)

/* 原来的 draw_image_ex：每个目标像素取一次样，最近的像素。 */
static void image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *d)
{
    call_cost(c);
    if (img == NULL || d == NULL || frame >= img->frames || d->size < sizeof(gw_image_draw)) {
        return;
    }
    /* 要画的那一块：与整帧求交。 */
    int32_t sx = 0, sy = 0, sw = img->width, sh = img->height;
    if (d->src.w != 0 && d->src.h != 0) {
        int32_t x1 = (int32_t)min64((int32_t)d->src.x + d->src.w, sw), y1 = (int32_t)min64((int32_t)d->src.y + d->src.h, sh);
        sx = (int32_t)max64(d->src.x, 0);
        sy = (int32_t)max64(d->src.y, 0);
        sw = x1 - sx;
        sh = y1 - sy;
        if (sw <= 0 || sh <= 0) {
            return;
        }
    }
    /* 原点相对截出来的这一块（src 的左上角被帧边界截掉时跟着移动）。 */
    int32_t ox = d->origin_x - (sx - (d->src.w != 0 && d->src.h != 0 ? d->src.x : 0));
    int32_t oy = d->origin_y - (sy - (d->src.w != 0 && d->src.h != 0 ? d->src.y : 0));
    int64_t x = shift(d->x, c->origin_x), y = shift(d->y, c->origin_y);
    uint32_t flags = d->flags & (GW_FLIP_X | GW_FLIP_Y | GW_DRAW_TINT | (img->first_char == 0 ? GW_DRAW_KEYED : 0u));
    int64_t scale_x = d->scale_x != 0 ? d->scale_x : GW_FX_ONE, scale_y = d->scale_y != 0 ? d->scale_y : GW_FX_ONE;
    int32_t angle = d->angle & (GW_ANGLE_FULL - 1);
    uint32_t tint = gwr_native(c, d->tint);
    if (angle == 0 && scale_x == GW_FX_ONE && scale_y == GW_FX_ONE) {
        blit(c, img, frame, sx, sy, sw, sh, x - ox, y - oy, flags, tint);
        return;
    }
    int64_t ax = scale_x < 0 ? -scale_x : scale_x, ay = scale_y < 0 ? -scale_y : scale_y;
    if (ax < SCALE_MIN || ay < SCALE_MIN) {
        return;
    }
    if (ax > SCALE_MAX) {
        scale_x = scale_x < 0 ? -SCALE_MAX : SCALE_MAX;
    }
    if (ay > SCALE_MAX) {
        scale_y = scale_y < 0 ? -SCALE_MAX : SCALE_MAX;
    }
    int64_t cs = gw_cos(angle), sn = gw_sin(angle);
    /* 目标像素的范围：把这一块的四个角变换到屏幕上（16.16），取外接矩形再放宽 1 像素；真正画不画由下面的取样决定。 */
    int64_t minx = INT64_MAX, maxx = INT64_MIN, miny = INT64_MAX, maxy = INT64_MIN;
    for (int i = 0; i < 4; i++) {
        int64_t u = ((i & 1) ? sw - ox : -ox) * scale_x, v = ((i & 2) ? sh - oy : -oy) * scale_y; /* 16.16 */
        int64_t px = (u * cs - v * sn) >> 16, py = (u * sn + v * cs) >> 16;
        minx = min64(minx, px);
        maxx = max64(maxx, px);
        miny = min64(miny, py);
        maxy = max64(maxy, py);
    }
    int64_t x0 = max64(x + (minx >> 16) - 1, c->clip_x0), x1 = min64(x + (maxx >> 16) + 2, c->clip_x1);
    int64_t y0 = max64(y + (miny >> 16) - 1, c->clip_y0), y1 = min64(y + (maxy >> 16) + 2, c->clip_y1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    touch(c, x0, y0, x1, y1);
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0), c->costs->xform_k * pixel_weight(c) + c->costs->xform_a);
    uint64_t inside = 0; /* 取样落在这一块里的像素（透明的也算）：最后按 xform_drawn 记 */
    /* 逆变换（16.16）：屏幕上相对 (x, y) 的偏移 (dx, dy) 对应这一块里的
     *   u = (dx·cos + dy·sin) / scale_x + ox，v = (−dx·sin + dy·cos) / scale_y + oy。
     * 偏移按像素中心取（半像素为单位的整数 2·dx + 1），U、V 是“16.16 × 半像素”的 64 位整数，
     * 每个像素只做加法；取样位置是 floor(u)、floor(v)，落在这一块之外就不画。 */
    int64_t inv_x = ((int64_t)1 << 32) / scale_x, inv_y = ((int64_t)1 << 32) / scale_y;
    int64_t m00 = (cs * inv_x) >> 16, m01 = (sn * inv_x) >> 16, m10 = (-sn * inv_y) >> 16, m11 = (cs * inv_y) >> 16;
    const uint8_t *src = img->pixels + (uint32_t)frame * (uint32_t)(img->width * img->height);
    int tinted = (flags & GW_DRAW_TINT) != 0;
    uint32_t limit;
    const void *pal = image_palette(c, img, &limit);
    int rgb = img->first_char == 0;
    uint32_t a = c->blend_weight;
    /* 每个像素按逆变换取样，按像素格式和混合方式展开（结果和逐像素调用 px_put 相同）。 */
#define EX_ROWS(T, W, M)                                                                                               \
    {                                                                                                                  \
        const T *colors = (const T *)pal;                                                                              \
        for (int64_t py = y0; py < y1; py++) {                                                                         \
            int64_t dx2 = 2 * (x0 - x) + 1, dy2 = 2 * (py - y) + 1;                                                    \
            int64_t U = m00 * dx2 + m01 * dy2 + (int64_t)ox * 131072, V = m10 * dx2 + m11 * dy2 + (int64_t)oy * 131072; \
            T *d = (T *)c->pixels + py * c->width;                                                                     \
            for (int64_t px = x0; px < x1; px++, U += 2 * m00, V += 2 * m10) {                                         \
                int64_t u = U >> 17, v = V >> 17;                                                                      \
                if (u < 0 || u >= sw || v < 0 || v >= sh) {                                                            \
                    continue;                                                                                          \
                }                                                                                                      \
                inside++;                                                                                              \
                if (flags & GW_FLIP_X) {                                                                               \
                    u = sw - 1 - u;                                                                                    \
                }                                                                                                      \
                if (flags & GW_FLIP_Y) {                                                                               \
                    v = sh - 1 - v;                                                                                    \
                }                                                                                                      \
                uint32_t color;                                                                                        \
                if (rgb) {                                                                                             \
                    int key;                                                                                           \
                    color = rgb_get(c, img, (uint32_t)((sy + v) * img->width + sx + u), &key);                         \
                    if ((flags & GW_DRAW_KEYED) && key) {                                                              \
                        continue;                                                                                      \
                    }                                                                                                  \
                } else {                                                                                               \
                    uint8_t p = src[(sy + v) * img->width + sx + u];                                                   \
                    if ((uint32_t)p - 1u >= limit) {                                                                   \
                        continue;                                                                                      \
                    }                                                                                                  \
                    color = colors[p];                                                                                 \
                }                                                                                                      \
                d[px] = (T)blend_px(W, M, a, d[px], tinted ? tint : color);                                            \
            }                                                                                                          \
        }                                                                                                              \
    }
    DISPATCH(EX_ROWS)
#undef EX_ROWS
    charge(c, inside, c->costs->xform_drawn);
}

static void image_hd(gwr_canvas *c, const gwr_image *img, uint32_t dn, uint32_t dd, uint32_t frame, const gw_image_draw *d);

void gwr_draw_image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *d)
{
    gwr_draw_image_scaled(c, img, 1, 1, frame, d);
}

/* 源的倍数大于 1，或者要求按物理像素取样（GW_DRAW_SUBPIXEL、GW_DRAW_SMOOTH）时按物理像素画；否则是原来的画法。 */
void gwr_draw_image_scaled(gwr_canvas *c, const gwr_image *img, uint32_t inum, uint32_t iden, uint32_t frame,
                           const gw_image_draw *d)
{
    int rgba = img != NULL && img->first_char == 0 && img->colors == GWR_RGBA;
    if (d != NULL && d->size >= sizeof(gw_image_draw) &&
        (rgba || inum > iden || (d->flags & (GW_DRAW_SUBPIXEL | GW_DRAW_SMOOTH)) != 0)) {
        image_hd(c, img, inum, iden, frame, d);
        return;
    }
    STAGED(image_ex(&p_, img, frame, d));
    image_ex(c, img, frame, d);
}

void gwr_draw_tiles(gwr_canvas *c, const gwr_image *tiles, const uint8_t *map, uint32_t map_w,
                    uint32_t map_h, int32_t x0, int32_t y0)
{
    STAGED(gwr_draw_tiles(&p_, tiles, map, map_w, map_h, x0, y0));
    call_cost(c);
    if (tiles == NULL || map == NULL) {
        return;
    }
    int64_t x = shift(x0, c->origin_x), y = shift(y0, c->origin_y);
    int64_t tw = tiles->width, th = tiles->height;
    /* 只遍历和裁剪区相交的瓦片。 */
    int64_t tx0 = max64(0, floor_div((int64_t)c->clip_x0 - x, tw));
    int64_t tx1 = min64(map_w, floor_div((int64_t)c->clip_x1 - 1 - x, tw) + 1);
    int64_t ty0 = max64(0, floor_div((int64_t)c->clip_y0 - y, th));
    int64_t ty1 = min64(map_h, floor_div((int64_t)c->clip_y1 - 1 - y, th) + 1);
    for (int64_t ty = ty0; ty < ty1; ty++) {
        for (int64_t tx = tx0; tx < tx1; tx++) {
            uint8_t v = map[ty * map_w + tx];
            if (v != 0 && (uint32_t)v - 1 < tiles->frames) {
                blit(c, tiles, (uint32_t)v - 1, 0, 0, (int32_t)tw, (int32_t)th, x + tx * tw, y + ty * th, 0, 0u);
            }
        }
    }
}

/* 一块单色位图（字形）的点画在 (x, y)（已经加过原点）：只画 [gx0, gx1) × [gy0, gy1) 里的点（已经按裁剪区截好），
 * BIT(gx, gy) 给出这一点画不画，color 是原生值，a 是混合的权重。按像素格式和混合方式展开，结果和逐点调用 span 相同。 */
#define GLYPH_DOTS(T, W, M)                                                                                            \
    {                                                                                                                  \
        touch(c, x + gx0, y + gy0, x + gx1, y + gy1);                                                                  \
        for (int64_t gy = gy0; gy < gy1; gy++) {                                                                       \
            T *d = (T *)c->pixels + (y + gy) * c->width + x;                                                           \
            for (int64_t gx = gx0; gx < gx1; gx++) {                                                                   \
                if (BIT(gx, gy)) {                                                                                     \
                    d[gx] = (T)blend_px(W, M, a, d[gx], color);                                                        \
                }                                                                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }

/* 每行最多 16 个点的字形（行的最高位在左，第 gx 个点是第 width − 1 − gx 位）。裁剪和记账一个字形只做一次：
 * 绘制量是落在裁剪区里的点数，和逐点记账的结果相同（到 UINT32_MAX 封顶，先加起来再封顶也一样）。 */
static void glyph_rows(gwr_canvas *c, const uint16_t *rows, int32_t width, int32_t height, int64_t x, int64_t y, uint32_t color)
{
    if (x >= c->clip_x1 || y >= c->clip_y1 || x + width <= c->clip_x0 || y + height <= c->clip_y0) {
        return;
    }
    int64_t gx0 = max64(0, c->clip_x0 - x), gx1 = min64(width, c->clip_x1 - x);
    int64_t gy0 = max64(0, c->clip_y0 - y), gy1 = min64(height, c->clip_y1 - y);
    uint32_t visible = ((1u << (gx1 - gx0)) - 1u) << (width - gx1), dots = 0;
    for (int64_t gy = gy0; gy < gy1; gy++) {
        for (uint32_t v = rows[gy] & visible; v != 0; v &= v - 1u) {
            dots++;
        }
    }
    charge(c, dots, c->costs->dot_k * pixel_weight(c) + c->costs->dot_a);
    uint32_t a = c->blend_weight;
#define BIT(gx, gy) ((rows[gy] >> (width - 1 - (gx))) & 1u)
    DISPATCH(GLYPH_DOTS)
#undef BIT
}

/* 系统字体的一个字形，(x, y) 已经加过原点，color 是原生值。 */
static void draw_glyph(gwr_canvas *c, const uint8_t rows[7], int64_t x, int64_t y, uint32_t color)
{
    uint16_t r[7];
    for (int i = 0; i < 7; i++) {
        r[i] = rows[i];
    }
    glyph_rows(c, r, 5, 7, x, y, color);
}

void gwr_draw_text(gwr_canvas *c, int32_t x0, int32_t y0, const char *text, gw_color color_in)
{
    STAGED(gwr_draw_text(&p_, x0, y0, text, color_in));
    call_cost(c);
    if (text == NULL) {
        return;
    }
    uint32_t color = gwr_native(c, color_in);
    int64_t x = shift(x0, c->origin_x), cx = x, cy = shift(y0, c->origin_y);
    for (; *text != '\0'; text++) {
        unsigned char ch = (unsigned char)*text;
        if (ch == '\n') {
            cx = x;
            cy += GW_FONT_HEIGHT;
            continue;
        }
        if (ch < GW_FONT_FIRST || ch >= GW_FONT_FIRST + GW_FONT_GLYPHS) {
            ch = '?';
        }
        draw_glyph(c, gw_font5x7[ch - GW_FONT_FIRST], cx, cy, color);
        cx += GW_FONT_WIDTH;
    }
}

void gwr_draw_text_image(gwr_canvas *c, const gwr_image *font, int32_t x0, int32_t y0, const char *text, gw_color color)
{
    STAGED(gwr_draw_text_image(&p_, font, x0, y0, text, color));
    if (font == NULL) {
        gwr_draw_text(c, x0, y0, text, color);
        return;
    }
    call_cost(c);
    if (text == NULL) {
        return;
    }
    int64_t x = shift(x0, c->origin_x), cx = x, cy = shift(y0, c->origin_y);
    for (; *text != '\0'; text++) {
        unsigned char ch = (unsigned char)*text;
        if (ch == '\n') {
            cx = x;
            cy += font->height;
            continue;
        }
        uint32_t frame = (uint32_t)ch - font->first_char;
        if (ch >= font->first_char && frame < font->frames) {
            blit(c, font, frame, 0, 0, font->width, font->height, cx, cy, GW_DRAW_TINT, gwr_native(c, color));
        }
        cx += font->width;
    }
}

/* ---- 渐变 ---- */

/* 颜色的 8 位分量。经典档先截成 RGB565 再展开（高位复制到低位），和画出来的颜色一致。 */
static void expand(const gwr_canvas *c, gw_color color, int32_t out[3])
{
    gw_color v = gwr_color(c, gwr_native(c, color));
    out[0] = (int32_t)(v >> 16);
    out[1] = (int32_t)((v >> 8) & 255u);
    out[2] = (int32_t)(v & 255u);
}

/* 4×4 有序抖动的阈值 0..15。 */
static const uint8_t bayer4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

/* 渐变的一个颜色 v（8 位的 R、G、B）截成 RGB565：抖动时先加上不到一级的阈值 t（5 位一级是 8，6 位一级是 4）。 */
static uint32_t dither565(const int32_t v[3], uint32_t t)
{
    uint32_t r5 = (uint32_t)(v[0] + (int32_t)(t >> 1)) >> 3, g6 = (uint32_t)(v[1] + (int32_t)(t >> 2)) >> 2;
    uint32_t b5 = (uint32_t)(v[2] + (int32_t)(t >> 1)) >> 3;
    return (r5 > 31u ? 31u : r5) << 11 | (g6 > 63u ? 63u : g6) << 5 | (b5 > 31u ? 31u : b5);
}

/* 渐变的一条线：竖直渐变是第 o 行的 [q0, q1) 列，水平渐变是第 o 列的 [q0, q1) 行；沿着这条线第 q 个像素的颜色是
 * col[q & 3]（经典档抖动时四个一循环，其余四个都一样）。按像素格式和混合方式展开。 */
static void gradient_line(gwr_canvas *c, int horizontal, int64_t o, int64_t q0, int64_t q1, const uint32_t col[4])
{
    uint32_t a = c->blend_weight;
    int64_t stride = horizontal ? c->width : 1;
#define LINE(T, W, M)                                                                                                  \
    {                                                                                                                  \
        T *d = (T *)c->pixels + (horizontal ? q0 * c->width + o : o * c->width + q0);                                  \
        for (int64_t q = q0; q < q1; q++, d += stride) {                                                               \
            *d = (T)blend_px(W, M, a, *d, col[q & 3]);                                                                 \
        }                                                                                                              \
    }
    DISPATCH(LINE)
#undef LINE
}

void gwr_fill_gradient(gwr_canvas *c, gw_rect r, gw_color from, gw_color to, uint32_t flags)
{
    STAGED(gwr_fill_gradient(&p_, r, from, to, flags));
    call_cost(c);
    int64_t x = shift(r.x, c->origin_x), y = shift(r.y, c->origin_y);
    int64_t x0 = max64(x, c->clip_x0), x1 = min64(x + r.w, c->clip_x1);
    int64_t y0 = max64(y, c->clip_y0), y1 = min64(y + r.h, c->clip_y1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    touch(c, x0, y0, x1, y1);
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0), c->costs->grad_k * pixel_weight(c) + c->costs->grad_a);
    int32_t a[3], b[3];
    expand(c, from, a);
    expand(c, to, b);
    int horizontal = (flags & GW_GRADIENT_HORIZONTAL) != 0, dither = (flags & GW_GRADIENT_DITHER) != 0 && !WIDE(c);
    int64_t n = horizontal ? r.w : r.h; /* 渐变的总长：按整个矩形算，不按裁剪后的 */
    /* 外层沿渐变的方向走，颜色每条线（竖直渐变的一行、水平渐变的一列）只算一次；内层沿另一个方向。 */
    int64_t o0 = horizontal ? x0 : y0, o1 = horizontal ? x1 : y1, q0 = horizontal ? y0 : x0, q1 = horizontal ? y1 : x1;
    for (int64_t o = o0; o < o1; o++) {
        int64_t i = o - (horizontal ? x : y);
        int32_t v[3];
        for (int k = 0; k < 3; k++) {
            /* a + (b − a)·i / (n − 1)，四舍五入（向负无穷取整的除法，两个方向的结果对称） */
            v[k] = n <= 1 ? a[k] : a[k] + (int32_t)floor_div(2 * (int64_t)(b[k] - a[k]) * i + (n - 1), 2 * (n - 1));
        }
        uint32_t col[4];
        if (WIDE(c)) {
            uint32_t color = (uint32_t)v[0] << 16 | (uint32_t)v[1] << 8 | (uint32_t)v[2];
            if (!horizontal) {
                row_fill(c, o * c->width + x0, x1 - x0, color);
                continue;
            }
            col[0] = col[1] = col[2] = col[3] = color;
        } else {
            /* 沿这条线第 q 个像素的阈值：竖直渐变是 bayer4[o & 3][q & 3]，水平渐变是 bayer4[q & 3][o & 3] */
            for (int k = 0; k < 4; k++) {
                col[k] = dither565(v, !dither ? 0u : horizontal ? bayer4[k][o & 3] : bayer4[o & 3][k]);
            }
        }
        gradient_line(c, horizontal, o, q0, q1, col);
    }
}

/* ---- 瓦片层 ---- */

/* 一行一行地画：目标的第 py 行对着地图的像素行 my，横向从 mx0 起；每一段落在同一块瓦片里的像素一起处理。 */
void gwr_draw_tile_layer(gwr_canvas *c, const gwr_image *tiles, const gw_tile_layer *l)
{
    STAGED(gwr_draw_tile_layer(&p_, tiles, l));
    call_cost(c);
    if (tiles == NULL || l == NULL || l->size < sizeof(gw_tile_layer) || l->map == NULL || l->map_w == 0 || l->map_h == 0 ||
        tiles->first_char == 0) {
        return;
    }
    int64_t dx = 0, dy = 0, dw = c->width, dh = c->height;
    if (l->dest.w != 0 && l->dest.h != 0) {
        dx = shift(l->dest.x, c->origin_x);
        dy = shift(l->dest.y, c->origin_y);
        dw = l->dest.w;
        dh = l->dest.h;
    }
    int64_t x0 = max64(dx, c->clip_x0), x1 = min64(dx + dw, c->clip_x1);
    int64_t y0 = max64(dy, c->clip_y0), y1 = min64(dy + dh, c->clip_y1);
    if (x0 >= x1 || y0 >= y1 || dw <= 0 || dh <= 0) {
        return;
    }
    touch(c, x0, y0, x1, y1);
    /* 绘制量：落在地图里的每一行 tile_row，非空瓦片的每段 tile_run 加它的像素，空格子的每段 tile_empty（见 gw_render.h） */
    uint32_t weight = c->costs->tile_k * pixel_weight(c) + c->costs->tile_a;
    int64_t tw = tiles->width, th = tiles->height, mw = (int64_t)l->map_w * tw, mh = (int64_t)l->map_h * th;
    int wrap = (l->flags & GW_TILES_WRAP) != 0;
    uint32_t limit;
    const void *pal = image_palette(c, tiles, &limit);
    int fast = !WIDE(c) && c->blend == GW_BLEND_NONE && mw <= INT32_MAX && limit != 0;
    for (int64_t py = y0; py < y1; py++) {
        int64_t my = (int64_t)l->scroll_y + (py - dy);
        if (wrap) {
            my -= floor_div(my, mh) * mh;
        } else if (my < 0 || my >= mh) {
            continue;
        }
        charge(c, c->costs->tile_row, 1);
        int64_t ty = udiv(my, th), ry = my - ty * th;
        int64_t m = (int64_t)l->scroll_x + (x0 - dx) + (l->line_scroll != NULL ? l->line_scroll[py - dy] : 0);
        int64_t dst = py * c->width;
        if (wrap) {
            m -= floor_div(m, mw) * mw;
        }
        /* m 是这一段起点在地图上的横坐标，tx、rx 是它所在的瓦片和瓦片里的列：每行只除一次，之后按段累加 */
        int64_t tx = 0, rx = 0;
        if (m >= 0 && m < mw) {
            tx = udiv(m, tw);
            rx = m - tx * tw;
        }
        if (fast) {
            /* 经典档、不混合（G&W 上最常见）：整行的段在一个循环里画，坐标用 32 位，不再每段调用 row_index、每段记一次
             * 绘制量（G&W 上每段原来约 140 个周期的固定开销大半花在这些上）。结果和下面的通用写法相同。 */
            const uint16_t *mrow = l->map + (uint32_t)ty * l->map_w;
            uint16_t *row_dst = (uint16_t *)c->pixels + dst;
            int32_t p = (int32_t)x0, pe = (int32_t)x1, mm = (int32_t)m, mwi = (int32_t)mw, twi = (int32_t)tw;
            int32_t r = (int32_t)rx, t = (int32_t)tx, ryi = (int32_t)ry, thi = (int32_t)th;
            uint32_t frame = (uint32_t)(tw * th), pixels = 0, runs = 0, empties = 0;
            while (p < pe) {
                if (mm < 0) {
                    int32_t skip = -mm < pe - p ? -mm : pe - p;
                    p += skip;
                    mm += skip;
                    t = r = 0;
                    continue;
                }
                if (mm >= mwi) {
                    break;
                }
                int32_t run = twi - r < pe - p ? twi - r : pe - p;
                uint32_t cell = mrow[t], index = cell & GW_TILE_INDEX;
                if (index != 0 && index - 1u < tiles->frames) {
                    pixels += (uint32_t)run;
                    runs++;
                    int32_t sy = (cell & GW_TILE_FLIP_Y) ? thi - 1 - ryi : ryi;
                    const uint8_t *tile = tiles->pixels + (index - 1u) * frame + (uint32_t)(sy * twi);
                    int flip = (cell & GW_TILE_FLIP_X) != 0;
                    const uint8_t *src = tile + (flip ? twi - 1 - r : r);
                    int32_t step = flip ? -1 : 1;
                    int64_t n = run;
                    uint16_t *d = row_dst + p;
                    const int tinted = 0;
                    const uint32_t tint = 0u, a = 0u;
                    (void)a;
                    INDEX_RUN(uint16_t, 0, GW_BLEND_NONE)
                } else {
                    empties++;
                }
                p += run;
                mm += run;
                r += run;
                if (r == twi) {
                    r = 0;
                    t++;
                }
                if (wrap && mm >= mwi) {
                    mm -= mwi;
                    t = 0;
                }
            }
            uint64_t fixed = (uint64_t)runs * c->costs->tile_run + (uint64_t)empties * c->costs->tile_empty;
            charge(c, (uint64_t)pixels * weight + fixed, 1);
            continue;
        }
        for (int64_t px = x0; px < x1;) {
            /* 这一段：到瓦片的右边、目标的右边或地图的边为止 */
            int64_t run;
            if (m < 0) {
                run = min64(-m, x1 - px); /* 地图左边之外：空 */
                px += run;
                m += run;
                tx = rx = 0;
                continue;
            }
            if (m >= mw) {
                break; /* 地图右边之外：这一行后面都是空的 */
            }
            run = min64(tw - rx, x1 - px);
            uint32_t cell = l->map[ty * l->map_w + tx];
            uint32_t index = cell & GW_TILE_INDEX;
            if (index != 0 && index - 1u < tiles->frames) {
                charge(c, (uint64_t)run * weight + c->costs->tile_run, 1);
                int64_t sy = (cell & GW_TILE_FLIP_Y) ? th - 1 - ry : ry;
                const uint8_t *row = tiles->pixels + (index - 1u) * (uint32_t)(tw * th) + sy * tw;
                int flip = (cell & GW_TILE_FLIP_X) != 0;
                row_index(c, dst + px, row + (flip ? tw - 1 - rx : rx), flip ? -1 : 1, run, pal, limit, 0, 0u);
            } else {
                charge(c, c->costs->tile_empty, 1);
            }
            px += run;
            m += run;
            rx += run;
            if (rx == tw) { /* 到了瓦片的右边（地图宽是瓦片宽的整数倍，卷回时也正好在瓦片边上） */
                rx = 0;
                tx++;
            }
            if (wrap && m >= mw) {
                m -= mw;
                tx = 0;
            }
        }
    }
}

/* ---- 点阵字体（UTF-8、变宽）和大号系统字体 ---- */

uint32_t gwr_utf8_next(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = p[0], need, min;
    if (c < 0x80u) {
        *s += 1;
        return c;
    }
    if ((c & 0xE0u) == 0xC0u) {
        need = 1, min = 0x80u, c &= 0x1Fu;
    } else if ((c & 0xF0u) == 0xE0u) {
        need = 2, min = 0x800u, c &= 0x0Fu;
    } else if ((c & 0xF8u) == 0xF0u) {
        need = 3, min = 0x10000u, c &= 0x07u;
    } else {
        *s += 1;
        return 0xFFFDu;
    }
    for (uint32_t i = 1; i <= need; i++) {
        if ((p[i] & 0xC0u) != 0x80u) {
            *s += 1;
            return 0xFFFDu;
        }
        c = c << 6 | (p[i] & 0x3Fu);
    }
    if (c < min || c > 0x10FFFFu || (c >= 0xD800u && c <= 0xDFFFu)) {
        *s += 1;
        return 0xFFFDu;
    }
    *s += 1 + need;
    return c;
}

static const gwa_font_glyph *font_table(const gwr_font *f)
{
    return (const gwa_font_glyph *)(const void *)(f->data + sizeof(gwa_font));
}

GWR_COLD int gwr_font_parse(gwr_font *f, const void *data, uint32_t len)
{
    gwa_font h;
    if (data == NULL || len < sizeof(h) || ((uintptr_t)data & 3u) != 0) {
        return -1;
    }
    memcpy(&h, data, sizeof(h));
    uint64_t bitmaps = sizeof(h) + (uint64_t)h.glyphs * sizeof(gwa_font_glyph);
    if (h.magic != GWA_FONT_MAGIC || h.height == 0 || h.missing == 0 || bitmaps > len) {
        return -1;
    }
    const gwa_font_glyph *t = (const gwa_font_glyph *)(const void *)((const uint8_t *)data + sizeof(h));
    for (uint32_t i = 0; i < h.glyphs; i++) {
        uint64_t end = bitmaps + t[i].offset + (uint64_t)h.height * ((t[i].width + 7u) / 8u);
        if ((i > 0 && t[i].code <= t[i - 1].code) || end > len) {
            return -1;
        }
    }
    f->data = (const uint8_t *)data;
    f->height = h.height;
    f->glyphs = h.glyphs;
    f->missing = h.missing;
    return 0;
}

/* 按码位二分查找；没有时返回 NULL。 */
static const gwa_font_glyph *find_glyph(const gwr_font *f, uint32_t code)
{
    const gwa_font_glyph *t = font_table(f);
    uint32_t lo = 0, hi = f->glyphs;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2u;
        if (t[mid].code < code) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < f->glyphs && t[lo].code == code ? &t[lo] : NULL;
}

/* 一个字符往右走多少。 */
static int32_t glyph_advance(const gwr_font *f, uint32_t code)
{
    const gwa_font_glyph *g = find_glyph(f, code);
    return g != NULL ? g->advance : f->missing;
}

void gwr_draw_text_font(gwr_canvas *c, const gwr_font *f, int32_t x0, int32_t y0, const char *text, gw_color color_in)
{
    STAGED(gwr_draw_text_font(&p_, f, x0, y0, text, color_in));
    if (f == NULL || text == NULL) {
        return;
    }
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    const uint8_t *bitmaps = f->data + sizeof(gwa_font) + (uint32_t)f->glyphs * sizeof(gwa_font_glyph);
    int64_t x = shift(x0, c->origin_x), cx = x, cy = shift(y0, c->origin_y);
    int64_t h = f->height;
    while (*text != '\0') {
        uint32_t code = gwr_utf8_next(&text);
        if (code == '\n') {
            cx = x;
            cy += h;
            continue;
        }
        const gwa_font_glyph *g = find_glyph(f, code);
        if (g == NULL) {
            /* 没有的字符：空心框，宽 missing − 1，上下各留一像素 */
            int64_t w = f->missing - 1;
            if (w >= 2 && h >= 4) {
                span(c, cy + 1, cx, cx + w, color);
                span(c, cy + h - 2, cx, cx + w, color);
                for (int64_t yy = cy + 2; yy < cy + h - 2; yy++) {
                    span(c, yy, cx, cx + 1, color);
                    span(c, yy, cx + w - 1, cx + w, color);
                }
            }
            cx += f->missing;
            continue;
        }
        int64_t gx0 = max64(cx, c->clip_x0) - cx, gx1 = min64(cx + g->width, c->clip_x1) - cx;
        int64_t gy0 = max64(cy, c->clip_y0) - cy, gy1 = min64(cy + h, c->clip_y1) - cy;
        if (gx0 < gx1 && gy0 < gy1) {
            charge(c, (uint64_t)(gx1 - gx0) * (uint64_t)(gy1 - gy0), c->costs->font_k * pixel_weight(c) + c->costs->font_a);
            uint32_t stride = (g->width + 7u) / 8u, a = c->blend_weight;
            const uint8_t *bits = bitmaps + g->offset;
            int64_t x = cx, y = cy;
#define BIT(gx, gy) (bits[(uint32_t)(gy) * stride + ((uint32_t)(gx) >> 3)] & (0x80u >> ((uint32_t)(gx) & 7u)))
            DISPATCH(GLYPH_DOTS)
#undef BIT
        }
        cx += g->advance;
    }
}

void gwr_draw_text_large(gwr_canvas *c, int32_t x0, int32_t y0, const char *text, gw_color color_in)
{
    STAGED(gwr_draw_text_large(&p_, x0, y0, text, color_in));
    if (text == NULL) {
        return;
    }
    call_cost(c);
    uint32_t color = gwr_native(c, color_in);
    int64_t x = shift(x0, c->origin_x), cx = x, cy = shift(y0, c->origin_y);
    for (; *text != '\0'; text++) {
        unsigned char ch = (unsigned char)*text;
        if (ch == '\n') {
            cx = x;
            cy += GW_FONT_LARGE_HEIGHT;
            continue;
        }
        if (ch < GW_FONT_FIRST || ch >= GW_FONT_FIRST + GW_FONT_GLYPHS) {
            ch = '?';
        }
        glyph_rows(c, gw_font10x14[ch - GW_FONT_FIRST], 10, 14, cx, cy, color);
        cx += GW_FONT_LARGE_WIDTH;
    }
}

const uint8_t *gwr_font_glyph(const gwr_font *f, uint32_t code, int32_t *width, int32_t *advance)
{
    const gwa_font_glyph *g = find_glyph(f, code);
    if (g == NULL) {
        *width = 0;
        *advance = f->missing;
        return NULL;
    }
    *width = g->width;
    *advance = g->advance;
    return f->data + sizeof(gwa_font) + (uint32_t)f->glyphs * sizeof(gwa_font_glyph) + g->offset;
}

int32_t gwr_text_width_font(const gwr_font *f, const char *text)
{
    int64_t widest = 0, w = 0;
    while (f != NULL && text != NULL && *text != '\0') {
        uint32_t code = gwr_utf8_next(&text);
        if (code == '\n') {
            w = 0;
            continue;
        }
        w += glyph_advance(f, code);
        widest = max64(widest, w);
    }
    return (int32_t)min64(widest, INT32_MAX);
}

/* ==== 高清：按物理像素画（gw_api.h 的“画面模式”） ==== */

GWR_COLD void gwr_set_scale(gwr_canvas *c, uint32_t num, uint32_t den, int32_t lw, int32_t lh, uint32_t *stage)
{
    c->snum = (uint16_t)num;
    c->sden = (uint16_t)den;
    c->lw = lw;
    c->lh = lh;
    if (den < 1u || num < den || num > 6u * den || num > 0xFFFFu || den > 0xFFFFu || (num > den && (!WIDE(c) || stage == NULL)) ||
        lw <= 0 || lh <= 0 || gwr_px(c, lw) != c->width || gwr_px(c, lh) != c->height) {
        num = den = 1;
        c->snum = c->sden = 1;
        c->lw = c->width;
        c->lh = c->height;
    }
    c->scale = (uint8_t)((num + den - 1u) / den);
    c->stage = num > den ? stage : NULL;
    c->lclip_x0 = c->lclip_y0 = 0;
    c->lclip_x1 = c->lw;
    c->lclip_y1 = c->lh;
    c->clip_x0 = c->clip_y0 = 0;
    c->clip_x1 = c->width;
    c->clip_y1 = c->height;
}

/* 按覆盖率 cov（0..256）把 src 画到 dst 上：权重是当前不透明度的权重乘覆盖率；直接覆盖时按覆盖率半透明，
 * 完全覆盖才直接写。 */
static ALWAYS_INLINE uint32_t blend_cov(int wide, uint32_t mode, uint32_t a, uint32_t cov, uint32_t dst, uint32_t src)
{
    if (mode == GW_BLEND_NONE) {
        return cov >= 256u ? src : blend_px(wide, GW_BLEND_ALPHA, wide ? cov : cov >> 3, dst, src);
    }
    return blend_px(wide, mode, (a * cov) >> 8, dst, src);
}

/* 第 i 个物理像素按覆盖率写入原生值 v。 */
static inline void put_cov(gwr_canvas *c, int64_t i, uint32_t cov, uint32_t v)
{
    uint32_t a = c->blend_weight;
    if (WIDE(c)) {
        uint32_t *d = (uint32_t *)c->pixels + i;
        switch (c->blend) {
        case GW_BLEND_ALPHA: *d = blend_cov(1, GW_BLEND_ALPHA, a, cov, *d, v); break;
        case GW_BLEND_ADD: *d = blend_cov(1, GW_BLEND_ADD, a, cov, *d, v); break;
        case GW_BLEND_MULTIPLY: *d = blend_cov(1, GW_BLEND_MULTIPLY, a, cov, *d, v); break;
        default: *d = blend_cov(1, GW_BLEND_NONE, a, cov, *d, v); break;
        }
        return;
    }
    uint16_t *d = (uint16_t *)c->pixels + i;
    switch (c->blend) {
    case GW_BLEND_ALPHA: *d = (uint16_t)blend_cov(0, GW_BLEND_ALPHA, a, cov, *d, v); break;
    case GW_BLEND_ADD: *d = (uint16_t)blend_cov(0, GW_BLEND_ADD, a, cov, *d, v); break;
    case GW_BLEND_MULTIPLY: *d = (uint16_t)blend_cov(0, GW_BLEND_MULTIPLY, a, cov, *d, v); break;
    default: *d = (uint16_t)blend_cov(0, GW_BLEND_NONE, a, cov, *d, v); break;
    }
}

/* floor(√v)，逐位算。 */
static uint32_t isqrt64_bits(uint64_t v)
{
    if (v == 0) {
        return 0;
    }
    /* 从不超过 v 的最高的 4 的幂开始（逐位往下找要白转十几圈） */
    uint64_t res = 0, bit = (uint64_t)1 << ((63 - __builtin_clzll(v)) & ~1);
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

/* floor(√v)，结果和逐位算的完全相同。32 位 ARM（G&W）上 v < 2^50 时用硬件的双精度开方：高低 32 位各用一条指令
 * 转成 double 再合起来，没有误差（直接 (double)v 会调 libgcc 的软件浮点，比开方还慢）；正确舍入的 √v 截断就是
 * floor(√v)，因为结果 k < 2^25，k + 1 − √v ≥ 1/(2k + 2) 大于 k + 1 处的半个 ulp，不会舍入成 k + 1。
 * 原因：形状每个像素都要开方，逐位算要转十几到三十圈 64 位运算，是 G&W 上画形状的大头。aarch64 上一样
 * （64 位整数直接转 double，v < 2^50 时没有误差）。 */
static inline uint32_t isqrt64(uint64_t v)
{
#if defined(__arm__) && defined(__ARM_FP) && (__ARM_FP & 8) && defined(__GNUC__)
    if (v < ((uint64_t)1 << 50)) {
        double x = (double)(uint32_t)(v >> 32) * 4294967296.0 + (double)(uint32_t)v, s;
        __asm__("vsqrt.f64 %P0, %P1" : "=w"(s) : "w"(x));
        return (uint32_t)s;
    }
#elif defined(__aarch64__) && defined(__GNUC__)
    if (v < ((uint64_t)1 << 50)) {
        double s;
        __asm__("fsqrt %d0, %d1" : "=w"(s) : "w"((double)v));
        return (uint32_t)s;
    }
#endif
    return isqrt64_bits(v);
}

/* 曲线（gw_api.h 的 GW_CURVE_*）：t 是 0..256。 */
static inline uint32_t curve(uint32_t kind, uint32_t t)
{
    switch (kind) {
    case GW_CURVE_SMOOTH: return (t * t * (768u - 2u * t)) >> 16;
    case GW_CURVE_EASE_OUT: return 256u - (((256u - t) * (256u - t)) >> 8);
    case GW_CURVE_EASE_IN: return (t * t) >> 8;
    default: return t;
    }
}

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static int64_t abs64(int64_t v) { return v < 0 ? -v : v; }

/* ---- fill_shape ----
 * 坐标换成物理像素的 1/256（F 单位），每个物理像素按中心 (px·256 + 128, py·256 + 128) 算到边界的有符号距离 d（F 单位，
 * 里面为负），再换成覆盖率。 */
typedef struct shape_geom {
    uint32_t kind;
    int64_t ax, ay, bx, by;      /* 矩形：中心和半宽半高；圆：圆心；线段：两端 */
    int64_t r;                   /* 圆角半径、圆的半径、线段的半宽 */
    int64_t ex, ey, len2, len;   /* 线段：方向、长度的平方、长度 */
    int64_t vx[3], vy[3], nx[3], ny[3]; /* 三角形：顶点和三条边朝外的单位法向（16.16） */
} shape_geom;

/* dx² + dy²。坐标是物理像素的 1/256，画布和形状的位置都远小于 2^23 个像素，差放得进 32 位；32 位乘出 64 位的积
 * 在 32 位 CPU 上是一条指令，64 位乘 64 位要好几条。 */
static inline uint64_t sq32(int32_t dx, int32_t dy)
{
    return (uint64_t)((int64_t)dx * dx) + (uint64_t)((int64_t)dy * dy);
}

static int64_t shape_dist(const shape_geom *g, int64_t X, int64_t Y)
{
    switch (g->kind) {
    case GW_SHAPE_RECT: {
        int64_t qx = abs64(X - g->ax) - (g->bx - g->r), qy = abs64(Y - g->ay) - (g->by - g->r);
        int64_t out = qx > 0 && qy > 0 ? (int64_t)isqrt64((uint64_t)(qx * qx + qy * qy)) : max64(max64(qx, qy), 0);
        return out + min64(max64(qx, qy), 0) - g->r;
    }
    case GW_SHAPE_CIRCLE: {
        int32_t dx = (int32_t)(X - g->ax), dy = (int32_t)(Y - g->ay); /* 差不超过 2^31（见 sq32） */
        return (int64_t)isqrt64(sq32(dx, dy)) - g->r;
    }
    case GW_SHAPE_LINE: {
        int64_t px = X - g->ax, py = Y - g->ay, t = px * g->ex + py * g->ey, d;
        if (g->len == 0 || t <= 0) {
            d = isqrt64((uint64_t)(px * px + py * py));
        } else if (t >= g->len2) {
            int64_t qx = X - g->bx, qy = Y - g->by;
            d = isqrt64((uint64_t)(qx * qx + qy * qy));
        } else {
            d = abs64(px * g->ey - py * g->ex) / g->len;
        }
        return d - g->r;
    }
    default: {
        int64_t d = INT64_MIN;
        for (int i = 0; i < 3; i++) {
            d = max64(d, ((X - g->vx[i]) * g->nx[i] + (Y - g->vy[i]) * g->ny[i]) >> 16);
        }
        return d;
    }
    }
}

/* 填充的参数（物理像素的 1/256，见上） */
typedef struct shape_fill {
    int64_t stroke, feather, inv_feather;
    uint32_t edge_curve, paint, paint_curve;
    int32_t col[2][3], dcol[3]; /* dcol：col[1] − col[0] */
    uint32_t op0, op1;
    int64_t gx0, gy0, gdx, gdy, glen2, ginv, gr;
    int wide;
    uint32_t solid;
    uint64_t out2; /* 圆：距离的平方不小于它的像素覆盖率是 0 */
} shape_fill;

/* 像素中心 (X, Y) 的覆盖率（0..256，还没乘透明度）。 */
static inline uint32_t shape_cov(const shape_geom *g, const shape_fill *f, int64_t X, int64_t Y)
{
    if (g->kind == GW_SHAPE_CIRCLE && f->stroke == 0) {
        /* 圆外的像素不用开方：柔边时 d ≥ 0、抗锯齿时 d ≥ 128 的覆盖率都是 0，即距离的平方不小于 out2 */
        int32_t dx = (int32_t)(X - g->ax), dy = (int32_t)(Y - g->ay);
        if (sq32(dx, dy) >= f->out2) {
            return 0;
        }
    }
    int64_t d = shape_dist(g, X, Y);
    if (f->stroke > 0) {
        d = max64(d, -d - f->stroke);
    }
    if (f->feather == 0) {
        return (uint32_t)clamp64(128 - d, 0, 256);
    }
    return curve(f->edge_curve, (uint32_t)clamp64((-d * f->inv_feather) >> 16, 0, 256));
}

/* 像素 (px, py) 的颜色（原生值）和不透明度（0..255）。px、py 在画布里（裁剪过），放得进 32 位，
 * 32 位 CPU 上能省的 64 位运算都省掉（逐像素调用，是画渐变形状的大头）。 */
static ALWAYS_INLINE uint32_t shape_color_in(const shape_fill *f, int32_t px, int32_t py, uint32_t *op)
{
    if (f->paint != GW_PAINT_LINEAR && f->paint != GW_PAINT_RADIAL) {
        *op = f->op0;
        return f->solid;
    }
    int32_t X = px * 256 + 128, Y = py * 256 + 128;
    uint32_t u;
    if (f->paint == GW_PAINT_LINEAR) {
        int64_t dot = ((int64_t)X - f->gx0) * f->gdx + ((int64_t)Y - f->gy0) * f->gdy;
        u = f->glen2 == 0 || dot >= f->glen2 ? 256u : dot <= 0 ? 0u : (uint32_t)((dot * f->ginv) >> 32);
    } else {
        int32_t dx = (int32_t)(X - f->gx0), dy = (int32_t)(Y - f->gy0);
        u = f->gr == 0 ? 256u : (uint32_t)min64(((int64_t)isqrt64(sq32(dx, dy)) * f->ginv) >> 16, 256);
    }
    int32_t w = (int32_t)curve(f->paint_curve, u);
    *op = f->op0 == f->op1 ? f->op0 : f->op0 + (uint32_t)(((int32_t)f->op1 - (int32_t)f->op0) * w / 256);
    uint32_t t = bayer4[py & 3][px & 3];
    /* 16 位精度插值，加上抖动的阈值再取高 8 位：没有色带 */
    int32_t ch[3];
    for (int k = 0; k < 3; k++) {
        int32_t v16 = f->col[0][k] * 256 + f->dcol[k] * w;
        ch[k] = f->wide ? (v16 + (int32_t)(t * 16u + 8u)) >> 8 : v16 >> 8;
        ch[k] = ch[k] > 255 ? 255 : ch[k] < 0 ? 0 : ch[k];
    }
    return f->wide ? (uint32_t)ch[0] << 16 | (uint32_t)ch[1] << 8 | (uint32_t)ch[2] : dither565(ch, t);
}

static uint32_t shape_color(const shape_fill *f, int32_t px, int32_t py, uint32_t *op)
{
    return shape_color_in(f, px, py, op);
}

/* 按覆盖率 cov（还没乘透明度）画一个像素。 */
static inline void shape_px(gwr_canvas *c, const shape_fill *f, uint32_t cov, int64_t px, int64_t py)
{
    if (cov == 0) {
        return;
    }
    uint32_t op, v = shape_color(f, (int32_t)px, (int32_t)py, &op);
    cov = (cov * (op + (op >> 7))) >> 8;
    if (cov != 0) {
        put_cov(c, py * c->width + px, cov, v);
    }
}

/* 第 py 行 [x0, x1) 全覆盖。单色不透明的整段按混合方式写（和覆盖率 256 的 put_cov 相同）；竖直方向的线性渐变
 * 每行的颜色只随抖动的 4 列变，先算好 4 个再整段写；其余逐像素算颜色。 */
static void shape_full(gwr_canvas *c, const shape_fill *f, int64_t x0, int64_t x1, int64_t py)
{
    int64_t i = py * c->width + x0, n = x1 - x0;
    uint32_t a = c->blend_weight;
    if (f->paint == GW_PAINT_SOLID || (f->paint == GW_PAINT_LINEAR && f->gdx == 0)) {
        uint32_t v[4], cv[4];
        for (int k = 0; k < 4; k++) {
            if (k > 0 && f->paint == GW_PAINT_SOLID) { /* 单色的 4 个都一样 */
                v[k] = v[0];
                cv[k] = cv[0];
                continue;
            }
            uint32_t op;
            v[k] = shape_color(f, (int32_t)(x0 + k), (int32_t)py, &op);
            cv[k] = (256u * (op + (op >> 7))) >> 8;
        }
        if (f->paint == GW_PAINT_SOLID && cv[0] == 256u) {
            row_fill(c, i, n, v[0]);
            return;
        }
        int64_t done = 0;
#ifdef GWR_NEON
        if (f->wide) {
            done = neon_run4((uint32_t *)c->pixels + i, n, v, cv, c->blend, a);
        }
#endif
#define SHAPE_RUN(T, W, M)                                                                                             \
    {                                                                                                                  \
        T *d = (T *)c->pixels + i;                                                                                     \
        for (int64_t k = done; k < n; k++) {                                                                              \
            uint32_t cc = cv[k & 3];                                                                                   \
            if (cc != 0) {                                                                                             \
                d[k] = (T)blend_cov(W, M, a, cc, d[k], v[k & 3]);                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }
        DISPATCH(SHAPE_RUN)
#undef SHAPE_RUN
        return;
    }
    /* 逐像素的渐变：不透明、不混合时（最常见）直接写，和覆盖率 256 的 put_cov 相同 */
    int direct = c->blend == GW_BLEND_NONE;
    for (int32_t px = (int32_t)x0; px < (int32_t)x1; px++, i++) {
        uint32_t op, v = shape_color_in(f, px, (int32_t)py, &op); /* 内联：每个像素都调，省掉调用和重读参数 */
        if (op == 255u && direct) {
            if (f->wide) {
                ((uint32_t *)c->pixels)[i] = v;
            } else {
                ((uint16_t *)c->pixels)[i] = (uint16_t)v;
            }
        } else if (op != 0u) {
            put_cov(c, i, op + (op >> 7), v);
        }
    }
}

#ifdef GWR_NEON
/* 矩形和圆一行里连续 4 个像素的覆盖率（shape_cov）：dx 是像素中心到形状中心的横向距离，qy 圆是纵向距离的平方，
 * 矩形是 |Y − ay| − (by − r)；hx 是矩形的 bx − r。 */
static ALWAYS_INLINE uint32x4_t neon_shape_cov(const shape_geom *g, const shape_fill *f, int circle, int32x4_t dx, int32_t qy, int32_t hx)
{
    int32x4_t d, r = vdupq_n_s32((int32_t)g->r), zero = vdupq_n_s32(0);
    if (circle) {
        uint32x4_t x = vreinterpretq_u32_s32(dx);
        d = vreinterpretq_s32_u32(neon_isqrt(vmlaq_u32(vdupq_n_u32((uint32_t)qy), x, x)));
    } else {
        int32x4_t qx = vsubq_s32(vabsq_s32(dx), vdupq_n_s32(hx));
        if (qy > 0) { /* qx ≤ 0 的像素距离就是 qy = √(0 + qy²) */
            uint32x4_t x = vreinterpretq_u32_s32(vmaxq_s32(qx, zero));
            d = vreinterpretq_s32_u32(neon_isqrt(vmlaq_u32(vdupq_n_u32((uint32_t)qy * (uint32_t)qy), x, x)));
        } else {
            d = vmaxq_s32(qx, vdupq_n_s32(qy));
        }
    }
    d = vsubq_s32(d, r);
    if (f->stroke > 0) {
        d = vmaxq_s32(d, vsubq_s32(vnegq_s32(d), vdupq_n_s32((int32_t)f->stroke)));
    }
    uint32x4_t one = vdupq_n_u32(256);
    if (f->feather == 0) {
        return vminq_u32(vreinterpretq_u32_s32(vmaxq_s32(vsubq_s32(vdupq_n_s32(128), d), zero)), one);
    }
    uint32x4_t in = vreinterpretq_u32_s32(vmaxq_s32(vnegq_s32(d), zero));
    uint32x2_t inv = vdup_n_u32((uint32_t)f->inv_feather);
    uint32x4_t t = vcombine_u32(vshrn_n_u64(vmull_u32(vget_low_u32(in), inv), 16), vshrn_n_u64(vmull_u32(vget_high_u32(in), inv), 16));
    t = vminq_u32(t, one);
    switch (f->edge_curve) { /* curve() */
    case GW_CURVE_SMOOTH: return vshrq_n_u32(vmulq_u32(vmulq_u32(t, t), vsubq_u32(vdupq_n_u32(768), vaddq_u32(t, t))), 16);
    case GW_CURVE_EASE_OUT: t = vsubq_u32(one, t); return vsubq_u32(one, vshrq_n_u32(vmulq_u32(t, t), 8));
    case GW_CURVE_EASE_IN: return vshrq_n_u32(vmulq_u32(t, t), 8);
    default: return t;
    }
}

/* 矩形和圆：每行 4 个像素一组算覆盖率、混合。没有边框时和标量的做法一样，从两头往里，碰到全覆盖的就停，中间整段画
 * （这两种形状的覆盖率越往中间越大，中间一定全覆盖）。结果和逐像素调用 shape_px 相同。 */
static ALWAYS_INLINE void neon_shape_rows(gwr_canvas *c, const shape_geom *g, const shape_fill *f, int64_t px0, int64_t px1, int64_t py0,
                                          int64_t py1, int circle, uint32_t mode)
{
    int convex = f->stroke == 0, flat = f->paint != GW_PAINT_RADIAL && (f->paint != GW_PAINT_LINEAR || f->gdx == 0);
    uint32_t a = c->blend_weight;
    static const int32_t steps[4] = {0, 256, 512, 768};
    for (int64_t py = py0; py < py1; py++) {
        int64_t rx0 = px0, rx1 = px1;
        int32_t dy = (int32_t)(py * 256 + 128 - g->ay), qy, hx = 0;
        if (circle) {
            qy = (int32_t)((uint32_t)dy * (uint32_t)dy);
            if (convex) { /* 和标量的一样，只看这一行里覆盖率不为 0 的那一段 */
                if ((uint32_t)qy >= f->out2) {
                    continue;
                }
                int64_t s = isqrt64(f->out2 - (uint32_t)qy);
                rx0 = max64(px0, (g->ax - s - 128) >> 8);
                rx1 = min64(px1, ((g->ax + s - 128) >> 8) + 1);
            }
        } else {
            qy = (dy < 0 ? -dy : dy) - (int32_t)(g->by - g->r);
            hx = (int32_t)(g->bx - g->r);
        }
        int64_t n = rx1 - rx0, groups = (n + 3) / 4;
        if (n <= 0) {
            continue;
        }
        uint32_t v[4], op[4];
        for (int k = 0; k < 4 && flat; k++) { /* 单色或者竖直的渐变：一行的颜色 4 个一循环 */
            if (k > 0 && f->paint != GW_PAINT_LINEAR) {
                v[k] = v[0];
                op[k] = op[0];
                continue;
            }
            v[k] = shape_color(f, (int32_t)rx0 + k, (int32_t)py, &op[k]);
            op[k] += op[k] >> 7;
        }
        uint32x4_t vv = vdupq_n_u32(0), vo = vv;
        if (flat) {
            vv = vld1q_u32(v);
            vo = vld1q_u32(op);
        }
        int32x4_t x0 = vaddq_s32(vdupq_n_s32((int32_t)(rx0 * 256 + 128 - g->ax)), vld1q_s32(steps));
        uint32_t *row = (uint32_t *)c->pixels + py * c->width + rx0;
        int64_t lo = groups, hi = groups;
        for (int64_t i = 0, end = 0, from_right = 0; from_right ? i >= end : i < groups; i += from_right ? -1 : 1) {
            uint32x4_t cov = neon_shape_cov(g, f, circle, vaddq_s32(x0, vdupq_n_s32((int32_t)i * 1024)), qy, hx);
            uint64_t m = vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(cov)), 0);
            int left = (m & 0xFFFFu) == 256u, right = m >> 48 == 256u, stop = convex && (from_right ? left : right && i + 1 < groups);
            if (stop) {
                int64_t in = left && right ? i : from_right ? i - 1 : i + 1; /* 整组全覆盖时算进中间那段 */
                if (from_right) {
                    hi = in + 1;
                } else {
                    lo = in;
                }
            }
            if (m != 0 && !(stop && left && right)) {
                uint32x4_t col = vv, ops = vo;
                if (!flat) {
                    for (int k = 0; k < 4; k++) {
                        v[k] = op[k] = 0;
                        if ((m >> (16 * k) & 0xFFFFu) != 0) {
                            v[k] = shape_color_in(f, (int32_t)(rx0 + i * 4) + k, (int32_t)py, &op[k]);
                            op[k] += op[k] >> 7;
                        }
                    }
                    col = vld1q_u32(v);
                    ops = vld1q_u32(op);
                }
                cov = vshrq_n_u32(vmulq_u32(cov, ops), 8);
                uint32_t *d = row + i * 4;
                if (i * 4 + 4 <= n) {
                    vst1q_u32(d, neon_cover(mode, a, cov, vld1q_u32(d), col));
                } else { /* 行尾不足 4 个的：在旁边算好，只写回要画的 */
                    uint32_t t[4] = {0, 0, 0, 0};
                    size_t rest = (size_t)(n - i * 4) * 4u;
                    memcpy(t, d, rest);
                    vst1q_u32(t, neon_cover(mode, a, cov, vld1q_u32(t), col));
                    memcpy(d, t, rest);
                }
            }
            if (stop) {
                if (from_right) {
                    break;
                }
                from_right = 1; /* 换到另一头；一直没碰到全覆盖的话中间就没有剩下的 */
                end = hi = lo;
                i = groups;
            }
        }
        if (lo < hi) {
            shape_full(c, f, rx0 + lo * 4, rx0 + min64(hi * 4, n), py);
        }
    }
}

/* 能用 NEON 画时画完返回 1。距离的平方要放得进 32 位，所以圆角、圆的半径不能太大，形状也不能离画布太远。 */
static int neon_shape(gwr_canvas *c, const shape_geom *g, const shape_fill *f, int64_t px0, int64_t px1, int64_t py0, int64_t py1)
{
    const int64_t far = 1 << 26;
    int circle = g->kind == GW_SHAPE_CIRCLE;
    if (!f->wide || (!circle && g->kind != GW_SHAPE_RECT) || g->r > (circle && f->stroke == 0 ? 60000 : 44000) || f->stroke > far ||
        abs64(g->ax) > far || abs64(g->ay) > far || (!circle && (g->bx > far || g->by > far))) {
        return 0;
    }
#define CALL(M) (circle ? neon_shape_rows(c, g, f, px0, px1, py0, py1, 1, M) : neon_shape_rows(c, g, f, px0, px1, py0, py1, 0, M))
    switch (c->blend) {
    case GW_BLEND_ALPHA: CALL(GW_BLEND_ALPHA); break;
    case GW_BLEND_ADD: CALL(GW_BLEND_ADD); break;
    case GW_BLEND_MULTIPLY: CALL(GW_BLEND_MULTIPLY); break;
    default: CALL(GW_BLEND_NONE); break;
    }
#undef CALL
    return 1;
}
#endif

void gwr_fill_shape(gwr_canvas *c, const gw_shape *sh)
{
    call_cost(c);
    if (sh == NULL || sh->size < sizeof(gw_shape) || sh->kind > GW_SHAPE_TRIANGLE) {
        return;
    }
    int64_t sn = c->snum, sd = c->sden, ox = (int64_t)c->origin_x * 65536, oy = (int64_t)c->origin_y * 65536;
    /* 倍数是整数时（sd == 1）不做 64 位除法：32 位 CPU 上要调库函数 */
#define PX(v) ((sd == 1 ? ((int64_t)(v) + ox) * sn : floor_div(((int64_t)(v) + ox) * sn, sd)) >> 8)
#define PY(v) ((sd == 1 ? ((int64_t)(v) + oy) * sn : floor_div(((int64_t)(v) + oy) * sn, sd)) >> 8)
#define LEN(v) ((sd == 1 ? (int64_t)((v) < 0 ? 0 : (v)) * sn : (int64_t)((v) < 0 ? 0 : (v)) * sn / sd) >> 8)
    shape_geom g;
    memset(&g, 0, sizeof(g));
    g.kind = sh->kind;
    g.r = LEN(sh->radius);
    int64_t minx, maxx, miny, maxy;
    if (sh->kind == GW_SHAPE_RECT) {
        int64_t x0 = PX(sh->x0), x1 = PX(sh->x1), y0 = PY(sh->y0), y1 = PY(sh->y1);
        minx = min64(x0, x1);
        maxx = max64(x0, x1);
        miny = min64(y0, y1);
        maxy = max64(y0, y1);
        g.ax = (minx + maxx) / 2;
        g.ay = (miny + maxy) / 2;
        g.bx = (maxx - minx) / 2;
        g.by = (maxy - miny) / 2;
        g.r = min64(g.r, min64(g.bx, g.by));
    } else if (sh->kind == GW_SHAPE_CIRCLE) {
        g.ax = PX(sh->x0);
        g.ay = PY(sh->y0);
        minx = g.ax - g.r;
        maxx = g.ax + g.r;
        miny = g.ay - g.r;
        maxy = g.ay + g.r;
    } else if (sh->kind == GW_SHAPE_LINE) {
        g.ax = PX(sh->x0);
        g.ay = PY(sh->y0);
        g.bx = PX(sh->x1);
        g.by = PY(sh->y1);
        g.ex = g.bx - g.ax;
        g.ey = g.by - g.ay;
        g.len2 = g.ex * g.ex + g.ey * g.ey;
        g.len = isqrt64((uint64_t)g.len2);
        minx = min64(g.ax, g.bx) - g.r;
        maxx = max64(g.ax, g.bx) + g.r;
        miny = min64(g.ay, g.by) - g.r;
        maxy = max64(g.ay, g.by) + g.r;
    } else {
        int64_t x[3] = {PX(sh->x0), PX(sh->x1), PX(sh->x2)}, y[3] = {PY(sh->y0), PY(sh->y1), PY(sh->y2)};
        int64_t area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (area == 0) {
            return;
        }
        if (area < 0) { /* 统一成 y 向下时面积为正，里面在每条边的右手边 */
            int64_t t = x[1];
            x[1] = x[2];
            x[2] = t;
            t = y[1];
            y[1] = y[2];
            y[2] = t;
        }
        minx = min64(x[0], min64(x[1], x[2]));
        maxx = max64(x[0], max64(x[1], x[2]));
        miny = min64(y[0], min64(y[1], y[2]));
        maxy = max64(y[0], max64(y[1], y[2]));
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            int64_t dx = x[j] - x[i], dy = y[j] - y[i], len = isqrt64((uint64_t)(dx * dx + dy * dy));
            g.vx[i] = x[i];
            g.vy[i] = y[i];
            g.nx[i] = len != 0 ? dy * 65536 / len : 0;  /* 朝外：(dy, −dx) */
            g.ny[i] = len != 0 ? -dx * 65536 / len : 0;
        }
    }
    int64_t feather = LEN(sh->feather), stroke = LEN(sh->stroke);
    if (feather > 0 && feather < 256) {
        feather = 256; /* 柔边至少一个物理像素宽，否则比抗锯齿还硬 */
    }
    shape_fill f;
    memset(&f, 0, sizeof(f));
    f.stroke = stroke;
    f.feather = feather;
    f.inv_feather = feather > 0 ? ((int64_t)256 << 16) / feather : 0;
    f.edge_curve = sh->edge_curve;
    f.paint = sh->paint;
    f.paint_curve = sh->paint_curve;
    expand(c, sh->color0, f.col[0]);
    expand(c, sh->color1, f.col[1]);
    for (int k = 0; k < 3; k++) {
        f.dcol[k] = f.col[1][k] - f.col[0][k];
    }
    f.op0 = 255u - sh->fade0;
    f.op1 = 255u - sh->fade1;
    f.gx0 = PX(sh->gx0);
    f.gy0 = PY(sh->gy0);
    if (sh->paint == GW_PAINT_LINEAR) {
        f.gdx = PX(sh->gx1) - f.gx0;
        f.gdy = PY(sh->gy1) - f.gy0;
        f.glen2 = f.gdx * f.gdx + f.gdy * f.gdy;
        f.ginv = f.glen2 != 0 ? ((int64_t)256 << 32) / f.glen2 : 0;
    } else if (sh->paint == GW_PAINT_RADIAL) {
        f.gr = LEN(sh->gx1);
        f.ginv = f.gr != 0 ? ((int64_t)256 << 16) / f.gr : 0;
    }
    f.wide = WIDE(c);
    f.solid = gwr_native(c, sh->color0);
    {
        uint64_t o = (uint64_t)(g.r + (feather == 0 ? 128 : 0));
        f.out2 = o * o;
    }
#undef PX
#undef PY
#undef LEN
    /* 外接矩形放宽一个像素（抗锯齿的那半个像素），和裁剪区求交 */
    int64_t px0 = max64(floor_div(minx, 256) - 1, c->clip_x0), px1 = min64(floor_div(maxx, 256) + 2, c->clip_x1);
    int64_t py0 = max64(floor_div(miny, 256) - 1, c->clip_y0), py1 = min64(floor_div(maxy, 256) + 2, c->clip_y1);
    if (px0 >= px1 || py0 >= py1) {
        return;
    }
    {
        const gwr_costs *k = c->costs;
        uint32_t eg = sh->paint != GW_PAINT_SOLID ? k->shape_grad : 0u, ef = feather > 0 ? k->shape_feather : 0u;
        uint32_t es = stroke > 0 ? k->shape_stroke : 0u;
        uint32_t extra = k->shape_sum ? eg + ef + es : (eg > ef ? (eg > es ? eg : es) : (ef > es ? ef : es));
        charge(c, (uint64_t)(px1 - px0) * (uint64_t)(py1 - py0), k->shape_px + extra + (pixel_weight(c) - 1u) * k->shape_blend);
        charge(c, (uint64_t)((px1 - px0) + (py1 - py0)), sh->kind == GW_SHAPE_LINE ? k->shape_line_edge : k->shape_edge);
    }
#ifdef GWR_NEON
    if (neon_shape(c, &g, &f, px0, px1, py0, py1)) {
        return;
    }
#endif
    /* 凸的形状（没有边框）每行里全覆盖的像素连成一段：从两头往里逐像素算，碰到全覆盖就停，中间那段不用再算距离。 */
    int convex = stroke == 0;
    for (int64_t py = py0; py < py1; py++) {
        int64_t Y = py * 256 + 128, fx0 = px1, fx1, rx0 = px0, rx1 = px1;
        if (g.kind == GW_SHAPE_CIRCLE && convex) {
            /* 圆：覆盖率不为 0 的像素满足 dx² < out2 − dy²，即 |dx| ≤ ⌊√(out2 − dy²)⌋；这一行只看这一段，外面的不用逐个算 */
            int32_t dy = (int32_t)(Y - g.ay);
            uint64_t dy2 = (uint64_t)((int64_t)dy * dy);
            if (dy2 >= f.out2) {
                continue;
            }
            int64_t s = isqrt64(f.out2 - dy2);
            rx0 = max64(px0, (g.ax - s - 128) >> 8);
            rx1 = min64(px1, ((g.ax + s - 128) >> 8) + 1);
        } else if (g.kind == GW_SHAPE_LINE && convex && g.len > 0) {
            /* 线段：覆盖率不为 0 的像素离线段不到 r + 128，离所在的直线也就不到这么远，即
             * |(X − ax)·ey − (Y − ay)·ex| < (r + 128)·(len + 1)（len 是长度向下取整）；这一行只看满足它的那段 X */
            int64_t K = (Y - g.ay) * g.ex, B = (g.r + 128) * (g.len + 1);
            if (g.ey == 0) {
                if (abs64(K) >= B) {
                    continue;
                }
            } else {
                int64_t e = abs64(g.ey), kp = g.ey > 0 ? K : -K;
                int64_t xlo = g.ax + floor_div(kp - B, e), xhi = g.ax - floor_div(-(kp + B), e);
                rx0 = max64(px0, (xlo - 128) >> 8);
                rx1 = min64(px1, ((xhi - 128) >> 8) + 1);
            }
        }
        for (int64_t px = rx0; px < rx1; px++) {
            uint32_t cov = shape_cov(&g, &f, px * 256 + 128, Y);
            if (convex && cov == 256u) {
                fx0 = px;
                break;
            }
            shape_px(c, &f, cov, px, py);
        }
        if (fx0 >= px1) {
            continue;
        }
        fx1 = fx0 + 1; /* 从右边往里没碰到全覆盖时只有 fx0 这一个 */
        for (int64_t px = rx1 - 1; px > fx0; px--) {
            uint32_t cov = shape_cov(&g, &f, px * 256 + 128, Y);
            if (cov == 256u) {
                fx1 = px + 1;
                break;
            }
            shape_px(c, &f, cov, px, py);
        }
        shape_full(c, &f, fx0, fx1, py);
    }
}

/* ---- 按物理像素取样的图像 ---- */

/* 源图像这一帧（frame_px 是帧的起点）第 i 个像素：*alpha 返回它的不透明度（0..256，0 是不画），返回值是 0xRRGGBB。 */
static inline uint32_t src_rgb(const gwr_canvas *c, const gwr_image *img, const uint8_t *frame_px, const void *pal,
                               uint32_t limit, int keyed, uint32_t i, uint32_t *alpha)
{
    if (img->first_char != 0) {
        uint32_t p = frame_px[i];
        *alpha = p - 1u < limit ? 256u : 0u;
        return *alpha != 0 ? gwr_color(c, pal_get(c, pal, p)) : 0u;
    }
    if (img->colors == GWR_RGBA) {
        uint32_t v = ((const uint32_t *)(const void *)frame_px)[i], a = v >> 24;
        *alpha = a + (a >> 7);
        return v & 0xFFFFFFu;
    }
    if (img->colors == 4u) {
        uint32_t v = ((const uint32_t *)(const void *)frame_px)[i] & 0xFFFFFFu;
        *alpha = keyed && v == GW_COLOR_KEY ? 0u : 256u;
        return v;
    }
    uint32_t v = ((const uint16_t *)(const void *)frame_px)[i];
    *alpha = keyed && v == 0xF81Fu ? 0u : 256u;
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

#define MF 20 /* 逆变换的定点小数位数 */

/* image_hd 的一次绘制：源、目标上要画的范围和逆变换（含义见 image_hd 里的说明）。 */
typedef struct hd_job {
    gwr_canvas *c;
    const gwr_image *img;
    const uint8_t *frame_px;
    const void *pal;
    uint32_t limit, tint;
    int keyed, tinted, fx, fy;
    int64_t x0, x1, y0, y1, X, Y, m00, m01, m10, m11, ox, oy;
    int32_t sx, sy, sw, sh;
} hd_job;

/* 逐行取样、混合写入。wide、mode 是常量（调用处按画布的像素格式和混合方式展开）。
 * 双线性：四个取样点都在块内、都不透明时权重之和正好是 65536，颜色直接右移 16 位，和一般的做法（按权重之和相除）逐位相同。 */
static ALWAYS_INLINE void hd_rows(const hd_job *j, int wide, uint32_t mode, int smooth)
{
    gwr_canvas *c = j->c;
    const gwr_image *img = j->img;
    uint32_t aw = c->blend_weight;
    int64_t W = img->width, sw = j->sw, sh = j->sh;
    for (int64_t py = j->y0; py < j->y1; py++) {
        int64_t DX = j->x0 * 65536 + 32768 - j->X, DY = py * 65536 + 32768 - j->Y; /* 像素中心，16.16 */
        int64_t U = ((j->m00 * DX + j->m01 * DY) >> 16) + j->ox * ((int64_t)1 << MF);
        int64_t V = ((j->m10 * DX + j->m11 * DY) >> 16) + j->oy * ((int64_t)1 << MF);
        void *row = (uint8_t *)c->pixels + (size_t)(py * c->width) * (wide ? 4u : 2u);
#ifdef GWR_NEON
        int four = wide && smooth && !j->keyed && img->first_char == 0 && img->colors != 2u, flipped = j->fx || j->fy;
        int64_t next = j->x0; /* 从这个像素起再试 4 个一组 */
#endif
        for (int64_t px = j->x0; px < j->x1; px++, U += j->m00, V += j->m10) {
            uint32_t rgb, cov;
#ifdef GWR_NEON
            if (four && px >= next && px + 4 <= j->x1) {
                /* 4 个像素的取样点都在块内时一起算；取样点走直线，两头在里面中间就在里面，两头在同一侧的外面就都不用画 */
                const int64_t unit = (int64_t)1 << MF, umax = (sw - 1) << MF, vmax = (sh - 1) << MF;
                int64_t ua = U - unit / 2, ub = ua + 3 * j->m00, va = V - unit / 2, vb = va + 3 * j->m10;
                next = px + 4;
                if (ua >= 0 && ub >= 0 && ua < umax && ub < umax && va >= 0 && vb >= 0 && va < vmax && vb < vmax) {
                    const uint32_t *base = (const uint32_t *)(const void *)j->frame_px + j->sy * W + j->sx, *p[4];
                    static const uint32_t steps[4] = {0, 1, 2, 3};
                    uint32x4_t st = vld1q_u32(steps), byte = vdupq_n_u32(255), t[4], s;
                    uint32x4_t fu = vandq_u32(vshrq_n_u32(vmlaq_n_u32(vdupq_n_u32((uint32_t)ua), st, (uint32_t)j->m00), MF - 8), byte);
                    uint32x4_t fv = vandq_u32(vshrq_n_u32(vmlaq_n_u32(vdupq_n_u32((uint32_t)va), st, (uint32_t)j->m10), MF - 8), byte);
                    if (!flipped) {
                        for (int k = 0; k < 4; k++) {
                            p[k] = base + ((va + k * j->m10) >> MF) * W + ((ua + k * j->m00) >> MF);
                        }
                    } else { /* 翻转时左上角换到另一头，两边的权重对调 */
                        for (int k = 0; k < 4; k++) {
                            int64_t u = (ua + k * j->m00) >> MF, v = (va + k * j->m10) >> MF;
                            p[k] = base + (j->fy ? sh - 2 - v : v) * W + (j->fx ? sw - 2 - u : u);
                        }
                        fu = j->fx ? vsubq_u32(vdupq_n_u32(256), fu) : fu;
                        fv = j->fy ? vsubq_u32(vdupq_n_u32(256), fv) : fv;
                    }
                    neon_taps(p, W, t);
                    uint32_t *dp = (uint32_t *)row + px;
                    if (img->colors == 4u || vminvq_u32(vandq_u32(vandq_u32(t[0], t[1]), vandq_u32(t[2], t[3]))) >= 0xFF000000u) {
                        uint16x8_t wa = vdupq_n_u16((uint16_t)aw);
                        uint16x8x2_t w = {{wa, wa}};
                        s = neon_bilinear(t, fu, fv);
                        s = j->tinted ? vdupq_n_u32(j->tint) : s;
                        vst1q_u32(dp, vandq_u32(U32(neon_blend(mode, U8(vld1q_u32(dp)), U8(s), w)), NEON_RGB));
                    } else if (vmaxvq_u32(vorrq_u32(vorrq_u32(t[0], t[1]), vorrq_u32(t[2], t[3]))) > 0xFFFFFFu) {
                        uint32x4_t cv;
                        s = neon_bilinear_alpha(t, fu, fv, &cv);
                        s = j->tinted ? vdupq_n_u32(j->tint) : s;
                        vst1q_u32(dp, neon_cover(mode, aw, cv, vld1q_u32(dp), s));
                    }
                } else if (!((ua < -unit && ub < -unit) || (ua >= umax + unit && ub >= umax + unit) || (va < -unit && vb < -unit) ||
                             (va >= vmax + unit && vb >= vmax + unit))) {
                    goto one; /* 跨着边的一组逐个画 */
                }
                px += 3;
                U += 3 * j->m00;
                V += 3 * j->m10;
                continue;
            }
        one:
#endif
            if (!smooth) {
                int64_t u = U >> MF, v = V >> MF;
                if (u < 0 || u >= sw || v < 0 || v >= sh) {
                    continue;
                }
                u = j->fx ? sw - 1 - u : u;
                v = j->fy ? sh - 1 - v : v;
                rgb = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)((j->sy + v) * W + j->sx + u), &cov);
                if (cov == 0) {
                    continue;
                }
            } else {
                /* 双线性：取样点挪到像素中心，四个像素按距离加权；块外和透明的像素权重算在覆盖率外 */
                int64_t Uc = U - ((int64_t)1 << (MF - 1)), Vc = V - ((int64_t)1 << (MF - 1));
                int64_t u0 = Uc >> MF, v0 = Vc >> MF;
                if (u0 < -1 || u0 >= sw || v0 < -1 || v0 >= sh) {
                    continue;
                }
                uint32_t fu = (uint32_t)(Uc >> (MF - 8)) & 255u, fv = (uint32_t)(Vc >> (MF - 8)) & 255u;
                uint32_t w[4] = {(256u - fu) * (256u - fv), fu * (256u - fv), (256u - fu) * fv, fu * fv};
                uint32_t t[4], a[4];
                int fast = 0;
                if (u0 >= 0 && u0 + 1 < sw && v0 >= 0 && v0 + 1 < sh) {
                    int64_t i = (j->sy + (j->fy ? sh - 1 - v0 : v0)) * W + j->sx + (j->fx ? sw - 1 - u0 : u0);
                    int64_t ddx = j->fx ? -1 : 1, ddy = j->fy ? -W : W;
                    t[0] = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)i, &a[0]);
                    t[1] = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)(i + ddx), &a[1]);
                    t[2] = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)(i + ddy), &a[2]);
                    t[3] = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)(i + ddy + ddx), &a[3]);
                    fast = (a[0] & a[1] & a[2] & a[3]) == 256u; /* 都不透明（只有 256 有第 8 位） */
                }
                if (fast) {
                    rgb = (((t[0] >> 16) * w[0] + (t[1] >> 16) * w[1] + (t[2] >> 16) * w[2] + (t[3] >> 16) * w[3]) >> 16) << 16 |
                          ((((t[0] >> 8) & 255u) * w[0] + ((t[1] >> 8) & 255u) * w[1] + ((t[2] >> 8) & 255u) * w[2] +
                            ((t[3] >> 8) & 255u) * w[3]) >> 16) << 8 |
                          (((t[0] & 255u) * w[0] + (t[1] & 255u) * w[1] + (t[2] & 255u) * w[2] + (t[3] & 255u) * w[3]) >> 16);
                    cov = 256;
                } else {
                    uint32_t wsum = 0, acc[3] = {0, 0, 0};
                    for (int k = 0; k < 4; k++) {
                        int64_t u = u0 + (k & 1), v = v0 + (k >> 1);
                        uint32_t wk = w[k];
                        if (wk == 0 || u < 0 || u >= sw || v < 0 || v >= sh) {
                            continue;
                        }
                        u = j->fx ? sw - 1 - u : u;
                        v = j->fy ? sh - 1 - v : v;
                        uint32_t ak;
                        uint32_t tk = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)((j->sy + v) * W + j->sx + u), &ak);
                        wk = (wk * ak) >> 8; /* 按不透明度加权：透明的像素不把颜色带进来 */
                        if (wk == 0) {
                            continue;
                        }
                        wsum += wk;
                        acc[0] += (tk >> 16) * wk;
                        acc[1] += ((tk >> 8) & 255u) * wk;
                        acc[2] += (tk & 255u) * wk;
                    }
                    cov = (wsum + 128u) >> 8;
                    if (cov == 0) {
                        continue;
                    }
                    rgb = (acc[0] / wsum) << 16 | (acc[1] / wsum) << 8 | (acc[2] / wsum);
                }
            }
            uint32_t v = j->tinted ? j->tint : rgb;
            if (wide) {
                uint32_t *dp = (uint32_t *)row + px;
                *dp = blend_cov(1, mode, aw, cov, *dp, v);
            } else {
                uint16_t *dp = (uint16_t *)row + px;
                *dp = (uint16_t)blend_cov(0, mode, aw, cov, *dp, pack565(v));
            }
        }
    }
}

/* 整数平移：源和目标的倍数相同、位置落在整数的物理像素上、不缩放不旋转时，目标像素 (px, py) 正好对着源的
 * (px − X + ox, py − Y + oy)（再按翻转换算），最近点和双线性取到的都是这一个像素（双线性的权重全在它上面）。
 * 所以逐行直接取，不做逆变换；不混合、不染色、不翻转、没有色键、像素格式和目标相同的真彩色源整行复制。结果和 hd_rows 相同。 */
static ALWAYS_INLINE void hd_copy_rows(const hd_job *j, int64_t Xi, int64_t Yi, int wide, uint32_t mode)
{
    gwr_canvas *c = j->c;
    const gwr_image *img = j->img;
    uint32_t aw = c->blend_weight;
    int64_t W = img->width, sw = j->sw, sh = j->sh;
    int64_t px0 = max64(j->x0, Xi - j->ox), px1 = min64(j->x1, Xi - j->ox + sw);
    int plain = mode == GW_BLEND_NONE && !j->tinted && !j->keyed && !j->fx && img->first_char == 0 && img->colors == (wide ? 4u : 2u);
    int rgba_fast = !j->tinted && !j->fx && img->first_char == 0 && img->colors == GWR_RGBA;
    for (int64_t py = j->y0; py < j->y1 && px0 < px1; py++) {
        int64_t v = py - Yi + j->oy;
        if (v < 0 || v >= sh) {
            continue;
        }
        v = j->fy ? sh - 1 - v : v;
        int64_t u0 = px0 - Xi + j->ox, base = (j->sy + v) * W + j->sx;
        void *row = (uint8_t *)c->pixels + (size_t)(py * c->width) * (wide ? 4u : 2u);
        if (plain && wide) { /* 源的最高字节可能不是 0（游戏给的 gw_color），和取样一样清掉 */
            const uint32_t *sp = (const uint32_t *)(const void *)j->frame_px + base + u0;
            uint32_t *dp = (uint32_t *)row + px0;
            int64_t k = 0;
#ifdef GWR_NEON
            k = neon_copy(dp, sp, px1 - px0, 0, GW_BLEND_NONE, aw);
#endif
            for (; k < px1 - px0; k++) {
                dp[k] = sp[k] & 0xFFFFFFu;
            }
            continue;
        }
        if (plain) {
            memcpy((uint16_t *)row + px0, (const uint16_t *)(const void *)j->frame_px + base + u0, (size_t)(px1 - px0) * 2u);
            continue;
        }
        if (wide && rgba_fast) {
            /* 真彩色图 1:1：不透明的像素不混合时直接写，全透明的跳过，只有半透明的按覆盖率混合（结果和下面的通用循环相同） */
            const uint32_t *sp = (const uint32_t *)(const void *)j->frame_px + base + u0;
            uint32_t *dp = (uint32_t *)row + px0;
            int64_t k = 0;
#ifdef GWR_NEON
            k = neon_rgba(dp, sp, px1 - px0, mode, aw);
#endif
            for (; k < px1 - px0; k++) {
                uint32_t v = sp[k], a = v >> 24;
                if (a == 0) {
                    continue;
                }
                if (a == 255u && mode == GW_BLEND_NONE) {
                    dp[k] = v & 0xFFFFFFu;
                } else {
                    dp[k] = blend_cov(1, mode, aw, a + (a >> 7), dp[k], v & 0xFFFFFFu);
                }
            }
            continue;
        }
        int64_t done = 0;
#ifdef GWR_NEON
        if (wide && !j->tinted && !j->fx && img->first_char == 0 && img->colors == 4u) {
            done = neon_copy((uint32_t *)row + px0, (const uint32_t *)(const void *)j->frame_px + base + u0, px1 - px0, j->keyed, mode, aw);
        }
#endif
        for (int64_t px = px0 + done, u = u0 + done; px < px1; px++, u++) {
            uint32_t cov, rgb = src_rgb(c, img, j->frame_px, j->pal, j->limit, j->keyed, (uint32_t)(base + (j->fx ? sw - 1 - u : u)), &cov);
            if (cov == 0) {
                continue;
            }
            uint32_t col = j->tinted ? j->tint : rgb;
            if (wide) {
                uint32_t *dp = (uint32_t *)row + px;
                *dp = blend_cov(1, mode, aw, cov, *dp, col);
            } else {
                uint16_t *dp = (uint16_t *)row + px;
                *dp = (uint16_t)blend_cov(0, mode, aw, cov, *dp, pack565(col));
            }
        }
    }
}

/* 源（倍数 dn / dd 的图像或画布）的逻辑坐标换成源的物理像素：round(v × dn / dd)，和 gwr_px 一样。 */
static int64_t src_px(int64_t v, int64_t dn, int64_t dd) { return dd == 1 ? v * dn : floor_div(v * dn * 2 + dd, 2 * dd); }

static void image_hd(gwr_canvas *c, const gwr_image *img, uint32_t dn, uint32_t dd, uint32_t frame, const gw_image_draw *d)
{
    call_cost(c);
    if (img == NULL || frame >= img->frames || dd < 1u || dn < dd || dn > 6u * dd) {
        return;
    }
    /* 要画的那一块（源的逻辑像素）与整帧求交，再换成源的物理像素；小数倍数的源，逻辑大小是物理大小除以倍数取整 */
    int32_t lw = (int32_t)(((int64_t)img->width * dd * 2 + dn) / (2 * (int64_t)dn));
    int32_t lh = (int32_t)(((int64_t)img->height * dd * 2 + dn) / (2 * (int64_t)dn));
    int32_t sx = 0, sy = 0, sw = lw, sh = lh;
    int has_src = d->src.w != 0 && d->src.h != 0;
    if (has_src) {
        int32_t x1 = (int32_t)min64((int32_t)d->src.x + d->src.w, lw), y1 = (int32_t)min64((int32_t)d->src.y + d->src.h, lh);
        sx = (int32_t)max64(d->src.x, 0);
        sy = (int32_t)max64(d->src.y, 0);
        sw = x1 - sx;
        sh = y1 - sy;
    }
    if (sw <= 0 || sh <= 0) {
        return;
    }
    int64_t D = dn, DD = dd;
    int64_t ox = src_px((int64_t)d->origin_x - (sx - (has_src ? d->src.x : 0)), D, DD);
    int64_t oy = src_px((int64_t)d->origin_y - (sy - (has_src ? d->src.y : 0)), D, DD);
    int32_t sx1 = (int32_t)src_px(sx + sw, D, DD), sy1 = (int32_t)src_px(sy + sh, D, DD);
    sx = (int32_t)src_px(sx, D, DD);
    sy = (int32_t)src_px(sy, D, DD);
    sw = sx1 - sx;
    sh = sy1 - sy;
    int64_t s = c->snum, S = c->sden; /* 目标的倍数 s / S */
    /* 原点在目标上的位置：物理像素，16.16。没要求亚像素时落在逻辑整数坐标的物理边上（gwr_px），和原来的绘制对齐，
     * 按本机倍数做好的素材这时正好 1:1 复制 */
    int64_t X, Y;
    if (d->flags & GW_DRAW_SUBPIXEL) {
        X = floor_div(((int64_t)d->x + (int64_t)c->origin_x * 65536) * s, S);
        Y = floor_div(((int64_t)d->y + (int64_t)c->origin_y * 65536) * s, S);
    } else {
        X = gwr_px(c, (int64_t)d->x + c->origin_x) * 65536;
        Y = gwr_px(c, (int64_t)d->y + c->origin_y) * 65536;
    }
    /* 限制在 ±16384 个物理像素以内：更远的原点只有放得极大才看得到，限制后下面的乘法不会溢出 */
    X = clamp64(X, -((int64_t)1 << 30), (int64_t)1 << 30);
    Y = clamp64(Y, -((int64_t)1 << 30), (int64_t)1 << 30);
    int64_t scale_x = d->scale_x != 0 ? d->scale_x : GW_FX_ONE, scale_y = d->scale_y != 0 ? d->scale_y : GW_FX_ONE;
    int64_t ax = abs64(scale_x), ay = abs64(scale_y);
    if (ax < SCALE_MIN || ay < SCALE_MIN) {
        return;
    }
    scale_x = ax > SCALE_MAX ? (scale_x < 0 ? -SCALE_MAX : SCALE_MAX) : scale_x;
    scale_y = ay > SCALE_MAX ? (scale_y < 0 ? -SCALE_MAX : SCALE_MAX) : scale_y;
    int32_t angle = d->angle & (GW_ANGLE_FULL - 1);
    int64_t cs = gw_cos(angle), sn = gw_sin(angle);
    /* 外接矩形：块的四个角变换到目标上（源的物理像素 → 逻辑 → 缩放旋转 → 目标的物理像素），16.16 */
    int64_t minx = INT64_MAX, maxx = INT64_MIN, miny = INT64_MAX, maxy = INT64_MIN;
    for (int i = 0; i < 4; i++) {
        int64_t u = ((i & 1) ? sw - ox : -ox) * scale_x, v = ((i & 2) ? sh - oy : -oy) * scale_y;
        int64_t qx = ((u * cs - v * sn) >> 16) * s * DD / (D * S), qy = ((u * sn + v * cs) >> 16) * s * DD / (D * S);
        minx = min64(minx, qx);
        maxx = max64(maxx, qx);
        miny = min64(miny, qy);
        maxy = max64(maxy, qy);
    }
    int64_t x0 = max64(((X + minx) >> 16) - 1, c->clip_x0), x1 = min64(((X + maxx) >> 16) + 2, c->clip_x1);
    int64_t y0 = max64(((Y + miny) >> 16) - 1, c->clip_y0), y1 = min64(((Y + maxy) >> 16) + 2, c->clip_y1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    int smooth = (d->flags & GW_DRAW_SMOOTH) != 0;
    const gwr_costs *k = c->costs;
    int xform = angle != 0 || scale_x != GW_FX_ONE || scale_y != GW_FX_ONE;
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0),
           smooth ? k->hd_smooth[c->blend != GW_BLEND_NONE] : k->hd_k * pixel_weight(c) + k->hd_a + (xform ? k->hd_xform : 0u));
    /* 逆变换：目标上相对原点偏移 (dx, dy)（物理像素）对应源里的
     *   u = (dx·cos + dy·sin) / scale_x · D / s + ox，v = (−dx·sin + dy·cos) / scale_y · D / s + oy（源的物理像素）。
     * 系数是 MF 位小数的定点数，每个像素只做加法。 */
    int64_t inv_x = ((int64_t)1 << 32) / scale_x, inv_y = ((int64_t)1 << 32) / scale_y;
    int64_t m00 = (cs * inv_x * D * S / (DD * s)) >> (32 - MF), m01 = (sn * inv_x * D * S / (DD * s)) >> (32 - MF);
    int64_t m10 = (-sn * inv_y * D * S / (DD * s)) >> (32 - MF), m11 = (cs * inv_y * D * S / (DD * s)) >> (32 - MF);
    /* 帧的起点：索引图每像素 1 字节，RGB565 的 2 字节，32 位色和真彩色的 4 字节 */
    uint32_t px_bytes = img->first_char != 0 ? 1u : img->colors == 2u ? 2u : 4u;
    const uint8_t *frame_px = img->pixels + (size_t)frame * img->width * img->height * px_bytes;
    uint32_t limit = 255;
    const void *pal = img->first_char != 0 ? image_palette(c, img, &limit) : NULL;
    if (limit == 0) {
        return;
    }
    hd_job j;
    j.c = c;
    j.img = img;
    j.frame_px = frame_px;
    j.pal = pal;
    j.limit = limit;
    j.keyed = img->first_char == 0 && (d->flags & GW_DRAW_KEYED) != 0;
    j.tinted = (d->flags & GW_DRAW_TINT) != 0;
    j.fx = (d->flags & GW_FLIP_X) != 0;
    j.fy = (d->flags & GW_FLIP_Y) != 0;
    j.tint = d->tint & 0xFFFFFFu;
    j.x0 = x0;
    j.x1 = x1;
    j.y0 = y0;
    j.y1 = y1;
    j.X = X;
    j.Y = Y;
    j.m00 = m00;
    j.m01 = m01;
    j.m10 = m10;
    j.m11 = m11;
    j.ox = ox;
    j.oy = oy;
    j.sx = sx;
    j.sy = sy;
    j.sw = sw;
    j.sh = sh;
    /* 按像素格式和混合方式展开一次（参数是常量，内联后只留下一种算法），结果和逐像素判断相同。 */
    int wide = WIDE(c);
    if (angle == 0 && scale_x == GW_FX_ONE && scale_y == GW_FX_ONE && D * S == s * DD && (X & 0xFFFF) == 0 && (Y & 0xFFFF) == 0) {
        int64_t Xi = X >> 16, Yi = Y >> 16;
        switch (c->blend) {
        case GW_BLEND_ALPHA: wide ? hd_copy_rows(&j, Xi, Yi, 1, GW_BLEND_ALPHA) : hd_copy_rows(&j, Xi, Yi, 0, GW_BLEND_ALPHA); break;
        case GW_BLEND_ADD: wide ? hd_copy_rows(&j, Xi, Yi, 1, GW_BLEND_ADD) : hd_copy_rows(&j, Xi, Yi, 0, GW_BLEND_ADD); break;
        case GW_BLEND_MULTIPLY: wide ? hd_copy_rows(&j, Xi, Yi, 1, GW_BLEND_MULTIPLY) : hd_copy_rows(&j, Xi, Yi, 0, GW_BLEND_MULTIPLY); break;
        default: wide ? hd_copy_rows(&j, Xi, Yi, 1, GW_BLEND_NONE) : hd_copy_rows(&j, Xi, Yi, 0, GW_BLEND_NONE); break;
        }
        return;
    }
#ifdef GWR_NEON /* 有 NEON 时最近点和双线性分开展开：挤在一个循环里，最近点会慢一成 */
#define ROWS(M) (!wide ? hd_rows(&j, 0, M, smooth) : smooth ? hd_rows(&j, 1, M, 1) : hd_rows(&j, 1, M, 0))
#else
#define ROWS(M) (wide ? hd_rows(&j, 1, M, smooth) : hd_rows(&j, 0, M, smooth))
#endif
    switch (c->blend) {
    case GW_BLEND_ALPHA: ROWS(GW_BLEND_ALPHA); break;
    case GW_BLEND_ADD: ROWS(GW_BLEND_ADD); break;
    case GW_BLEND_MULTIPLY: ROWS(GW_BLEND_MULTIPLY); break;
    default: ROWS(GW_BLEND_NONE); break;
    }
#undef ROWS
}

/* ---- 按面积缩放真彩色图（gw_render.h 的 gwr_resample_rgba）：只有现代档的设备用，G&W 的构建里没有 ---- */
#ifndef GWR_RGB565_ONLY

/* 一行 n 个源像素按面积缩放成 m 个：新像素 x 盖住源 [x·n/m, (x+1)·n/m)。权重以 1/m 个源像素为单位，每个新像素的权重和是 n。
 * acc 是 alpha 预乘后的四个通道（a、r·a、g·a、b·a），每通道已经乘过纵向的权重；out 同样是四个通道。 */
static void resample_row(const uint64_t *acc, uint32_t n, uint64_t *out, uint32_t m)
{
    for (uint32_t x = 0; x < m; x++) {
        uint64_t lo = (uint64_t)x * n, hi = lo + n; /* 以 1/m 为单位 */
        uint64_t s[4] = {0, 0, 0, 0};
        for (uint64_t i = lo / m; i < n && i * m < hi; i++) {
            uint64_t a = i * m > lo ? i * m : lo, b = (i + 1) * m < hi ? (i + 1) * m : hi;
            for (int k = 0; k < 4; k++) {
                s[k] += acc[i * 4u + (uint32_t)k] * (b - a);
            }
        }
        for (int k = 0; k < 4; k++) {
            out[x * 4u + (uint32_t)k] = s[k];
        }
    }
}

GWR_COLD void gwr_resample_rgba(const uint32_t *src, uint32_t sw, uint32_t sh, uint32_t *dst, uint32_t dw, uint32_t dh)
{
    static uint64_t col[2048 * 4], row[2048 * 4];
    if (sw == 0 || sh == 0 || dw == 0 || dh == 0 || sw > 2048u || dw > 2048u) {
        return;
    }
    for (uint32_t y = 0; y < dh; y++) {
        uint64_t lo = (uint64_t)y * sh, hi = lo + sh;
        memset(col, 0, (size_t)sw * 4u * sizeof(col[0]));
        for (uint64_t j = lo / dh; j < sh && j * dh < hi; j++) {
            uint64_t a = j * dh > lo ? j * dh : lo, b = (j + 1) * dh < hi ? (j + 1) * dh : hi, w = b - a;
            const uint32_t *s = src + j * sw;
            for (uint32_t i = 0; i < sw; i++) {
                uint32_t v = s[i], al = v >> 24;
                col[i * 4u] += (uint64_t)al * w;
                col[i * 4u + 1u] += (uint64_t)((v >> 16) & 255u) * al * w;
                col[i * 4u + 2u] += (uint64_t)((v >> 8) & 255u) * al * w;
                col[i * 4u + 3u] += (uint64_t)(v & 255u) * al * w;
            }
        }
        resample_row(col, sw, row, dw);
        uint64_t total = (uint64_t)sw * sh; /* 每个新像素的权重和 */
        for (uint32_t x = 0; x < dw; x++) {
            const uint64_t *q = row + x * 4u;
            uint32_t a = (uint32_t)((q[0] + total / 2u) / total), c[3] = {0, 0, 0};
            for (int k = 0; k < 3 && q[0] != 0; k++) {
                c[k] = (uint32_t)((q[1 + k] + q[0] / 2u) / q[0]);
            }
            dst[(uint64_t)y * dw + x] = a << 24 | c[0] << 16 | c[1] << 8 | c[2];
        }
    }
}
#endif

/* ---- 模糊 ---- */

static inline uint32_t expand565_px(uint32_t v)
{
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* 模糊用的读写：wide 是常量（4 字节的 0x00RRGGBB，或者 RGB565 展开成 8 位分量）。 */
static ALWAYS_INLINE uint32_t blur_get(const void *p, int wide, int64_t i)
{
    return wide ? ((const uint32_t *)p)[i] & 0xFFFFFFu : expand565_px(((const uint16_t *)p)[i]);
}
static ALWAYS_INLINE void blur_put(void *p, int wide, int64_t i, uint32_t v)
{
    if (wide) {
        ((uint32_t *)p)[i] = v;
    } else {
        ((uint16_t *)p)[i] = (uint16_t)pack565(v);
    }
}

/* 并排的 lanes 条线（第 l 条从 start + l·lane_step 起），各做一次半径 r 的盒式模糊，就地写回；每条 n 个像素，相邻两个隔
 * step 个。窗口超出两端时用端点的像素；ring 存窗口左边已经被改写的原值（r + 1 个，循环使用）。各条线互不影响：竖着模糊时
 * 一次走相邻的几列，同一行的几个像素挨在一起读写，比一列一列地走省缓存，结果相同。 */
#define BLUR_LANES 4
static ALWAYS_INLINE void box_lines(void *pixels, int wide, int64_t start, int64_t lane_step, int lanes, int64_t step, int32_t n,
                                    int32_t r)
{
    int32_t sum[BLUR_LANES][3], ring_n = r + 1;
    uint32_t ring[BLUR_LANES][65], first[BLUR_LANES], last[BLUR_LANES], inv = 65536u / (uint32_t)(2 * r + 1);
    for (int l = 0; l < lanes; l++) {
        int64_t base = start + l * lane_step;
        first[l] = blur_get(pixels, wide, base);
        last[l] = blur_get(pixels, wide, base + (int64_t)(n - 1) * step);
        sum[l][0] = sum[l][1] = sum[l][2] = 0;
        for (int32_t k = -r; k <= r; k++) {
            uint32_t v = k < 0 ? first[l] : k >= n ? last[l] : blur_get(pixels, wide, base + (int64_t)k * step);
            sum[l][0] += (int32_t)(v >> 16);
            sum[l][1] += (int32_t)((v >> 8) & 255u);
            sum[l][2] += (int32_t)(v & 255u);
        }
    }
    int32_t wpos = 0; /* 第 x 个原值存在 ring 的 x mod (r + 1) 处；第 x − r 个正好在下一格 */
    for (int32_t x = 0; x < n; x++) {
        int32_t rpos = wpos + 1 == ring_n ? 0 : wpos + 1, in = x + r + 1;
        for (int l = 0; l < lanes; l++) {
            int64_t base = start + l * lane_step, i = base + (int64_t)x * step;
            ring[l][wpos] = blur_get(pixels, wide, i);
            blur_put(pixels, wide, i,
                     ((uint32_t)sum[l][0] * inv >> 16) << 16 | ((uint32_t)sum[l][1] * inv >> 16) << 8 | ((uint32_t)sum[l][2] * inv >> 16));
            /* 窗口右移一格：加上 x + r + 1，减去 x − r */
            uint32_t vin = in >= n ? last[l] : blur_get(pixels, wide, base + (int64_t)in * step);
            uint32_t vout = x - r < 0 ? first[l] : ring[l][rpos];
            sum[l][0] += (int32_t)(vin >> 16) - (int32_t)(vout >> 16);
            sum[l][1] += (int32_t)((vin >> 8) & 255u) - (int32_t)((vout >> 8) & 255u);
            sum[l][2] += (int32_t)(vin & 255u) - (int32_t)(vout & 255u);
        }
        wpos = rpos;
    }
}

static ALWAYS_INLINE void blur_all(void *pixels, int wide, int32_t width, int32_t height, int32_t r)
{
#ifdef GWR_NEON
    if (wide) {
        /* 横着、竖着都是 4 条线一组，一组三遍做完再做下一组（各条线互不影响），不足 4 条的用标量的 */
        uint32_t *p = (uint32_t *)pixels;
        int32_t y = 0, x = 0;
        for (; y + 4 <= height; y += 4) {
            for (int pass = 0; pass < 3; pass++) {
                neon_box(p + (int64_t)y * width, width, 1, width, r);
            }
        }
        for (; y < height; y++) {
            for (int pass = 0; pass < 3; pass++) {
                box_lines(pixels, wide, (int64_t)y * width, 0, 1, 1, width, r);
            }
        }
        for (; x + 4 <= width; x += 4) {
            for (int pass = 0; pass < 3; pass++) {
                neon_box(p + x, 1, width, height, r);
            }
        }
        for (int pass = 0; pass < 3 && x < width; pass++) {
            box_lines(pixels, wide, x, 1, width - x, width, height, r);
        }
        return;
    }
#endif
    for (int pass = 0; pass < 3; pass++) {
        for (int32_t y = 0; y < height; y++) {
            box_lines(pixels, wide, (int64_t)y * width, 0, 1, 1, width, r);
        }
    }
    for (int pass = 0; pass < 3; pass++) {
        for (int32_t x = 0; x < width; x += BLUR_LANES) {
            box_lines(pixels, wide, x, 1, width - x < BLUR_LANES ? width - x : BLUR_LANES, width, height, r);
        }
    }
}

void gwr_blur(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp, uint32_t snum, uint32_t sden,
              gw_fixed radius)
{
    call_cost(c);
    int64_t r = ((int64_t)(radius < 0 ? 0 : radius) * snum / (sden ? sden : 1u) + 32768) >> 16;
    if (pixels == NULL || width <= 0 || height <= 0 || r == 0) {
        return;
    }
    r = min64(r, 64);
    charge(c, (uint64_t)width * (uint64_t)height, c->costs->blur);
#ifdef GWR_RGB565_ONLY
    (void)bpp;
    blur_all(pixels, 0, width, height, (int32_t)r);
#else
    if (bpp == 4u) {
        blur_all(pixels, 1, width, height, (int32_t)r);
    } else {
        blur_all(pixels, 0, width, height, (int32_t)r);
    }
#endif
}

/* ==== 平滑字（gwa.h 的 gwa_tfont，规则见 gw_api.h 的 draw_text_ex） ==== */

static const gwa_tfont *tfont_head(const gwr_tfont *f) { return (const gwa_tfont *)(const void *)f->data; }
static const gwa_tfont_char *tfont_chars(const gwr_tfont *f)
{
    return (const gwa_tfont_char *)(const void *)(f->data + sizeof(gwa_tfont));
}

GWR_COLD int gwr_tfont_parse(gwr_tfont *f, const void *data, uint32_t len)
{
    gwa_tfont h;
    if (data == NULL || len < sizeof(h) || ((uintptr_t)data & 3u) != 0) {
        return -1;
    }
    memcpy(&h, data, sizeof(h));
    uint64_t table = sizeof(h) + (uint64_t)h.glyphs * sizeof(gwa_tfont_char);
    if (h.magic != GWA_TFONT_MAGIC || h.line == 0 || h.missing <= 0 || table > len || h.bitmap < table || (h.bitmap & 3u) != 0 ||
        (h.outline != 0 && (h.outline <= h.bitmap || (h.outline & 3u) != 0 || h.upem == 0))) {
        return -1;
    }
    const gwa_tfont_char *cs = (const gwa_tfont_char *)(const void *)((const uint8_t *)data + sizeof(h));
    for (uint32_t i = 1; i < h.glyphs; i++) {
        if (cs[i].code <= cs[i - 1].code) {
            return -1;
        }
    }
    memset(f, 0, sizeof(*f));
    f->data = (const uint8_t *)data;
    f->glyphs = h.glyphs;
    f->line = h.line;
    f->missing = h.missing;
    return 0;
}

GWR_COLD int gwr_tfont_block_range(const gwr_tfont *f, int outline, uint32_t size, uint32_t *offset, uint32_t *len)
{
    const gwa_tfont *h = tfont_head(f);
    uint32_t start = outline ? h->outline : h->bitmap, end = outline || h->outline == 0 ? size : h->outline;
    if (start == 0 || start >= size || end <= start) {
        return -1;
    }
    *offset = start;
    *len = end - start;
    return 0;
}

/* 字形表（1 倍的，或者现画的）：每个字形的位图都在这一块里。 */
static int tfont_check_block(const gwr_tfont *f, const void *block, uint32_t len)
{
    uint64_t table = (uint64_t)f->glyphs * sizeof(gwa_tfont_glyph);
    if (block == NULL || ((uintptr_t)block & 3u) != 0 || table > len) {
        return -1;
    }
    const gwa_tfont_glyph *g = (const gwa_tfont_glyph *)block;
    for (uint32_t i = 0; i < f->glyphs; i++) {
        if (g[i].offset < table || (uint64_t)g[i].offset + (uint64_t)g[i].w * g[i].h > len) {
            return -1;
        }
    }
    return 0;
}

GWR_COLD int gwr_tfont_set_block(gwr_tfont *f, const void *block, uint32_t len)
{
    if (tfont_check_block(f, block, len) != 0) {
        return -1;
    }
    f->block = (const uint8_t *)block;
    f->block_len = len;
    return 0;
}

#ifndef GWR_RGB565_ONLY
/* ---- 按轮廓现画字形（tools/assets/aafont.go 的 aaRasterize 的 C 版，逐步相同） ----
 * 二次曲线均分成线段（段数按曲线偏离弦的程度定，偏差不超过 1/64 像素），每条线段按带符号的面积累加到它经过的像素上，
 * 再逐行从左到右累加出覆盖率。倍数是 n / d：字体单位 v 落在 round(v × 字号 × n × AA_SUB / (2 × upem × d)) 上
 * （点是字体单位的 2 倍），基线在行顶下 round(基线 × n × AA_SUB / d) 处。 */
#define AA_SUB 256
#define AA_FULL (2 * AA_SUB * AA_SUB)
#define AA_MAX_EM 512 /* em 最多这么多物理像素（字号 85 × 倍数 6） */

/* a / b 向下取整，b 可以是负数（Go 的 floorDiv）。 */
static int64_t floor_div_any(int64_t a, int64_t b)
{
    int64_t q = a / b;
    return (a % b != 0) && ((a < 0) != (b < 0)) ? q - 1 : q;
}
static int64_t round_div_any(int64_t a, int64_t b) { return floor_div_any(2 * a + b, 2 * b); }

typedef struct aa_raster {
    int64_t w, h;
    int32_t *cover, *area;
    int64_t minx, miny, maxx, maxy; /* 外框（局部坐标），measure 时用 */
    int measure;
    int64_t ox, oy;                  /* 局部坐标的原点：边的坐标减去它 */
} aa_raster;

static void aa_cell(aa_raster *r, int64_t row, int64_t col, int64_t fxa, int64_t fxb, int64_t dy, int64_t dir)
{
    int64_t i = row * (r->w + 1) + col;
    r->cover[i] += (int32_t)(dir * dy);
    r->area[i] += (int32_t)(dir * dy * (fxa + fxb));
}

static void aa_row_segment(aa_raster *r, int64_t row, int64_t xa, int64_t ya, int64_t xb, int64_t yb, int64_t dir)
{
    int64_t step = xb < xa ? -1 : 1, px = xa, py = ya;
    for (;;) {
        int64_t k = step > 0 ? floor_div_any(px, AA_SUB) * AA_SUB + AA_SUB : floor_div_any(px + AA_SUB - 1, AA_SUB) * AA_SUB - AA_SUB;
        if ((step > 0 && k >= xb) || (step < 0 && k <= xb)) {
            int64_t col = floor_div_any(min64(px, xb), AA_SUB);
            aa_cell(r, row, col, px - col * AA_SUB, xb - col * AA_SUB, yb - py, dir);
            return;
        }
        int64_t ky = ya + floor_div_any((k - xa) * (yb - ya), xb - xa);
        int64_t col = floor_div_any(min64(px, k), AA_SUB);
        aa_cell(r, row, col, px - col * AA_SUB, k - col * AA_SUB, ky - py, dir);
        px = k;
        py = ky;
    }
}

/* 一条边（全局坐标，单位 1/AA_SUB 物理像素，y 向下）：measure 时只算外框，否则减去原点后累加。 */
static void aa_edge(aa_raster *r, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
    if (r->measure) {
        r->minx = min64(r->minx, min64(x0, x1));
        r->maxx = max64(r->maxx, max64(x0, x1));
        r->miny = min64(r->miny, min64(y0, y1));
        r->maxy = max64(r->maxy, max64(y0, y1));
        return;
    }
    x0 -= r->ox;
    x1 -= r->ox;
    y0 -= r->oy;
    y1 -= r->oy;
    if (y0 == y1) {
        return;
    }
    int64_t dir = 1;
    if (y0 > y1) {
        int64_t t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
        dir = -1;
    }
    for (int64_t row = floor_div_any(y0, AA_SUB); row * AA_SUB < y1; row++) {
        int64_t ya = max64(y0, row * AA_SUB), yb = min64(y1, row * AA_SUB + AA_SUB);
        if (ya == yb) {
            continue;
        }
        int64_t xa = x0 + floor_div_any((ya - y0) * (x1 - x0), y1 - y0);
        int64_t xb = x0 + floor_div_any((yb - y0) * (x1 - x0), y1 - y0);
        aa_row_segment(r, row, xa, ya - row * AA_SUB, xb, yb - row * AA_SUB, dir);
    }
}

/* 把一个字形的点（gwa_tfont_point）变成边，交给 aa_edge。 */
static void aa_outline(aa_raster *r, const gwa_tfont_point *pt, uint32_t np, int64_t size, int64_t upem, int64_t n, int64_t d,
                       int64_t base)
{
#define TX(v) round_div_any((int64_t)(v) * size * n * AA_SUB, 2 * upem * d)
#define TY(v) (base - round_div_any((int64_t)(v) * size * n * AA_SUB, 2 * upem * d))
    for (uint32_t i = 0; i + 1 < np;) {
        if (pt[i + 1].flags & GWA_TFONT_START) {
            i++; /* 这条轮廓到头了 */
            continue;
        }
        int64_t ax = TX(pt[i].x), ay = TY(pt[i].y);
        if (pt[i + 1].flags & GWA_TFONT_ON) {
            aa_edge(r, ax, ay, TX(pt[i + 1].x), TY(pt[i + 1].y));
            i++;
            continue;
        }
        if (i + 2 >= np) {
            break;
        }
        int64_t cx = TX(pt[i + 1].x), cy = TY(pt[i + 1].y), bx = TX(pt[i + 2].x), by = TY(pt[i + 2].y);
        /* 均分成 m 段时，弦离曲线最远 |a − 2c + b| / (4m²)；取 m 让它不超过 1/64 像素 */
        int64_t dev = abs64(ax - 2 * cx + bx) + abs64(ay - 2 * cy + by), m = 1;
        while (m < 64 && m * m * AA_SUB < 16 * dev) {
            m++;
        }
        int64_t px = ax, py = ay;
        for (int64_t k = 1; k <= m; k++) {
            int64_t u = m - k, v = k;
            int64_t qx = round_div_any(u * u * ax + 2 * u * v * cx + v * v * bx, m * m);
            int64_t qy = round_div_any(u * u * ay + 2 * u * v * cy + v * v * by, m * m);
            aa_edge(r, px, py, qx, qy);
            px = qx;
            py = qy;
        }
        i += 2;
    }
#undef TX
#undef TY
}

/* 轮廓表里第 i 个字形的点；不合法时返回 NULL。 */
static const gwa_tfont_point *aa_points(const gwr_tfont *f, const void *outline, uint32_t len, uint32_t i, uint32_t *np)
{
    uint64_t table = (uint64_t)f->glyphs * sizeof(gwa_tfont_outline);
    const gwa_tfont_outline *o = (const gwa_tfont_outline *)outline;
    if (table > len || (o[i].offset & 1u) != 0 || o[i].offset < table ||
        (uint64_t)o[i].offset + (uint64_t)o[i].points * sizeof(gwa_tfont_point) > len) {
        return NULL;
    }
    *np = o[i].points;
    return (const gwa_tfont_point *)(const void *)((const uint8_t *)outline + o[i].offset);
}

/* 一个字形按 n / d 倍的外框（物理像素）：*w、*h 为 0 时是空的字形。 */
static int aa_measure(const gwr_tfont *f, const gwa_tfont_point *pt, uint32_t np, int64_t n, int64_t d, aa_raster *r)
{
    const gwa_tfont *h = tfont_head(f);
    memset(r, 0, sizeof(*r));
    r->measure = 1;
    r->minx = r->miny = INT64_MAX;
    r->maxx = r->maxy = INT64_MIN;
    int64_t base = round_div_any((int64_t)h->baseline * n * AA_SUB, d);
    aa_outline(r, pt, np, h->size, h->upem, n, d, base);
    if (r->minx > r->maxx) {
        r->w = r->h = 0;
        return 0;
    }
    r->ox = floor_div_any(r->minx, AA_SUB);
    r->oy = floor_div_any(r->miny, AA_SUB);
    r->w = floor_div_any(r->maxx + AA_SUB - 1, AA_SUB) - r->ox;
    r->h = floor_div_any(r->maxy + AA_SUB - 1, AA_SUB) - r->oy;
    return r->w > 4 * AA_MAX_EM || r->h > 4 * AA_MAX_EM ? -1 : 0;
}

GWR_COLD int gwr_tfont_raster_size(const gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, uint32_t *out,
                          uint32_t *scratch)
{
    const gwa_tfont *h = tfont_head(f);
    if (outline == NULL || ((uintptr_t)outline & 3u) != 0 || d == 0 || n < d || (uint64_t)h->size * n > (uint64_t)AA_MAX_EM * d) {
        return -1;
    }
    uint64_t total = (uint64_t)f->glyphs * sizeof(gwa_tfont_glyph), most = 0;
    for (uint32_t i = 0; i < f->glyphs; i++) {
        uint32_t np;
        const gwa_tfont_point *pt = aa_points(f, outline, len, i, &np);
        aa_raster r;
        if (pt == NULL || aa_measure(f, pt, np, n, d, &r) != 0) {
            return -1;
        }
        total += (uint64_t)r.w * r.h;
        most = max64((int64_t)most, (r.w + 1) * r.h * 2 * (int64_t)sizeof(int32_t));
    }
    total = (total + 3u) & ~(uint64_t)3u;
    if (total > 0x7FFFFFFFu || most > 0x7FFFFFFFu) {
        return -1;
    }
    *out = (uint32_t)total;
    *scratch = (uint32_t)most;
    return 0;
}

GWR_COLD int gwr_tfont_raster(gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, void *out, uint32_t out_len,
                     void *scratch, uint32_t scratch_len)
{
    const gwa_tfont *h = tfont_head(f);
    uint32_t table = (uint32_t)f->glyphs * (uint32_t)sizeof(gwa_tfont_glyph), at = table;
    if (out == NULL || ((uintptr_t)out & 3u) != 0 || scratch == NULL || ((uintptr_t)scratch & 3u) != 0 || table > out_len) {
        return -1;
    }
    gwa_tfont_glyph *gt = (gwa_tfont_glyph *)out;
    uint8_t *bytes = (uint8_t *)out;
    int64_t base = round_div_any((int64_t)h->baseline * n * AA_SUB, d);
    for (uint32_t i = 0; i < f->glyphs; i++) {
        uint32_t np;
        const gwa_tfont_point *pt = aa_points(f, outline, len, i, &np);
        aa_raster r;
        if (pt == NULL || aa_measure(f, pt, np, n, d, &r) != 0) {
            return -1;
        }
        gt[i].offset = at;
        gt[i].w = gt[i].h = 0;
        gt[i].x = gt[i].y = 0;
        if (r.w == 0 || r.h == 0) {
            continue;
        }
        uint64_t cells = (uint64_t)(r.w + 1) * (uint64_t)r.h;
        if (cells * 2u * sizeof(int32_t) > scratch_len || at + (uint64_t)r.w * r.h > out_len) {
            return -1;
        }
        r.cover = (int32_t *)scratch;
        r.area = r.cover + cells;
        memset(scratch, 0, (size_t)cells * 2u * sizeof(int32_t));
        r.measure = 0;
        r.ox *= AA_SUB;
        r.oy *= AA_SUB;
        aa_outline(&r, pt, np, h->size, h->upem, n, d, base);
        /* 逐行累加出覆盖率（0..255），同时找不为 0 的像素的外框（和 aafont.go 的 trimAlpha 一样） */
        uint8_t *a = bytes + at;
        int64_t x0 = r.w, y0 = r.h, x1 = -1, y1 = -1;
        for (int64_t y = 0; y < r.h; y++) {
            int64_t acc = 0;
            for (int64_t x = 0; x < r.w; x++) {
                int64_t c = y * (r.w + 1) + x, v = abs64(2 * AA_SUB * (acc + r.cover[c]) - r.area[c]);
                acc += r.cover[c];
                uint8_t q = (uint8_t)((min64(v, AA_FULL) * 255 + AA_FULL / 2) / AA_FULL);
                a[y * r.w + x] = q;
                if (q != 0) {
                    x0 = min64(x0, x);
                    x1 = max64(x1, x);
                    y0 = min64(y0, y);
                    y1 = max64(y1, y);
                }
            }
        }
        if (x1 < 0) {
            continue;
        }
        /* 裁到外框：一行一行往前挪（目标总在源的前面或同一处） */
        int64_t tw = x1 - x0 + 1, th = y1 - y0 + 1;
        for (int64_t y = 0; y < th; y++) {
            memmove(a + y * tw, a + (y0 + y) * r.w + x0, (size_t)tw);
        }
        gt[i].w = (uint16_t)tw;
        gt[i].h = (uint16_t)th;
        gt[i].x = (int16_t)(r.ox / AA_SUB + x0);
        gt[i].y = (int16_t)(r.oy / AA_SUB + y0);
        at += (uint32_t)(tw * th);
    }
    if (tfont_check_block(f, out, out_len) != 0) {
        return -1;
    }
    f->hd = (const uint8_t *)out;
    f->hd_len = out_len;
    f->hd_n = (uint16_t)n;
    f->hd_d = (uint16_t)d;
    return 0;
}
#endif

/* 按码位二分查找字符的下标；没有时返回 -1。 */
static int32_t tfont_find(const gwr_tfont *f, uint32_t code)
{
    const gwa_tfont_char *t = tfont_chars(f);
    uint32_t lo = 0, hi = f->glyphs;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2u;
        if (t[mid].code < code) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < f->glyphs && t[lo].code == code ? (int32_t)lo : -1;
}

/* 16.16 的逻辑坐标乘倍数后四舍五入成物理像素。 */
/* 16.16 的逻辑坐标换成物理像素，四舍五入（倍数可以是小数）。 */
static int64_t tfont_px(const gwr_canvas *c, int64_t v)
{
    int64_t p = v * c->snum;
    return ((c->sden == 1u ? p : floor_div(p, c->sden)) + 32768) >> 16; /* 32 位 CPU 上 64 位除法要调库函数 */
}

/* 物理像素的矩形 [x0, x1) × [y0, y1) 全覆盖地画成 v（裁剪后）。 */
static void tfont_fill(gwr_canvas *c, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint32_t v)
{
    x0 = max64(x0, c->clip_x0);
    y0 = max64(y0, c->clip_y0);
    x1 = min64(x1, c->clip_x1);
    y1 = min64(y1, c->clip_y1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0), pixel_weight(c));
    for (int64_t y = y0; y < y1; y++) {
        for (int64_t x = x0; x < x1; x++) {
            put_cov(c, y * c->width + x, 256u, v);
        }
    }
}

/* 一个字形：位图 w × h（每个像素放大成 k × k 块），左上角在物理像素 (x0, y0)。r 大于 0 时画描边：
 * 每个像素取 r 以内（dx² + dy² ≤ r² + r）覆盖率的最大值。 */
static void tfont_glyph(gwr_canvas *c, const uint8_t *bits, int64_t w, int64_t h, int64_t k, int64_t x0, int64_t y0,
                        int64_t r, uint32_t v)
{
    int64_t W = w * k, H = h * k;
    int64_t cx0 = max64(x0 - r, c->clip_x0), cy0 = max64(y0 - r, c->clip_y0);
    int64_t cx1 = min64(x0 + W + r, c->clip_x1), cy1 = min64(y0 + H + r, c->clip_y1);
    if (cx0 >= cx1 || cy0 >= cy1 || w == 0 || h == 0) {
        return;
    }
    charge(c, (uint64_t)(cx1 - cx0) * (uint64_t)(cy1 - cy0), (c->costs->tfont_k * pixel_weight(c) + c->costs->tfont_a) * (uint32_t)(2 * r + 1) * (r > 0 ? c->costs->tfont_outline : 1u));
    if (r == 0) {
        /* 不描边：每行按混合方式展开写（和逐像素 put_cov 相同），倍数为 1 时按下标直接取 */
        uint32_t a = c->blend_weight;
        /* 循环变量用本机字长：32 位 CPU 上 64 位的下标和除法很贵（除法要调库函数）。字形的行按每 k 行进一行累加，
         * 不逐行做除法（写成 k == 1 时不除也没用：编译器会把它并回除以 k）。 */
        intptr_t n = (intptr_t)(cx1 - cx0), u0 = (intptr_t)(cx0 - x0), kk = (intptr_t)k, sub = (intptr_t)(cy0 - y0) % kk;
        const uint8_t *row = bits + (intptr_t)(cy0 - y0) / kk * w;
        for (int64_t py = cy0; py < cy1; py++) {
            intptr_t i = (intptr_t)(py * c->width + cx0), done = 0;
#ifdef GWR_NEON
            if (WIDE(c) && kk == 1) {
                done = (intptr_t)neon_glyph((uint32_t *)c->pixels + i, row + u0, n, v, c->blend, a);
            }
#endif
#define GLYPH_RUN(T, W, M)                                                                                             \
    {                                                                                                                  \
        T *d = (T *)c->pixels + i;                                                                                     \
        if (kk == 1) {                                                                                                 \
            const uint8_t *src = row + u0;                                                                             \
            for (intptr_t q = done; q < n; q++) {                                                                         \
                uint32_t cov = src[q];                                                                                 \
                if (cov != 0) {                                                                                        \
                    d[q] = (T)blend_cov(W, M, a, cov + (cov >> 7), d[q], v);                                           \
                }                                                                                                      \
            }                                                                                                          \
        } else {                                                                                                       \
            for (intptr_t q = 0; q < n; q++) {                                                                         \
                uint32_t cov = row[(u0 + q) / kk];                                                                     \
                if (cov != 0) {                                                                                        \
                    d[q] = (T)blend_cov(W, M, a, cov + (cov >> 7), d[q], v);                                           \
                }                                                                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }
            DISPATCH(GLYPH_RUN)
#undef GLYPH_RUN
            if (++sub == kk) {
                sub = 0;
                row += w;
            }
        }
        return;
    }
    /* 描边：第 dy 行取 |dx| ≤ hw[dy] 的那一段（即 dx² + dy² ≤ r² + r），先算好每行的半宽 */
    int64_t hw[17];
    for (int64_t dy = -r; dy <= r; dy++) {
        int64_t m = 0;
        while ((m + 1) * (m + 1) + dy * dy <= r * r + r) {
            m++;
        }
        hw[dy + r] = m;
    }
    for (int64_t py = cy0; py < cy1; py++) {
        for (int64_t px = cx0; px < cx1; px++) {
            uint32_t cov = 0;
            for (int64_t dy = -r; dy <= r && cov < 255u; dy++) {
                int64_t u = py + dy - y0;
                if (u < 0 || u >= H) {
                    continue;
                }
                const uint8_t *row = bits + (u / k) * w;
                int64_t t0 = max64(px - hw[dy + r] - x0, 0), t1 = min64(px + hw[dy + r] - x0, W - 1);
                for (int64_t t = t0; t <= t1; t++) {
                    uint32_t q = k == 1 ? row[t] : row[t / k];
                    cov = q > cov ? q : cov;
                }
            }
            if (cov != 0) {
                put_cov(c, py * c->width + px, cov + (cov >> 7), v);
            }
        }
    }
}

/* 把文字整个画一遍：(x, y) 是第一行行顶的左端（16.16 的逻辑坐标，已加原点），r 是描边的物理像素（0 不描边）。 */
static void tfont_pass(gwr_canvas *c, const gwr_tfont *f, const char *text, int64_t x, int64_t y, int64_t r, uint32_t v)
{
    /* 倍数是 1：1 倍的字形；倍数大于 1：按这个倍数现画的那一份（hd），没有时把 1 倍的放大（整数倍）或者 1:1 画（小数倍） */
    uint32_t s = c->sden == 1u ? c->snum : 1u;
    int64_t k = 1;
    const uint8_t *block = f->block;
    if (c->snum > c->sden && f->hd != NULL && (uint32_t)f->hd_n * c->sden == (uint32_t)c->snum * f->hd_d) {
        block = f->hd;
    } else if (c->snum > c->sden) {
        k = (int64_t)s;
    }
    const gwa_tfont_glyph *gt = (const gwa_tfont_glyph *)(const void *)block;
    const gwa_tfont_char *cs = tfont_chars(f);
    int64_t pen = x, top = y, line = (int64_t)f->line * 65536;
    while (*text != '\0') {
        uint32_t code = gwr_utf8_next(&text);
        if (code == '\n') {
            pen = x;
            top += line;
            continue;
        }
        int32_t i = tfont_find(f, code);
        if (i < 0) {
            /* 没有的字符：宽 missing − 1、上下各留一个逻辑像素的空心框，框线一个逻辑像素宽 */
            if (r == 0) {
                int64_t bx0 = tfont_px(c, pen), bx1 = tfont_px(c, pen + f->missing - 65536);
                int64_t by0 = tfont_px(c, top + 65536), by1 = tfont_px(c, top + line - 65536);
                int64_t t = max64(1, (int64_t)((c->snum * 2u + c->sden) / (2u * c->sden))); /* 框线一个逻辑像素宽 */
                if (bx1 - bx0 >= 2 * t && by1 - by0 >= 2 * t) {
                    tfont_fill(c, bx0, by0, bx1, by0 + t, v);
                    tfont_fill(c, bx0, by1 - t, bx1, by1, v);
                    tfont_fill(c, bx0, by0 + t, bx0 + t, by1 - t, v);
                    tfont_fill(c, bx1 - t, by0 + t, bx1, by1 - t, v);
                }
            }
            pen += f->missing;
            continue;
        }
        if (block != NULL) {
            const gwa_tfont_glyph *gl = &gt[i];
            tfont_glyph(c, block + gl->offset, gl->w, gl->h, k, tfont_px(c, pen) + gl->x * k, tfont_px(c, top) + gl->y * k,
                        r, v);
        }
        pen += cs[i].advance;
    }
}

void gwr_draw_text_tfont(gwr_canvas *c, const gwr_tfont *f, const char *text, const gw_text_draw *d)
{
    call_cost(c);
    if (f == NULL || text == NULL || d == NULL || d->size < sizeof(gw_text_draw)) {
        return;
    }
    int64_t x = (int64_t)d->x + (int64_t)c->origin_x * 65536, y = (int64_t)d->y + (int64_t)c->origin_y * 65536;
    int64_t r = 0;
    if (d->flags & GW_TEXT_OUTLINE) {
        int64_t w = d->outline_width > 0 ? d->outline_width : 65536;
        r = max64(1, min64(8, tfont_px(c, w)));
    }
    if (d->flags & GW_TEXT_SHADOW) {
        int64_t sx = d->shadow_x, sy = d->shadow_y;
        if (sx == 0 && sy == 0) {
            sx = sy = 65536;
        }
        uint32_t v = gwr_native(c, d->shadow);
        if (r > 0) {
            tfont_pass(c, f, text, x + sx, y + sy, r, v);
        }
        tfont_pass(c, f, text, x + sx, y + sy, 0, v);
    }
    if (r > 0) {
        tfont_pass(c, f, text, x, y, r, gwr_native(c, d->outline));
    }
    tfont_pass(c, f, text, x, y, 0, gwr_native(c, d->color));
}

gw_fixed gwr_text_width_tfont(const gwr_tfont *f, const char *text)
{
    int64_t widest = 0, w = 0;
    while (f != NULL && text != NULL && *text != '\0') {
        uint32_t code = gwr_utf8_next(&text);
        if (code == '\n') {
            w = 0;
            continue;
        }
        int32_t i = tfont_find(f, code);
        w += i >= 0 ? tfont_chars(f)[i].advance : f->missing;
        widest = max64(widest, w);
    }
    return (gw_fixed)min64(widest, INT32_MAX);
}
