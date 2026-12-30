#include "gw_render.h"

#include "gw/gw_math.h"
#include "gw/gwa.h"
#include "gw_font.h"

#include <string.h>

/* Functions that are only called while assets are loaded: the compiler optimizes them for size as cold code, and the
 * G&W linker script leaves them in flash, so that ITCM holds only the drawing code that runs every frame. */
#if defined(__GNUC__)
#define GWR_COLD __attribute__((cold))
#else
#define GWR_COLD
#endif

static gw_color rgb(uint32_t r, uint32_t g, uint32_t b)
{
    return (gw_color)(r << 16 | g << 8 | b);
}

/* Canvas of the modern profile (4 bytes per pixel). The G&W firmware has only the classic profile; there this
 * compiles to the constant 0 and the code for the modern profile is removed completely. */
#ifdef GWR_RGB565_ONLY
#define WIDE(c) ((void)(c), 0)
#else
#define WIDE(c) ((c)->bpp == 4u)
#endif

/* The canvas only counts the draw cost and writes no pixels (gwr_canvas.dry). */
#ifdef GWR_RGB565_ONLY
#define DRY(c) 0
#else
#define DRY(c) ((c)->dry != 0)
#endif

/* The canvas hands over primitives instead of writing pixels (gwr_sink). */
#ifdef GWR_RGB565_ONLY
#define SINK(c) 0
#else
#define SINK(c) ((c)->sink != NULL)
static gwr_prim prim(const gwr_canvas *c, uint32_t kind, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
    gwr_prim p;
    memset(&p, 0, sizeof(p));
    p.kind = kind;
    p.x0 = (int32_t)x0;
    p.y0 = (int32_t)y0;
    p.x1 = (int32_t)x1;
    p.y1 = (int32_t)y1;
    p.blend = c->blend;
    p.weight = c->blend == GW_BLEND_NONE ? 256u : c->blend_weight;
    return p;
}
/* A block of a true-color image drawn by one of the original drawing functions: the pixels may be a canvas of which only
 * the sink has the newest ones, so it is not drawn into the scratch area. c is the stand-in canvas of the logical size, all
 * coordinates are logical, m is in 16.16. */
static void put_logical(const gwr_canvas *c, const gwr_image *img, uint32_t frame, const int32_t block[4], const int64_t range[4],
                        int64_t x, int64_t y, int32_t ox, int32_t oy, const int64_t m[4], uint32_t flags, uint32_t tint)
{
    const gwr_canvas *w = c->whole;
    const float F = 1.0f / 65536.0f;
    gwr_prim p = prim(w, GWR_PRIM_IMAGE, gwr_px(w, range[0]), gwr_px(w, range[1]), gwr_px(w, range[2]), gwr_px(w, range[3]));
    p.color = tint;
    p.u.image.img = img;
    p.u.image.pixels = img->pixels + (size_t)frame * img->width * img->height * img->colors;
    p.u.image.frame = frame;
    p.u.image.flags = flags;
    p.u.image.sx = block[0];
    p.u.image.sy = block[1];
    p.u.image.sw = block[2];
    p.u.image.sh = block[3];
    p.u.image.x = (float)x;
    p.u.image.y = (float)y;
    p.u.image.ox = (float)ox;
    p.u.image.oy = (float)oy;
    p.u.image.logical = 1;
    p.u.image.m00 = (float)m[0] * F;
    p.u.image.m01 = (float)m[1] * F;
    p.u.image.m10 = (float)m[2] * F;
    p.u.image.m11 = (float)m[3] * F;
    w->sink->put(w->sink, w, &p);
}
static void put_fill(const gwr_canvas *c, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint32_t v)
{
    gwr_prim p = prim(c, GWR_PRIM_FILL, x0, y0, x1, y1);
    p.color = v;
    c->sink->put(c->sink, c, &p);
}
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

/* Native value of color i of a palette (that of the canvas or an image's own): the entries have the same size as the
 * pixels of the canvas. */
static inline uint32_t pal_get(const gwr_canvas *c, const void *pal, uint32_t i)
{
    return WIDE(c) ? ((const uint32_t *)pal)[i] : ((const uint16_t *)pal)[i];
}

GWR_COLD void gwr_default_palette(gw_color out[256])
{
    /* The same as the color constants in gw.h and the palette of gw pack. */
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

/* The sets of weights: for the meaning of the fields see "Draw cost" in gw_render.h. */
const gwr_costs gwr_costs_table[2] = {
    /* GWR_COSTS_STD: from measurements on the RG34XX */
    {.call = 32, .clear_div = 4, .fill = {1, 1, 1, 1}, .px = {1, 3, 3, 3}, .blit_k = 1, .xform_k = 2, .dot_k = 1, .font_k = 1, .grad_k = 2,
     .tile_k = 1, .tile_row = 8, .shape_px = 4, .shape_grad = 2, .shape_feather = 2, .shape_stroke = 2, .hd_k = 2,
     .hd_smooth = {7, 12}, .hd_copy_div = 4, .hd_copy = 1, .hd_copy_rgba = 2, .hd_light_div = 2, .blur = 12, .tfont_k = 2, .tfont_outline = 1},
    /* GWR_COSTS_GNW: from measurements with gnwcal on the G&W; 1 unit is about 2.3 cycles */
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
#ifndef GWR_RGB565_ONLY
    c->dry = 0;
    c->sink = NULL;
    c->whole = NULL;
#endif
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
        /* The number of colors (1 byte), the size of each color (1 byte, body[1]: 2 or 4, see gwa.h) and 2 reserved
         * bytes, followed by the colors. */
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

/* The palette for drawing an image: pal_get(c, pal, v) is the native value of index v. An image with its own palette
 * has only the indices 1..colors; greater ones are not drawn (limit).
 * The image's own palette starts at offset 16 of the asset data, aligned to 4 bytes. The size of its entries is
 * stored at offset 13 (see gwa.h) and has to be the same as for the canvas; if it is not (the profile of the game
 * package does not match that of the device), nothing is drawn. */
static const void *image_palette(const gwr_canvas *c, const gwr_image *img, uint32_t *limit)
{
    if (img->colors == 0 || img->first_char == 0) { /* for true-color images colors is the number of bytes per pixel,
                                                     * and there is no palette */
        *limit = 255;
        return WIDE(c) ? (const void *)c->palette.p32 : (const void *)c->palette.p16;
    }
    const uint8_t *pal = img->pixels - (uint32_t)c->bpp * img->colors;
    if (pal[-3] != c->bpp) {
        *limit = 0;
        return pal;
    }
    *limit = img->colors;
    /* Indices start at 1: move back by one entry, so that pal_get(c, p, v) can use index v directly. */
    return pal - c->bpp;
}


static int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }
static int64_t min64(int64_t a, int64_t b) { return a < b ? a : b; }

/* Add the drawing origin to a coordinate and limit the result to +-2^29: anything that far away is off the screen
 * anyway, and with the limit later additions and subtractions cannot overflow. */
#define COORD_MAX (1 << 29)
static int32_t shift(int32_t v, int32_t origin)
{
    return (int32_t)max64(-COORD_MAX, min64(COORD_MAX, (int64_t)v + origin));
}

/* ---- Blending (formulas at set_blend in gw_api.h) ----
 * Classic profile: a color is spread out to the form 0x07E0F81F (G in the high 16 bits), which leaves 5 bits of room
 * for each of the three components, so one multiplication does them all.
 * Modern profile: red and blue in 0x00FF00FF and green in 0x0000FF00 are multiplied once each; the weight is at most
 * 256, so nothing overflows. */
#define SPREAD 0x07E0F81Fu
static inline uint32_t spread(uint32_t c) { return (c | (c << 16)) & SPREAD; }

#if defined(__GNUC__)
#define ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define ALWAYS_INLINE inline
#endif

/* Blend one pixel with blend mode mode and weight a; wide means the modern profile. In the specialized loops below
 * wide and mode are constants, so only one of the algorithms is left. */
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
        /* Red and blue in 0x00FF00FF and green in 0x0000FF00 are computed together (SWAR): the intermediate result of
         * each channel is at most 255 * 256 and does not run into the next channel, so the result is the same as
         * computing channel by channel. */
        if (mode == GW_BLEND_MULTIPLY) { /* per channel (((d*(s + 1)) >> 8)*a + d*(256 - a)) >> 8 */
            uint32_t mr = (((dst >> 16) & 255u) * (((src >> 16) & 255u) + 1u)) >> 8;
            uint32_t mg = (((dst >> 8) & 255u) * (((src >> 8) & 255u) + 1u)) >> 8;
            uint32_t mb = ((dst & 255u) * ((src & 255u) + 1u)) >> 8;
            uint32_t rb = (((mr << 16 | mb) * a + (dst & 0xFF00FFu) * na) >> 8) & 0xFF00FFu;
            uint32_t g = (((mg << 8) * a + (dst & 0xFF00u) * na) >> 8) & 0xFF00u;
            return rb | g;
        }
        /* Brighten: per channel d + ((s*a) >> 8), limited to 255 (the carry bit is extended to a mask
         * of the whole channel) */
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

#ifndef GWR_RGB565_ONLY
/* ---- Lit images (gw_light in gw_api.h) ----
 * Everything is in units of 1/127. For each light: k is how directly the light falls on the surface; the light added is
 * the color of the picture times the sum of k times the color of the light, and highlights add the color of the light
 * itself. */
typedef struct lit_light {
    int32_t point;         /* a lamp whose direction and distance are worked out at each pixel */
    int32_t x, y, h, inv;  /* the lamp: physical pixels, height in 1/127 of the radius, 127 * 4096 / radius */
    int32_t l[3], s[3];    /* a direction: to the light, and halfway between the light and the player */
    int32_t c[3];          /* blue, green, red */
    uint8_t w[128];        /* a lamp: by (u * u + v * v) >> 7, how far away it is on the picture: the falloff divided by
                            * the distance to the lamp, so that the direction to it counts as 127 long */
} lit_light;

typedef struct lit_job {
    const gwr_image *map;
    const uint32_t *normal; /* start of the frame */
    int turned;             /* the normals have to be turned with the image: */
    int32_t m[4];           /* target x = m[0] * nx + m[1] * ny, y = m[2] * nx + m[3] * ny, in 1/65536 */
    int alpha;              /* the normal map has alpha */
    uint32_t count;
    uint64_t area;          /* pixels to work out, added up over the lights: a lamp only counts where it reaches */
    lit_light light[GW_LIGHTS_MAX];
} lit_job;

#define LIT_CHUNK 64 /* pixels lit at a time */
#define LIT_FAR 116  /* w is 0 from here on */

static ALWAYS_INLINE int32_t lit_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
#endif

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(GWR_RGB565_ONLY) && !defined(GWR_NO_SIMD)
#define GWR_NEON
#include "gw_render_neon.h"
#endif

/* ---- Writing a row of pixels (the inner loops of drawing) ----
 * Within one drawing operation the pixel format of the canvas and the blend mode do not change, so the loop is
 * expanded into 8 versions (on the G&W only the 4 of the classic profile), in which both are constants. This avoids
 * testing them for every pixel and reading the fields of the canvas again after every pixel written. The result is
 * exactly the same as calling blend_px pixel by pixel.
 * BODY(T, W, M): T is the pixel type, W whether it is the modern profile, M the blend mode. */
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

/* Write the n pixels starting at pixel i with the same native value v. */
static void row_fill(gwr_canvas *c, int64_t i, int64_t n, uint32_t v)
{
    if (DRY(c)) {
        return;
    }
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

/* A run of indexed pixels: writes n pixels starting at d, reading from src and advancing by step bytes each time.
 * Only indices v with v - 1 < limit are drawn (0 is transparent), in color v of the palette pal, or all in tint if
 * tinted; a is the blend weight. limit must not be 0 (the caller excludes that first).
 * In groups of four: first the four source pixels and their colors are all read, then they are written depending on
 * whether they are transparent. Reason: on in-order cores (Cortex-A53, M7), "read source pixel -> look up palette ->
 * write" waits for each step one after the other, while four reads that do not depend on each other can overlap. A
 * transparent pixel looks up color 1 (which is always in the palette) and is not written. The result is the same as
 * handling them one by one. */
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

/* Draw n indexed pixels starting at pixel i (INDEX_RUN). */
static void row_index(gwr_canvas *c, int64_t i, const uint8_t *src, int32_t step, int64_t n, const void *pal,
                      uint32_t limit, int tinted, uint32_t tint)
{
    if (limit == 0 || DRY(c)) {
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

/* Count draw cost (see gw_render.h): pixels times weight, limited to UINT32_MAX. */
static void charge(gwr_canvas *c, uint64_t pixels, uint32_t weight)
{
    uint64_t v = (uint64_t)c->cost + pixels * weight;
    c->cost = v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

/* Weight of each pixel with the current blend mode. */
static uint32_t pixel_weight(const gwr_canvas *c)
{
    return c->costs->px[c->blend & 3u];
}

/* Fixed cost of one drawing call. */
static void call_cost(gwr_canvas *c)
{
    charge(c, c->costs->call, 1);
}

/* Record the range [x0, x1) x [y0, y1) that one drawing operation has drawn (already clipped): from it the scratch
 * area enlarges only what was drawn. */
static inline void touch(gwr_canvas *c, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
    c->dirty_x0 = (int32_t)min64(c->dirty_x0, x0);
    c->dirty_y0 = (int32_t)min64(c->dirty_y0, y0);
    c->dirty_x1 = (int32_t)max64(c->dirty_x1, x1);
    c->dirty_y1 = (int32_t)max64(c->dirty_y1, y1);
}

/* Draw [x0, x1) of row y in the native value v: clipped to the clip rectangle and written with the current blend
 * mode. The drawing origin has already been added to the coordinates. */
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

/* ---- The original drawing functions on targets with a scale greater than 1 (gwr_canvas in gw_render.h) ----
 * stage_begin makes a stand-in canvas of the logical size with scale 1: its pixels are the scratch area, it
 * overwrites directly (blending is left until enlarging), and the rest of the state is copied. The original drawing
 * function draws into the stand-in. stage_end enlarges the range that was drawn block by block, writes it to the
 * physical pixels with the blend mode of the target, and makes the scratch area empty again. */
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
    p->sink = NULL;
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
    if (DRY(c) || p->dirty_x0 >= p->dirty_x1 || p->dirty_y0 >= p->dirty_y1) {
        return;
    }
    int32_t lw = p->width;
    if (SINK(c)) {
        int32_t x = p->dirty_x0, y = p->dirty_y0, w = p->dirty_x1 - x, h = p->dirty_y1 - y;
        gwr_prim q = prim(c, GWR_PRIM_BLOCK, gwr_px(c, x), gwr_px(c, y), gwr_px(c, x + w), gwr_px(c, y + h));
        q.u.block.pixels = c->stage + (int64_t)y * lw + x;
        q.u.block.stride = lw;
        q.u.block.x = x;
        q.u.block.y = y;
        q.u.block.w = w;
        q.u.block.h = h;
        c->sink->put(c->sink, c, &q);
        for (int32_t k = 0; k < h; k++) {
            memset(c->stage + (int64_t)(y + k) * lw + x, 0xFF, (size_t)w * 4u); /* GWR_STAGE_EMPTY */
        }
        return;
    }
    if (c->sden > 1u) {
        /* Fractional scale: the logical pixel (x, y) is enlarged to the block [px(x), px(x + 1)) x [px(y),
         * px(y + 1)); some blocks are one pixel wider than others, with no gaps between neighbors */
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

/* Used at the start of the original drawing functions: if the scale of the target is greater than 1, draws
 * call (which calls the function itself again with the stand-in p_ as the canvas) into the scratch area,
 * enlarges it, and returns. */
#define STAGED(call)                                                                                                   \
    do {                                                                                                               \
        if (c->scale > 1u || SINK(c)) {                                                                                \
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
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        gwr_prim p = prim(c, GWR_PRIM_FILL, 0, 0, c->width, c->height);
        p.blend = GW_BLEND_NONE;
        p.weight = 256;
        p.color = v;
        c->sink->put(c->sink, c, &p);
        return;
    }
#endif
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
    if (c->scale > 1u || SINK(c)) {
        /* With a scale greater than 1 the scratch area is not needed: the clip rectangle lies on the borders of
         * logical pixels, so the logical rectangle is clipped first, then converted to physical pixels and written
         * directly row by row with the blend mode.
         * The picture is byte-identical to going through the scratch area and enlarging it, and the draw cost is
         * counted in the same way: one call, plus the number of logical pixels times the square of the scale (no
         * blending in the scratch area, weight 1). */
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
#ifndef GWR_RGB565_ONLY
        if (SINK(c)) {
            if (!DRY(c)) {
                put_fill(c, px0, gwr_px(c, y0), px1, gwr_px(c, y1), v);
            }
            return;
        }
#endif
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

/* Division rounded towards negative infinity, b > 0. */
static int64_t floor_div(int64_t a, int64_t b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* a / b for a >= 0 and b > 0: uses a 32-bit division when both fit in 32 bits (one instruction on a 32-bit CPU, while
 * 64 bits need a library call). */
static inline int64_t udiv(int64_t a, int64_t b)
{
    return a <= (int64_t)UINT32_MAX && b <= (int64_t)UINT32_MAX ? (int64_t)((uint32_t)a / (uint32_t)b) : a / b;
}

/* Line segment; both end points are drawn. One pixel is drawn for each step in the direction that changes more: after
 * i steps, the position in the other direction is start + floor((2*i*d + n) / (2*n)) (n is the total number of steps,
 * d the total change in the other direction), which is rounding to the nearest value.
 * The formula can start at any step, so only the part inside the clip rectangle is visited. */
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
    /* Main direction m (the one that is stepped along), secondary direction s. */
    int64_t m0 = steep ? y0 : x0, s0 = steep ? x0 : y0;
    int64_t n = steep ? ady : adx, d = steep ? dx : dy, dir = (steep ? dy : dx) < 0 ? -1 : 1;
    int64_t lo = steep ? c->clip_y0 : c->clip_x0, hi = steep ? c->clip_y1 : c->clip_x1;
    if (n == 0) {
        span(c, y0, x0, x0 + 1, color);
        return;
    }
    /* The range of i for which the coordinate m0 + dir*i in the main direction lies in [lo, hi). */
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
    /* The secondary direction is updated step by step: sv and acc are s0 + floor((2*i*d + n) / 2n) and its remainder
     * (0 <= acc < 2n); since |2d| <= 2n, each step moves it by at most one. The index of the pixel is updated along
     * with it (unsigned wraparound; inside the clip rectangle it is the real index). sv is monotonic, so the drawn
     * steps form one continuous part, and the drawn range and the draw cost are recorded once at the end from the first
     * and the last step (the same as calling span pixel by pixel). Without blending, pixels are written directly. */
    int64_t den = 2 * n, acc = 2 * i0 * d + n, q = floor_div(acc, den), step = 2 * d, sv = s0 + q;
    int64_t slo = steep ? c->clip_x0 : c->clip_y0, shi = steep ? c->clip_x1 : c->clip_y1, first = -1, last = -1, fs = 0, ls = 0;
    uintptr_t w = (uintptr_t)c->width, m = (uintptr_t)(m0 + dir * i0);
    uintptr_t idx = steep ? m * w + (uintptr_t)sv : (uintptr_t)sv * w + m;
    uintptr_t mstep = steep ? (uintptr_t)dir * w : (uintptr_t)dir, sstep = steep ? 1u : w;
    int direct = c->blend == GW_BLEND_NONE && !DRY(c), wide = WIDE(c); /* row_fill skips a dry canvas */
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

/* Circle: the pixel (dx, dy) (relative to the center) is inside the circle if dx^2 + dy^2 <= r^2 + r. The half width
 * of row dy is the largest dx that satisfies this, or -1 if the row is outside the circle. */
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
        charge(c, (uint64_t)(y1 - y0 + 1), c->costs->circle_row); /* each row takes a square root for its half width */
    }
    for (int64_t y = y0; y <= y1; y++) {
        int64_t dy = y < cy ? cy - y : y - cy;
        int64_t w = half_width(r, dy);
        if (fill) {
            span(c, y, cx - w, cx + w + 1, color);
            continue;
        }
        /* Circumference: the pixels inside the circle that have a neighbor outside it on the left, right, top or
         * bottom. In this row they go from the half width inwards until just beyond the half width of the next row
         * (the one farther from the center). */
        int64_t inner = min64(half_width(r, dy + 1) + 1, w);
        if (inner <= 0) {
            span(c, y, cx - w, cx + w + 1, color);
        } else {
            span(c, y, cx - w, cx - inner + 1, color);
            span(c, y, cx + inner, cx + w + 1, color);
        }
    }
}

/* Triangle: a pixel is drawn if its center is inside the triangle. A pixel exactly on an edge is assigned by the
 * top-left rule (left and top edges count as inside), so two triangles that share an edge draw no pixel twice and
 * miss none. The vertices can be in any order. */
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
    if (area < 0) { /* make it clockwise on the screen (the area is positive with y pointing down) */
        int64_t t = x[1];
        x[1] = x[2];
        x[2] = t;
        t = y[1];
        y[1] = y[2];
        y[2] = t;
    }
    int64_t minx = max64(min64(x[0], min64(x[1], x[2])), c->clip_x0), maxx = min64(max64(x[0], max64(x[1], x[2])), c->clip_x1 - 1);
    int64_t miny = max64(min64(y[0], min64(y[1], y[2])), c->clip_y0), maxy = min64(max64(y[0], max64(y[1], y[2])), c->clip_y1 - 1);
    /* Edge functions of the three edges (times 2, evaluated at pixel centers): E = (py - y0)*dx - (px - x0)*dy,
     * positive on the inner side.
     * Top-left rule: pixels on left edges (dy < 0, going up) and top edges (dy == 0 and dx > 0) count as inside; for
     * all other edges E has to be strictly positive. */
    int64_t ex[3], ey[3], bias[3], e0[3];
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        int64_t dx = x[j] - x[i], dy = y[j] - y[i];
        ex[i] = -2 * dy; /* change of E when px increases by 1 */
        ey[i] = 2 * dx;  /* change of E when py increases by 1 */
        bias[i] = (dy < 0 || (dy == 0 && dx > 0)) ? 0 : 1;
        e0[i] = (2 * miny + 1 - 2 * y[i]) * dx - (2 * minx + 1 - 2 * x[i]) * dy;
    }
    /* In one row, the condition e0 + ex*k >= bias for pixel minx + k to be on the inner side of edge i is a range
     * of k that is open on one side; the intersection of the three is what this row draws. That takes one
     * division per edge and row instead of testing pixel by pixel (32-bit division for small numbers, one
     * instruction on a 32-bit CPU). */
    if (miny <= maxy && minx <= maxx) {
        charge(c, (uint64_t)(maxy - miny + 1), c->costs->tri_row); /* each row takes one division for
                                                                    * each of the three edges */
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
            /* b > 0: k >= ceil(-a / b); b < 0: k <= floor(a / -b) */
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
    /* Stored as native values, with entries of the same size as the pixels of the canvas (pal_get reads them
     * according to the canvas). */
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

/* Native value of pixel i of a true-color image; *key returns whether it is GW_COLOR_KEY. A 4-byte source is
 * 0x00RRGGBB (a canvas of the modern profile or gw_color values from the game) and is truncated to RGB565 on a canvas
 * of the classic profile; a 2-byte source is RGB565 and occurs only on canvases of the classic profile. */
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

/* Draw n pixels of a true-color image starting at pixel i: the source starts at its pixel p and advances by step
 * pixels each time. When keyed, GW_COLOR_KEY is transparent; when tinted, all opaque pixels are drawn in tint. Each
 * pixel has the same value as from rgb_get. */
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

/* A block of a true-color image: GW_DRAW_KEYED in flags makes GW_COLOR_KEY transparent, GW_DRAW_TINT draws all opaque
 * pixels in tint (a native value). */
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
            /* The same format as the canvas (a canvas drawn onto a canvas): copy whole rows. */
            memcpy((uint8_t *)c->pixels + (row + x0) * c->bpp, img->pixels + (size_t)p * c->bpp, (size_t)(x1 - x0) * c->bpp);
            continue;
        }
        row_rgb(c, row + x0, img, p, step, x1 - x0, keyed, tinted, tint);
    }
}

/* Draw the block [sx, sx + sw) x [sy, sy + sh) of a frame with its top left corner at (x, y) (the
 * drawing origin has already been added), not scaled or rotated.
 * flags: GW_FLIP_X / GW_FLIP_Y flip within the block; GW_DRAW_TINT draws all nonzero pixels in
 * tint (a native value). */
static void blit(gwr_canvas *c, const gwr_image *img, uint32_t frame, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
                 int64_t x, int64_t y, uint32_t flags, uint32_t tint)
{
    int32_t x0 = (int32_t)max64(x, c->clip_x0), x1 = (int32_t)min64(x + sw, c->clip_x1);
    int32_t y0 = (int32_t)max64(y, c->clip_y0), y1 = (int32_t)min64(y + sh, c->clip_y1);
    if (x0 >= x1 || y0 >= y1 || (img->first_char == 0 && img->colors == GWR_RGBA)) { /* images with alpha are not
                                                                                      * drawn as tiles or fonts */
        return;
    }
    touch(c, x0, y0, x1, y1);
    const gwr_costs *k = c->costs;
    charge(c, (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0), k->blit_k * pixel_weight(c) + k->blit_a);
    charge(c, (uint64_t)(y1 - y0), k->blit_row);
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        const int64_t one[4] = {65536, 0, 0, 65536};
        put_logical(c, img, frame, (const int32_t[4]){sx, sy, sw, sh}, (const int64_t[4]){x0, y0, x1, y1}, x, y, 0, 0, one, flags, tint);
        return;
    }
#endif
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
    /* Dispatch once on the pixel format and the blend mode, with the loop over the rows inside. */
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
    if (img != NULL && img->first_char == 0 && img->colors == GWR_RGBA) { /* images with alpha are only drawn by
                                                                           * sampling at physical pixels */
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

/* Limits of scaling: below 1/256 nothing is drawn, above 256 it counts as 256. */
#define SCALE_MIN 256
#define SCALE_MAX (256 * 65536)

/* The original draw_image_ex: samples once for each target pixel, the nearest pixel. */
static void image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *d)
{
    call_cost(c);
    if (img == NULL || d == NULL || frame >= img->frames || d->size < GW_IMAGE_DRAW_LEAST) {
        return;
    }
    /* The block to draw: intersected with the whole frame. */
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
    /* The origin relative to the block that is left (it moves along when the top left corner of src is cut off by the
     * border of the frame). */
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
    /* The range of target pixels: transform the four corners of the block to the screen (16.16) and take the bounding
     * box, widened by 1 pixel; the sampling below decides what is really drawn. */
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
    if (DRY(c)) {
        return; /* xform_drawn is 0 in the weights that dry canvases are used with */
    }
    uint64_t inside = 0; /* pixels whose sample falls inside the block (including transparent ones): counted with
                          * xform_drawn at the end */
    /* Inverse transform (16.16): the offset (dx, dy) from (x, y) on the screen corresponds in the block to
     *   u = (dx*cos + dy*sin) / scale_x + ox, v = (-dx*sin + dy*cos) / scale_y + oy.
     * Offsets are taken at pixel centers (the integer 2*dx + 1 in units of half a pixel). U and V are 64-bit integers
     * in units of "16.16 times half a pixel", so each pixel needs only additions. The sample position is floor(u),
     * floor(v); if it is outside the block, nothing is drawn. */
    int64_t inv_x = ((int64_t)1 << 32) / scale_x, inv_y = ((int64_t)1 << 32) / scale_y;
    int64_t m00 = (cs * inv_x) >> 16, m01 = (sn * inv_x) >> 16, m10 = (-sn * inv_y) >> 16, m11 = (cs * inv_y) >> 16;
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        put_logical(c, img, frame, (const int32_t[4]){sx, sy, sw, sh}, (const int64_t[4]){x0, y0, x1, y1}, x, y, ox, oy,
                    (const int64_t[4]){m00, m01, m10, m11}, flags, tint);
        return;
    }
#endif
    const uint8_t *src = img->pixels + (uint32_t)frame * (uint32_t)(img->width * img->height);
    int tinted = (flags & GW_DRAW_TINT) != 0;
    uint32_t limit;
    const void *pal = image_palette(c, img, &limit);
    int rgb = img->first_char == 0;
    uint32_t a = c->blend_weight;
    /* Each pixel is sampled with the inverse transform; expanded by pixel format and blend mode (the result is the
     * same as testing them for every pixel). */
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

static void image_hd(gwr_canvas *c, const gwr_image *img, const gwr_image *normal, uint32_t dn, uint32_t dd, uint32_t frame, const gw_image_draw *d);

void gwr_draw_image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *d)
{
    gwr_draw_image_scaled(c, img, 1, 1, frame, d);
}

/* Draw at physical pixels if the scale of the source is greater than 1 or sampling at physical pixels is requested
 * (GW_DRAW_SUBPIXEL, GW_DRAW_SMOOTH), or if the image has alpha; otherwise draw in the original way. */
void gwr_draw_image_lit(gwr_canvas *c, const gwr_image *img, const gwr_image *normal, uint32_t inum, uint32_t iden,
                        uint32_t frame, const gw_image_draw *d)
{
    int rgba = img != NULL && img->first_char == 0 && img->colors == GWR_RGBA;
    if (d != NULL && d->size >= GW_IMAGE_DRAW_LEAST &&
        (rgba || inum > iden || normal != NULL || (d->flags & (GW_DRAW_SUBPIXEL | GW_DRAW_SMOOTH)) != 0)) {
        image_hd(c, img, normal, inum, iden, frame, d);
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c) && img != NULL && img->first_char == 0) {
        gwr_canvas p;
        stage_begin(c, &p);
        p.sink = c->sink;
        p.whole = c;
        image_ex(&p, img, frame, d);
        return; /* nothing was drawn into the scratch area */
    }
#endif
    STAGED(image_ex(&p_, img, frame, d));
    image_ex(c, img, frame, d);
}

void gwr_draw_image_scaled(gwr_canvas *c, const gwr_image *img, uint32_t inum, uint32_t iden, uint32_t frame, const gw_image_draw *d)
{
    gwr_draw_image_lit(c, img, NULL, inum, iden, frame, d);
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
    /* Visit only the tiles that intersect the clip rectangle. */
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

/* Draw the dots of a one-color bitmap (a glyph) at (x, y) (the drawing origin has already been added): only the dots
 * in [gx0, gx1) x [gy0, gy1) (already clipped). BIT(gx, gy) tells whether a dot is drawn, color is a native value, a
 * is the blend weight. Expanded by pixel format and blend mode; the result is the same as calling span dot by dot. */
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

/* A glyph with at most 16 dots per row (the highest bit of a row is on the left; dot gx is bit width - 1 - gx).
 * Clipping and counting are done only once per glyph: the draw cost is the number of dots inside the clip
 * rectangle, the same as counting dot by dot (with the limit of UINT32_MAX, adding first and limiting
 * afterwards gives the same too). */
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
    if (DRY(c)) {
        return;
    }
    uint32_t a = c->blend_weight;
#define BIT(gx, gy) ((rows[gy] >> (width - 1 - (gx))) & 1u)
    DISPATCH(GLYPH_DOTS)
#undef BIT
}

/* One glyph of the system font; the drawing origin has already been added to (x, y), and color is a native value. */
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

/* ---- Gradients ---- */

/* The 8-bit components of a color. On the classic profile it is first truncated to RGB565 and then expanded (the high
 * bits are copied into the low bits), so it matches the color that is drawn. */
static void expand(const gwr_canvas *c, gw_color color, int32_t out[3])
{
    gw_color v = gwr_color(c, gwr_native(c, color));
    out[0] = (int32_t)(v >> 16);
    out[1] = (int32_t)((v >> 8) & 255u);
    out[2] = (int32_t)(v & 255u);
}

/* Thresholds 0..15 of the 4x4 ordered dithering. */
static const uint8_t bayer4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

/* Truncate one color v of a gradient (8-bit R, G, B) to RGB565: when dithering, a threshold t of less than one level
 * is added first (one level is 8 for 5 bits and 4 for 6 bits). */
static uint32_t dither565(const int32_t v[3], uint32_t t)
{
    uint32_t r5 = (uint32_t)(v[0] + (int32_t)(t >> 1)) >> 3, g6 = (uint32_t)(v[1] + (int32_t)(t >> 2)) >> 2;
    uint32_t b5 = (uint32_t)(v[2] + (int32_t)(t >> 1)) >> 3;
    return (r5 > 31u ? 31u : r5) << 11 | (g6 > 63u ? 63u : g6) << 5 | (b5 > 31u ? 31u : b5);
}

/* One line of a gradient: for a vertical gradient the columns [q0, q1) of row o, for a horizontal gradient the rows
 * [q0, q1) of column o. The color of pixel q along the line is col[q & 3] (a cycle of four when dithering on the
 * classic profile; otherwise all four are the same). Expanded by pixel format and blend mode. */
static void gradient_line(gwr_canvas *c, int horizontal, int64_t o, int64_t q0, int64_t q1, const uint32_t col[4])
{
    if (DRY(c)) {
        return;
    }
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
    int64_t n = horizontal ? r.w : r.h; /* total length of the gradient: that of the whole rectangle,
                                         * not of the clipped one */
    /* The outer loop goes in the direction of the gradient, and the color is computed only once per line (a row of a
     * vertical gradient, a column of a horizontal one); the inner loop goes in the other direction. */
    int64_t o0 = horizontal ? x0 : y0, o1 = horizontal ? x1 : y1, q0 = horizontal ? y0 : x0, q1 = horizontal ? y1 : x1;
    for (int64_t o = o0; o < o1; o++) {
        int64_t i = o - (horizontal ? x : y);
        int32_t v[3];
        for (int k = 0; k < 3; k++) {
            /* a + (b - a)*i / (n - 1), rounded to the nearest value (with a division rounded towards negative
             * infinity, so that both directions give symmetric results) */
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
            /* Threshold of pixel q along this line: bayer4[o & 3][q & 3] for a vertical gradient,
             * bayer4[q & 3][o & 3] for a horizontal one */
            for (int k = 0; k < 4; k++) {
                col[k] = dither565(v, !dither ? 0u : horizontal ? bayer4[k][o & 3] : bayer4[o & 3][k]);
            }
        }
        gradient_line(c, horizontal, o, q0, q1, col);
    }
}

/* ---- Tile layers ---- */

/* Drawn row by row: row py of the target shows pixel row my of the map, starting horizontally at mx0; the pixels of
 * each run that lie in the same tile are handled together. */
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
    /* Draw cost: tile_row for each row that lies on the map, tile_run plus its pixels for each run of a tile that is
     * not empty, tile_empty for each run of an empty cell (see gw_render.h) */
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
        /* m is the horizontal position on the map where this run starts, tx and rx are the tile it is in and the
         * column within the tile: only one division per row, then they are advanced run by run */
        int64_t tx = 0, rx = 0;
        if (m >= 0 && m < mw) {
            tx = udiv(m, tw);
            rx = m - tx * tw;
        }
        if (fast) {
            /* Classic profile without blending (the most common case on the G&W): the runs of a whole row are drawn
             * in one loop with 32-bit coordinates, instead of calling row_index and counting the draw cost for each
             * run (on the G&W most of the former fixed cost of about 140 cycles per run went into that). The result
             * is the same as for the general code below. */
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
            /* This run: up to the right border of the tile, the right border of the target or the border of the map */
            int64_t run;
            if (m < 0) {
                run = min64(-m, x1 - px); /* left of the map: empty */
                px += run;
                m += run;
                tx = rx = 0;
                continue;
            }
            if (m >= mw) {
                break; /* right of the map: the rest of this row is empty */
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
            if (rx == tw) { /* at the right border of the tile (the width of the map is a multiple of the width of a
                             * tile, so wrapping around also happens exactly at a tile border) */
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

/* ---- Bitmap fonts (UTF-8, proportional) and the large system font ---- */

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

/* Binary search by code point; returns NULL if there is none. */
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

/* How far a character moves the pen right. */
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
            /* A character that is not in the font: a hollow box, missing - 1 wide, with one pixel
             * left free above and below */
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

/* ==== HD: drawing at physical pixels (gw_api.h, "Screen modes") ==== */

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

/* Draw src onto dst with the coverage cov (0..256): the weight is that of the current opacity times the coverage.
 * When overwriting, the coverage makes the pixel translucent, and only full coverage is written directly. */
static ALWAYS_INLINE uint32_t blend_cov(int wide, uint32_t mode, uint32_t a, uint32_t cov, uint32_t dst, uint32_t src)
{
    if (mode == GW_BLEND_NONE) {
        return cov >= 256u ? src : blend_px(wide, GW_BLEND_ALPHA, wide ? cov : cov >> 3, dst, src);
    }
    return blend_px(wide, mode, (a * cov) >> 8, dst, src);
}

/* Write the native value v to physical pixel i with a coverage. */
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

/* floor(sqrt(v)), computed bit by bit. */
static uint32_t isqrt64_bits(uint64_t v)
{
    if (v == 0) {
        return 0;
    }
    /* Start at the highest power of 4 that is not above v (searching for it bit by bit would waste a
     * dozen or more rounds) */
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

/* floor(sqrt(v)), exactly the same result as computing it bit by bit. On 32-bit ARM (G&W) the hardware double-precision
 * square root is used for v < 2^50: the high and low 32 bits are each converted to double with one instruction and then
 * combined, without any error (a plain (double)v would call the software floating point of libgcc, which is slower than
 * the square root itself). Truncating the correctly rounded sqrt(v) gives floor(sqrt(v)): the result k is below 2^25,
 * so k + 1 - sqrt(v) >= 1/(2k + 2) is more than half an ulp at k + 1, and it cannot be rounded up to k + 1.
 * Reason: every pixel of a shape needs a square root, and bit by bit that takes from a dozen to thirty rounds of 64-bit
 * arithmetic, which is most of the cost of drawing shapes on the G&W. aarch64 does the same (a 64-bit integer is
 * converted directly to double, without error for v < 2^50). */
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

/* Curves (GW_CURVE_* in gw_api.h): t is 0..256. */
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
 * Coordinates are converted to 1/256 of a physical pixel (F units). For each physical pixel, the signed distance d
 * from its center (px*256 + 128, py*256 + 128) to the edge is computed (in F units, negative inside) and then
 * converted to a coverage. */
typedef struct shape_geom {
    uint32_t kind;
    int64_t ax, ay, bx, by;      /* rectangle: center and half width and height; circle: center;
                                  * line segment: both ends */
    int64_t r;                   /* corner radius, radius of the circle, half width of the line segment */
    int64_t ex, ey, len2, len;   /* line segment: direction, square of the length, length */
    int64_t vx[3], vy[3], nx[3], ny[3]; /* triangle: vertices and the outward unit normals of the three edges (16.16) */
} shape_geom;

/* dx^2 + dy^2. Coordinates are in 1/256 of a physical pixel, and the canvas and the positions of shapes are far below
 * 2^23 pixels, so the differences fit in 32 bits. Multiplying 32 bits to a 64-bit product is one instruction on a
 * 32-bit CPU, while 64 bits times 64 bits takes several. */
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
        int32_t dx = (int32_t)(X - g->ax), dy = (int32_t)(Y - g->ay); /* the differences are at most 2^31 (see sq32) */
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

/* Parameters of the fill (in 1/256 of a physical pixel, see above) */
typedef struct shape_fill {
    int64_t stroke, feather, inv_feather;
    uint32_t edge_curve, paint, paint_curve;
    int32_t col[2][3], dcol[3]; /* dcol: col[1] - col[0] */
    uint32_t op0, op1;
    int64_t gx0, gy0, gdx, gdy, glen2, ginv, gr;
    int wide;
    uint32_t solid;
    uint64_t out2; /* circle: pixels whose squared distance is not below this have coverage 0 */
} shape_fill;

/* Coverage at the pixel center (X, Y) (0..256, not yet multiplied by the opacity). */
static inline uint32_t shape_cov(const shape_geom *g, const shape_fill *f, int64_t X, int64_t Y)
{
    if (g->kind == GW_SHAPE_CIRCLE && f->stroke == 0) {
        /* Pixels outside the circle need no square root: the coverage is 0 for d >= 0 with a soft edge and for
         * d >= 128 with antialiasing, that is, when the squared distance is not below out2 */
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

/* Color (a native value) and opacity (0..255) of the pixel (px, py). px and py are inside the canvas (clipped) and
 * fit in 32 bits, and all 64-bit arithmetic that can be avoided on a 32-bit CPU is avoided (this is called for every
 * pixel and is most of the cost of drawing shapes with a gradient). */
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
    /* Interpolate with 16-bit precision, add the dithering threshold and take the high 8 bits: no banding */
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

/* Draw one pixel with the coverage cov (not yet multiplied by the opacity). */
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

/* [x0, x1) of row py is fully covered. A single opaque color is written as a whole run with the blend mode (the same
 * as put_cov with coverage 256). In a vertical linear gradient the color of a row changes only with the 4 columns of
 * the dithering, so 4 colors are computed first and then the whole run is written. Everything else computes the
 * color pixel by pixel. */
static void shape_full(gwr_canvas *c, const shape_fill *f, int64_t x0, int64_t x1, int64_t py)
{
    int64_t i = py * c->width + x0, n = x1 - x0;
    uint32_t a = c->blend_weight;
    if (f->paint == GW_PAINT_SOLID || (f->paint == GW_PAINT_LINEAR && f->gdx == 0)) {
        uint32_t v[4], cv[4];
        for (int k = 0; k < 4; k++) {
            if (k > 0 && f->paint == GW_PAINT_SOLID) { /* all 4 are the same for a single color */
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
    /* Gradient pixel by pixel: when opaque and without blending (the most common case) pixels are written directly,
     * the same as put_cov with coverage 256 */
    int direct = c->blend == GW_BLEND_NONE;
    for (int32_t px = (int32_t)x0; px < (int32_t)x1; px++, i++) {
        uint32_t op, v = shape_color_in(f, px, (int32_t)py, &op); /* inline: it is called for every pixel, and this
                                                                   * saves the call and reading the parameters again */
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
/* Coverage of 4 neighboring pixels in one row of a rectangle or circle (shape_cov): dx is the horizontal distance
 * from the pixel centers to the center of the shape; qy is the square of the vertical distance for a circle, and
 * |Y - ay| - (by - r) for a rectangle; hx is bx - r of the rectangle. */
static ALWAYS_INLINE uint32x4_t neon_shape_cov(const shape_geom *g, const shape_fill *f, int circle, int32x4_t dx, int32_t qy, int32_t hx)
{
    int32x4_t d, r = vdupq_n_s32((int32_t)g->r), zero = vdupq_n_s32(0);
    if (circle) {
        uint32x4_t x = vreinterpretq_u32_s32(dx);
        d = vreinterpretq_s32_u32(neon_isqrt(vmlaq_u32(vdupq_n_u32((uint32_t)qy), x, x)));
    } else {
        int32x4_t qx = vsubq_s32(vabsq_s32(dx), vdupq_n_s32(hx));
        if (qy > 0) { /* for pixels with qx <= 0 the distance is just qy = sqrt(0 + qy^2) */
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

/* Rectangles and circles: coverage and blending are computed for 4 pixels of a row at a time. Without a border it
 * works like the scalar code: from both ends inwards, stopping at the first fully covered pixels, and the middle is
 * drawn as a whole run (the coverage of these two shapes grows towards the middle, so the middle is always fully
 * covered). The result is the same as calling shape_px pixel by pixel. */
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
            if (convex) { /* like the scalar code, look only at the part of this row where the coverage is not 0 */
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
        for (int k = 0; k < 4 && flat; k++) { /* single color or vertical gradient: the colors of a row
                                               * repeat every 4 pixels */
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
                int64_t in = left && right ? i : from_right ? i - 1 : i + 1; /* a group that is fully covered as a whole
                                                                              * is counted as part of the middle */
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
                } else { /* fewer than 4 pixels at the end of the row: computed on the side, and only the ones to be
                          * drawn are written back */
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
                from_right = 1; /* switch to the other end; if no full coverage was found, nothing is
                                 * left over for the middle */
                end = hi = lo;
                i = groups;
            }
        }
        if (lo < hi) {
            shape_full(c, f, rx0 + lo * 4, rx0 + min64(hi * 4, n), py);
        }
    }
}

/* Returns 1 after drawing if NEON can be used. The squared distance has to fit in 32 bits, so the radius of corners
 * and circles must not be too large, and the shape must not be too far from the canvas. */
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
    /* No 64-bit division when the scale is a whole number (sd == 1): it needs a library call on a 32-bit CPU */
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
        if (area < 0) { /* make the area positive with y pointing down, so that the inside is on the
                         * right-hand side of each edge */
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
            g.nx[i] = len != 0 ? dy * 65536 / len : 0;  /* outwards: (dy, -dx) */
            g.ny[i] = len != 0 ? -dx * 65536 / len : 0;
        }
    }
    int64_t feather = LEN(sh->feather), stroke = LEN(sh->stroke);
    if (feather > 0 && feather < 256) {
        feather = 256; /* a soft edge is at least one physical pixel wide, otherwise it would be
                        * harder than antialiasing */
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
    /* The bounding box widened by one pixel (for the half pixel of antialiasing), intersected
     * with the clip rectangle */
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
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        const float F = 1.0f / 256.0f;
        gwr_prim p = prim(c, GWR_PRIM_SHAPE, px0, py0, px1, py1);
        int tri = sh->kind == GW_SHAPE_TRIANGLE;
        p.u.shape.kind = sh->kind;
        p.u.shape.edge_curve = sh->edge_curve;
        p.u.shape.paint = sh->paint;
        p.u.shape.paint_curve = sh->paint_curve;
        p.u.shape.opacity0 = (uint8_t)f.op0;
        p.u.shape.opacity1 = (uint8_t)f.op1;
        p.u.shape.color0 = f.solid;
        p.u.shape.color1 = gwr_native(c, sh->color1);
        p.u.shape.ax = (float)(tri ? g.vx[0] : g.ax) * F;
        p.u.shape.ay = (float)(tri ? g.vy[0] : g.ay) * F;
        p.u.shape.bx = (float)(tri ? g.vx[1] : g.bx) * F;
        p.u.shape.by = (float)(tri ? g.vy[1] : g.by) * F;
        p.u.shape.cx = (float)g.vx[2] * F;
        p.u.shape.cy = (float)g.vy[2] * F;
        p.u.shape.r = tri ? 0.0f : (float)g.r * F;
        p.u.shape.stroke = (float)stroke * F;
        p.u.shape.feather = (float)feather * F;
        p.u.shape.gx = (float)f.gx0 * F;
        p.u.shape.gy = (float)f.gy0 * F;
        p.u.shape.gdx = (float)(sh->paint == GW_PAINT_RADIAL ? f.gr : f.gdx) * F;
        p.u.shape.gdy = (float)f.gdy * F;
        c->sink->put(c->sink, c, &p);
        return;
    }
#endif
#ifdef GWR_NEON
    if (neon_shape(c, &g, &f, px0, px1, py0, py1)) {
        return;
    }
#endif
    /* In a convex shape (without a border) the fully covered pixels of a row form one run: compute pixel by pixel
     * from both ends inwards and stop at full coverage; the part in between needs no distances. */
    int convex = stroke == 0;
    for (int64_t py = py0; py < py1; py++) {
        int64_t Y = py * 256 + 128, fx0 = px1, fx1, rx0 = px0, rx1 = px1;
        if (g.kind == GW_SHAPE_CIRCLE && convex) {
            /* Circle: the pixels whose coverage is not 0 satisfy dx^2 < out2 - dy^2, that is |dx| <=
             * floor(sqrt(out2 - dy^2)); only this part of the row is looked at, and the pixels outside
             * it need not be computed */
            int32_t dy = (int32_t)(Y - g.ay);
            uint64_t dy2 = (uint64_t)((int64_t)dy * dy);
            if (dy2 >= f.out2) {
                continue;
            }
            int64_t s = isqrt64(f.out2 - dy2);
            rx0 = max64(px0, (g.ax - s - 128) >> 8);
            rx1 = min64(px1, ((g.ax + s - 128) >> 8) + 1);
        } else if (g.kind == GW_SHAPE_LINE && convex && g.len > 0) {
            /* Line segment: the pixels whose coverage is not 0 are less than r + 128 away from the segment, and so
             * also from the line it lies on, that is |(X - ax)*ey - (Y - ay)*ex| < (r + 128)*(len + 1) (len is the
             * length rounded down); only the range of X in this row that satisfies this is looked at */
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
        fx1 = fx0 + 1; /* if no full coverage is found from the right inwards, it is only fx0 */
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

/* ---- Images sampled at physical pixels ---- */

/* Pixel i of this frame of the source image (frame_px is the start of the frame): *alpha returns its opacity (0..256,
 * 0 means it is not drawn), and the return value is 0xRRGGBB. */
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

#define MF 20 /* number of fractional bits of the fixed-point inverse transform */

#ifndef GWR_RGB565_ONLY
/* ---- Lit images: the rules are at lit_light above ---- */
/* A pixel of the normal map as the rows below want it: turned with the image, with alpha. */
static uint32_t lit_normal(const lit_job *t, uint32_t n)
{
    n = t->alpha ? n : n | 0x80000000u;
    if (t->turned) {
        int32_t x = (int32_t)(n >> 16 & 255u) - 128, y = (int32_t)(n >> 8 & 255u) - 128;
        int32_t tx = (int32_t)(((int64_t)x * t->m[0] + (int64_t)y * t->m[1] + 32768) >> 16);
        int32_t ty = (int32_t)(((int64_t)x * t->m[2] + (int64_t)y * t->m[3] + 32768) >> 16);
        n = (n & 0xFF0000FFu) | (uint32_t)(lit_clamp(tx, -128, 127) + 128) << 16 | (uint32_t)(lit_clamp(ty, -128, 127) + 128) << 8;
    }
    return n;
}

#ifndef GWR_NEON /* gw_render_neon.h has it as neon_lit */
/* Light n pixels: base is the picture (its top byte is kept), normal comes from lit_normal, (px, py) is the first pixel
 * on the target. solid and flat are added to every pixel of base and normal: 0xFF000000 and 0x80000000 for those without
 * alpha. This is the standard; the NEON version gives the same bits. */
static void lit_row_c(const lit_job *t, uint32_t *out, const uint32_t *base, uint32_t solid, const uint32_t *normal, uint32_t flat,
                      int32_t n, int32_t px, int32_t py)
{
    for (int32_t i = 0; i < n; i++) {
        const uint32_t b = base[i] | solid, m = normal[i] | flat;
        if (m >> 24 == 0) {
            out[i] = b;
            continue;
        }
        const int32_t nx = (int32_t)(m >> 16 & 255u) - 128, ny = (int32_t)(m >> 8 & 255u) - 128, nz = (int32_t)(m & 255u) - 128;
        const int32_t gloss = lit_clamp((int32_t)(m >> 24) - 128, 0, 127);
        int32_t sum[3] = {0, 0, 0}, shine[3] = {0, 0, 0};
        for (uint32_t q = 0; q < t->count; q++) {
            const lit_light *g = &t->light[q];
            int32_t k, s = 0;
            if (g->point) {
                const int32_t u = lit_clamp((int32_t)(((int64_t)(g->x - (px + i)) * g->inv) >> 12), -127, 127);
                const int32_t v = lit_clamp((int32_t)(((int64_t)(g->y - py) * g->inv) >> 12), -127, 127);
                /* with a normal that is 127 long the sum stays below 32767 */
                const int32_t off = (u * u + v * v) >> 7, dot = lit_clamp(nx * u + ny * v + nz * g->h, 0, 32767);
                k = lit_clamp((dot >> 5) * (off < LIT_FAR ? g->w[off] : 0) >> 8, 0, 255);
            } else {
                k = lit_clamp((nx * g->l[0] + ny * g->l[1] + nz * g->l[2]) >> 7, 0, 255);
                s = lit_clamp((nx * g->s[0] + ny * g->s[1] + nz * g->s[2]) >> 7, 0, 127);
                for (int p = 0; p < 5; p++) {
                    s = s * s >> 7;
                }
                s = s * gloss >> 7;
            }
            for (int c = 0; c < 3; c++) {
                sum[c] += k * g->c[c] >> 7;
                shine[c] += s * g->c[c] >> 7;
            }
        }
        uint32_t v = b & 0xFF000000u;
        for (int c = 0; c < 3; c++) {
            const int32_t w = (int32_t)(b >> (8 * c) & 255u);
            v |= (uint32_t)lit_clamp(w + (w * lit_clamp(sum[c], 0, 255) >> 7) + shine[c], 0, 255) << (8 * c);
        }
        out[i] = v;
    }
}
#endif

/* The same for at most LIT_CHUNK pixels, drawn onto dp with the blend mode and the weight aw of its opacity. */
static void lit_row(const lit_job *t, uint32_t *dp, const uint32_t *base, uint32_t solid, const uint32_t *normal, uint32_t flat, int32_t n,
                    int32_t px, int32_t py, uint32_t mode, uint32_t aw)
{
    uint32_t lit[LIT_CHUNK];
    int64_t k = 0;
#ifdef GWR_NEON
    if (mode == GW_BLEND_NONE) {
        neon_lit(t, dp, base, solid, normal, flat, n, px, py, 1);
        return;
    }
    neon_lit(t, lit, base, solid, normal, flat, n, px, py, 0);
    k = neon_rgba(dp, lit, n, mode, aw);
#else
    lit_row_c(t, lit, base, solid, normal, flat, n, px, py);
#endif
    for (; k < n; k++) {
        const uint32_t a = lit[k] >> 24;
        if (a != 0) {
            dp[k] = blend_cov(1, mode, aw, a + (a >> 7), dp[k], lit[k] & 0xFFFFFFu);
        }
    }
}

/* (x, y, z) made 127 long. */
static void lit_unit(int64_t x, int64_t y, int64_t z, int32_t out[3])
{
    const int64_t len = max64((int64_t)isqrt64((uint64_t)(x * x + y * y + z * z)), 1);
    out[0] = (int32_t)(x * 127 / len);
    out[1] = (int32_t)(y * 127 / len);
    out[2] = (int32_t)(z * 127 / len);
}

/* Prepare the lights of d for a drawing around (cx, cy) that covers x0 to x1 and y0 to y1 of the target (physical pixels).
 * Lights that do nothing there are left out. */
static void lit_lights(lit_job *t, const gwr_canvas *c, const gw_image_draw *d, int64_t cx, int64_t cy, int64_t x0, int64_t x1, int64_t y0,
                       int64_t y1)
{
    t->count = 0;
    t->area = 0;
    for (uint32_t i = 0; d->lights != NULL && i < d->light_count && i < GW_LIGHTS_MAX; i++) {
        const gw_light *from = &d->lights[i];
        lit_light *g = &t->light[t->count];
        uint32_t power = from->strength > 65536u ? 65536u : from->strength;
        int64_t x = from->x, y = from->y, z = from->z;
        uint64_t area = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
        g->point = 0;
        if (from->radius > 0) {
            const int64_t radius = clamp64((int64_t)from->radius * c->snum / c->sden, 16 << 16, (int64_t)4000 << 16) >> 12; /* 20.4 */
            g->x = (int32_t)clamp64(((x + (int64_t)c->origin_x * 65536) * c->snum / c->sden) >> 16, -16000, 16000);
            g->y = (int32_t)clamp64(((y + (int64_t)c->origin_y * 65536) * c->snum / c->sden) >> 16, -16000, 16000);
            const int64_t high = clamp64((z * c->snum / c->sden) >> 12, radius / 4 + 1, radius);
            g->h = (int32_t)(high * 127 / radius);
            g->inv = (int32_t)(127 * 4096 * 16 / radius);
            g->point = (d->flags & GW_DRAW_LIT_WHOLE) == 0;
            if (g->point) {
                const int64_t reach = radius / 16 + 2, w = min64(x1, g->x + reach) - max64(x0, g->x - reach);
                const int64_t h = min64(y1, g->y + reach) - max64(y0, g->y - reach);
                if (w <= 0 || h <= 0) {
                    continue;
                }
                area = (uint64_t)w * (uint64_t)h;
            }
            for (int32_t e = 0; g->point && e < 128; e++) {
                const int32_t far = (127 - e) * (127 - e) >> 7;
                g->w[e] = (uint8_t)lit_clamp(far * 127 / (2 * (int32_t)isqrt64((uint64_t)(e * 128 + g->h * g->h))), 0, 255);
            }
            if (!g->point) { /* the same falloff as at a pixel, once, from the middle of the image */
                const int64_t dx = g->x - cx, dy = g->y - cy;
                const int64_t u = clamp64((dx * g->inv) >> 12, -127, 127), v = clamp64((dy * g->inv) >> 12, -127, 127);
                int64_t far = max64(127 - ((u * u + v * v) >> 7), 0);
                far = far * far >> 7;
                power = (uint32_t)(power * (uint64_t)far / 127u);
                x = u;
                y = v;
                z = g->h;
            }
        }
        if (!g->point) {
            x = clamp64(x, -(1 << 30), 1 << 30);
            y = clamp64(y, -(1 << 30), 1 << 30);
            z = clamp64(z, -(1 << 30), 1 << 30);
            if (x == 0 && y == 0 && z == 0) {
                z = 1;
            }
            lit_unit(x, y, z, g->l);
            lit_unit(g->l[0], g->l[1], g->l[2] + 127, g->s);
        }
        int32_t most = 0;
        for (int q = 0; q < 3; q++) {
            g->c[q] = (int32_t)min64((int64_t)(from->color >> (8 * q) & 255u) * power >> 8, 255);
            most = g->c[q] > most ? g->c[q] : most;
        }
        if (most != 0) {
            t->count++;
            t->area += area;
        }
    }
}
#endif

/* One drawing operation of image_hd: the source, the range of the target to draw and the inverse transform
 * (explained in image_hd). */
typedef struct hd_job {
    gwr_canvas *c;
    const gwr_image *img;
    const uint8_t *frame_px;
    const void *pal;
    uint32_t limit, tint;
    int keyed, tinted, fx, fy;
    int64_t x0, x1, y0, y1, X, Y, m00, m01, m10, m11, ox, oy;
    int32_t sx, sy, sw, sh;
#ifndef GWR_RGB565_ONLY
    const lit_job *lit; /* NULL: without light */
    uint32_t frame;
#endif
} hd_job;

#ifndef GWR_RGB565_ONLY
/* Pixels of a lit image that is scaled or turned, collected until a run is full and then lit together. */
typedef struct lit_run {
    uint32_t color[LIT_CHUNK], normal[LIT_CHUNK]; /* the normals as they are in the normal map */
    uint16_t cov[LIT_CHUNK];
    int32_t n; /* pixels so far, from first on */
    int64_t first;
} lit_run;

static void lit_flush(const hd_job *j, lit_run *r, uint32_t *row, int64_t py, uint32_t mode)
{
    const uint32_t aw = j->c->blend_weight;
    uint32_t *dp = row + r->first, lit[LIT_CHUNK];
    int32_t k = 0;
    if (r->n == 0) {
        return;
    }
#ifdef GWR_NEON
    k = (int32_t)neon_lit_from(j->lit, r->color, r->normal, r->color, r->normal, 0, r->n, 0, 0, 0u);
#endif
    for (; k < r->n; k++) {
        r->normal[k] = lit_normal(j->lit, r->normal[k]);
    }
    k = 0;
#ifdef GWR_NEON
    neon_lit(j->lit, lit, r->color, 0u, r->normal, 0u, r->n, (int32_t)r->first, (int32_t)py, 0);
    for (; k + 4 <= r->n; k += 4) {
        vst1q_u32(dp + k, neon_cover(mode, aw, vmovl_u16(vld1_u16(r->cov + k)), vld1q_u32(dp + k), vandq_u32(vld1q_u32(lit + k), NEON_RGB)));
    }
#else
    lit_row_c(j->lit, lit, r->color, 0u, r->normal, 0u, r->n, (int32_t)r->first, (int32_t)py);
#endif
    for (; k < r->n; k++) {
        if (r->cov[k] != 0) {
            dp[k] = blend_cov(1, mode, aw, r->cov[k], dp[k], lit[k] & 0xFFFFFFu);
        }
    }
    r->n = 0;
}

static ALWAYS_INLINE void lit_add(const hd_job *j, lit_run *r, uint32_t *row, int64_t px, int64_t py, uint32_t mode, uint32_t rgb, uint32_t cov,
                                  uint32_t normal)
{
    if (r->n != 0 && px - r->first >= LIT_CHUNK) {
        lit_flush(j, r, row, py, mode);
    }
    if (r->n == 0) {
        r->first = px;
    }
    for (; r->n < px - r->first; r->n++) { /* pixels in between that are not drawn */
        r->color[r->n] = r->normal[r->n] = 0u;
        r->cov[r->n] = 0;
    }
    r->color[r->n] = rgb | 0xFF000000u;
    r->normal[r->n] = normal;
    r->cov[r->n++] = (uint16_t)cov;
}
#endif

/* Sample row by row, blend and write. wide and mode are constants (the caller expands them by the pixel format of the
 * canvas and the blend mode).
 * Bilinear: when all four sample points are inside the block and opaque, the weights add up to exactly 65536, so the
 * color is simply shifted right by 16 bits, bit-identical to the general way (dividing by the sum of the weights). */
static ALWAYS_INLINE void hd_rows(const hd_job *j, int wide, uint32_t mode, int smooth)
{
    gwr_canvas *c = j->c;
    const gwr_image *img = j->img;
    uint32_t aw = c->blend_weight;
    int64_t W = img->width, sw = j->sw, sh = j->sh;
    for (int64_t py = j->y0; py < j->y1; py++) {
        int64_t DX = j->x0 * 65536 + 32768 - j->X, DY = py * 65536 + 32768 - j->Y; /* pixel center, 16.16 */
        int64_t U = ((j->m00 * DX + j->m01 * DY) >> 16) + j->ox * ((int64_t)1 << MF);
        int64_t V = ((j->m10 * DX + j->m11 * DY) >> 16) + j->oy * ((int64_t)1 << MF);
        void *row = (uint8_t *)c->pixels + (size_t)(py * c->width) * (wide ? 4u : 2u);
#ifdef GWR_NEON
        int four = wide && smooth && !j->keyed && j->lit == NULL && img->first_char == 0 && img->colors != 2u, flipped = j->fx || j->fy;
        int64_t next = j->x0; /* try a group of 4 again starting at this pixel */
#endif
#ifndef GWR_RGB565_ONLY
        lit_run run;
        run.n = 0;
        run.first = 0;
#endif
        for (int64_t px = j->x0; px < j->x1; px++, U += j->m00, V += j->m10) {
            uint32_t rgb, cov;
#ifdef GWR_NEON
            if (four && px >= next && px + 4 <= j->x1) {
                /* Compute 4 pixels together when all their sample points are inside the block. The sample points lie
                 * on a straight line: if both ends are inside, so is everything between them, and if both ends are
                 * outside on the same side, none of them needs to be drawn */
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
                    } else { /* when flipped, the top left corner moves to the other end, and the weights of the
                              * two sides are swapped */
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
                    goto one; /* a group that crosses the border is drawn one by one */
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
                /* Bilinear: the sample point is moved to pixel centers, and four pixels are weighted by distance; the
                 * weights of pixels outside the block and of transparent ones are left out of the coverage */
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
                    fast = (a[0] & a[1] & a[2] & a[3]) == 256u; /* all opaque (only 256 has bit 8 set) */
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
                        wk = (wk * ak) >> 8; /* weighted by opacity: transparent pixels do not bring in their color */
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
#ifndef GWR_RGB565_ONLY
            if (wide && j->lit != NULL) {
                int64_t u = clamp64(U >> MF, 0, sw - 1), w = clamp64(V >> MF, 0, sh - 1);
                u = j->fx ? sw - 1 - u : u;
                w = j->fy ? sh - 1 - w : w;
                lit_add(j, &run, row, px, py, mode, rgb, cov, j->lit->normal[(j->sy + w) * W + j->sx + u]);
                continue;
            }
#endif
            if (wide) {
                uint32_t *dp = (uint32_t *)row + px;
                *dp = blend_cov(1, mode, aw, cov, *dp, v);
            } else {
                uint16_t *dp = (uint16_t *)row + px;
                *dp = (uint16_t)blend_cov(0, mode, aw, cov, *dp, pack565(v));
            }
        }
#ifndef GWR_RGB565_ONLY
        lit_flush(j, &run, (uint32_t *)row, py, mode);
#endif
    }
}

/* Whole-number shift: when source and target have the same scale, the position is on whole physical pixels and
 * there is no scaling or rotation, the target pixel (px, py) corresponds exactly to (px - X + ox, py - Y + oy)
 * of the source (then converted for flipping), and both nearest and bilinear sampling take just this one pixel
 * (it has all the weight of the bilinear sampling).
 * So rows are read directly without the inverse transform, and a true-color source that has the pixel format
 * of the target, without blending, tint, flipping or color key, is copied in whole rows. The result is the
 * same as from hd_rows. */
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
#ifndef GWR_RGB565_ONLY
        if (wide && j->lit != NULL) { /* true color only (image_hd) */
            const uint32_t *sp = (const uint32_t *)(const void *)j->frame_px + base, *np = j->lit->normal + base;
            const uint32_t solid = img->colors == 4u ? 0xFF000000u : 0u;
            const uint32_t flat = j->lit->alpha ? 0u : 0x80000000u;
            uint32_t from[LIT_CHUNK], facing[LIT_CHUNK];
            const int direct = !j->fx && !j->keyed && !j->lit->turned; /* read as it is */
            for (int64_t px = px0; px < px1; px += LIT_CHUNK) {
                const int64_t n = min64(px1 - px, LIT_CHUNK), u = u0 + (px - px0);
                int64_t ready = 0;
#ifdef GWR_NEON
                ready = direct ? 0 : neon_lit_from(j->lit, from, facing, sp, np, j->fx ? sw - 1 - u : u, n, j->fx, j->keyed, solid);
#endif
                for (int64_t k = ready; k < n && !direct; k++) {
                    const int64_t at = j->fx ? sw - 1 - (u + k) : u + k;
                    from[k] = j->keyed && (sp[at] & 0xFFFFFFu) == GW_COLOR_KEY ? 0u : sp[at] | solid;
                    facing[k] = lit_normal(j->lit, np[at]);
                }
                lit_row(j->lit, (uint32_t *)row + px, direct ? sp + u : from, direct ? solid : 0u, direct ? np + u : facing, direct ? flat : 0u,
                        (int32_t)n, (int32_t)px, (int32_t)py, mode, aw);
            }
            continue;
        }
#endif
        if (plain && wide) { /* the top byte of the source may not be 0 (gw_color values from the game); it is
                              * cleared, as when sampling */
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
            /* A true-color image 1:1: opaque pixels are written directly when not blending, fully transparent
             * ones are skipped, and only translucent ones are blended by coverage (the result is the same as from
             * the general loop below) */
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

#ifndef GWR_RGB565_ONLY
static gwr_lit lit_values(const lit_job *t)
{
    gwr_lit to;
    memset(&to, 0, sizeof(to));
    to.normal = t->map;
    to.pixels = (const uint8_t *)t->normal;
    to.count = t->count;
    for (uint32_t i = 0; i < t->count; i++) {
        const lit_light *g = &t->light[i];
        int16_t *v = to.light[i];
        if (g->point) {
            v[0] = (int16_t)g->x;
            v[1] = (int16_t)g->y;
            v[2] = (int16_t)g->inv;
            v[3] = (int16_t)g->h;
        }
        for (int q = 0; q < 3; q++) {
            if (!g->point) {
                v[q] = (int16_t)g->l[q];
                v[4 + q] = (int16_t)g->s[q];
            }
            v[8 + q] = (int16_t)g->c[q];
        }
    }
    return to;
}

/* The same drawing operation as a primitive. */
static void put_image(const hd_job *j, int64_t X, int64_t Y, int smooth)
{
    const float F = 1.0f / 65536.0f, M = 1.0f / (float)(1 << MF);
    gwr_prim p = prim(j->c, GWR_PRIM_IMAGE, j->x0, j->y0, j->x1, j->y1);
    if (j->x0 >= j->x1 || j->y0 >= j->y1) {
        return;
    }
    p.color = j->tint;
    p.u.image.img = j->img;
    p.u.image.pixels = j->frame_px;
    p.u.image.frame = j->frame;
    p.u.image.palette = (const uint32_t *)j->pal;
    p.u.image.limit = j->limit;
    p.u.image.flags = (j->fx ? GW_FLIP_X : 0u) | (j->fy ? GW_FLIP_Y : 0u) | (j->keyed ? GW_DRAW_KEYED : 0u) |
                      (j->tinted ? GW_DRAW_TINT : 0u) | (smooth ? GW_DRAW_SMOOTH : 0u);
    p.u.image.sx = j->sx;
    p.u.image.sy = j->sy;
    p.u.image.sw = j->sw;
    p.u.image.sh = j->sh;
    p.u.image.x = (float)X * F;
    p.u.image.y = (float)Y * F;
    p.u.image.ox = (float)j->ox;
    p.u.image.oy = (float)j->oy;
    p.u.image.m00 = (float)j->m00 * M;
    p.u.image.m01 = (float)j->m01 * M;
    p.u.image.m10 = (float)j->m10 * M;
    p.u.image.m11 = (float)j->m11 * M;
    gwr_lit lit;
    if (j->lit != NULL) {
        lit = lit_values(j->lit);
        p.u.image.lit = &lit;
    }
    j->c->sink->put(j->c->sink, j->c, &p);
}
#endif

/* hd_copy_rows expanded by pixel format and blend mode. */
#ifdef GWR_RGB565_ONLY
ALWAYS_INLINE /* called only once there */
#endif
static void hd_copy(const hd_job *j, int64_t Xi, int64_t Yi, int wide)
{
#ifndef GWR_RGB565_ONLY
    if (SINK(j->c)) {
        hd_job k = *j;
        k.m00 = k.m11 = (int64_t)1 << MF;
        k.m01 = k.m10 = 0;
        put_image(&k, Xi * 65536, Yi * 65536, 0);
        return;
    }
#endif
    switch (j->c->blend) {
    case GW_BLEND_ALPHA: wide ? hd_copy_rows(j, Xi, Yi, 1, GW_BLEND_ALPHA) : hd_copy_rows(j, Xi, Yi, 0, GW_BLEND_ALPHA); break;
    case GW_BLEND_ADD: wide ? hd_copy_rows(j, Xi, Yi, 1, GW_BLEND_ADD) : hd_copy_rows(j, Xi, Yi, 0, GW_BLEND_ADD); break;
    case GW_BLEND_MULTIPLY: wide ? hd_copy_rows(j, Xi, Yi, 1, GW_BLEND_MULTIPLY) : hd_copy_rows(j, Xi, Yi, 0, GW_BLEND_MULTIPLY); break;
    default: wide ? hd_copy_rows(j, Xi, Yi, 1, GW_BLEND_NONE) : hd_copy_rows(j, Xi, Yi, 0, GW_BLEND_NONE); break;
    }
}

/* Logical coordinates of the source (an image or canvas of scale dn / dd) converted to its physical pixels:
 * round(v * dn / dd), the same as gwr_px. */
static int64_t src_px(int64_t v, int64_t dn, int64_t dd) { return dd == 1 ? v * dn : floor_div(v * dn * 2 + dd, 2 * dd); }

static void image_hd(gwr_canvas *c, const gwr_image *img, const gwr_image *normal, uint32_t dn, uint32_t dd, uint32_t frame, const gw_image_draw *d)
{
    call_cost(c);
    if (img == NULL || frame >= img->frames || dd < 1u || dn < dd || dn > 6u * dd) {
        return;
    }
    /* The block to draw (in logical pixels of the source) is intersected with the whole frame, then converted to
     * physical pixels of the source; for a source with a fractional scale, the logical size is the physical size
     * divided by the scale and rounded */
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
    /* The block in logical coordinates of the target, used by 1:1 copies at a fractional scale (below) */
#ifndef GWR_RGB565_ONLY
    int64_t lx = (int64_t)d->x + c->origin_x - d->origin_x + (sx - (has_src ? d->src.x : 0)), lsx = sx, lsw = sw;
    int64_t ly = (int64_t)d->y + c->origin_y - d->origin_y + (sy - (has_src ? d->src.y : 0)), lsy = sy, lsh = sh;
#endif
    int64_t ox = src_px((int64_t)d->origin_x - (sx - (has_src ? d->src.x : 0)), D, DD);
    int64_t oy = src_px((int64_t)d->origin_y - (sy - (has_src ? d->src.y : 0)), D, DD);
    int32_t sx1 = (int32_t)src_px(sx + sw, D, DD), sy1 = (int32_t)src_px(sy + sh, D, DD);
    sx = (int32_t)src_px(sx, D, DD);
    sy = (int32_t)src_px(sy, D, DD);
    sw = sx1 - sx;
    sh = sy1 - sy;
    int64_t s = c->snum, S = c->sden; /* scale s / S of the target */
    /* Position of the origin on the target: physical pixels, 16.16. Unless subpixel positions are requested, it lies
     * on the physical edge of a whole logical coordinate (gwr_px), aligned with the original drawing functions; an
     * asset prepared at the scale of this device is then copied exactly 1:1 */
    int64_t X, Y;
    if (d->flags & GW_DRAW_SUBPIXEL) {
        X = floor_div(((int64_t)d->x + (int64_t)c->origin_x * 65536) * s, S);
        Y = floor_div(((int64_t)d->y + (int64_t)c->origin_y * 65536) * s, S);
    } else {
        X = gwr_px(c, (int64_t)d->x + c->origin_x) * 65536;
        Y = gwr_px(c, (int64_t)d->y + c->origin_y) * 65536;
    }
    /* Limited to +-16384 physical pixels: an origin farther away can be seen only at extreme magnification, and with
     * the limit the multiplications below cannot overflow */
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
    /* Bounding box: the four corners of the block transformed to the target (physical pixels of the source -> logical
     * -> scaled and rotated -> physical pixels of the target), 16.16 */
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
    /* 1:1 (same scale, on whole physical pixels, not scaled or rotated): rows are read directly, see hd_copy_rows */
    int copy = !xform && (int64_t)D * S == s * DD && (X & 0xFFFF) == 0 && (Y & 0xFFFF) == 0;
    uint64_t area = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
    if (copy && k->hd_copy_div != 0 && WIDE(c) && img->first_char == 0 && (img->colors == 4u || img->colors == GWR_RGBA) &&
        (d->flags & (GW_DRAW_TINT | GW_FLIP_X)) == 0) {
        int rgba = img->colors == GWR_RGBA, plain = !rgba && c->blend == GW_BLEND_NONE && (d->flags & GW_DRAW_KEYED) == 0;
        charge(c, plain ? area / k->hd_copy_div : area, plain ? 1u : rgba ? k->hd_copy_rgba : k->hd_copy);
    } else {
        charge(c, area, smooth ? k->hd_smooth[c->blend != GW_BLEND_NONE] : k->hd_k * pixel_weight(c) + k->hd_a + (xform ? k->hd_xform : 0u));
    }
#ifndef GWR_RGB565_ONLY
    lit_job lit;
    lit.count = 0;
    if (normal != NULL && WIDE(c) && (d->flags & GW_DRAW_TINT) == 0 && img->first_char == 0 &&
        (img->colors == 4u || img->colors == GWR_RGBA) && normal->first_char == 0 && (normal->colors == 4u || normal->colors == GWR_RGBA) &&
        normal->width == img->width && normal->height == img->height && normal->frames == img->frames) {
        lit_lights(&lit, c, d, (2 * X + minx + maxx) >> 17, (2 * Y + miny + maxy) >> 17, x0, x1, y0, y1);
        if (lit.count != 0 && k->hd_light_div != 0) {
            charge(c, (area + lit.area) / k->hd_light_div, 1u);
        }
    }
#else
    (void)normal;
#endif
    if (DRY(c)) {
        return;
    }
    /* Inverse transform: the offset (dx, dy) from the origin on the target (physical pixels) corresponds in the
     * source to
     *   u = (dx*cos + dy*sin) / scale_x * (D*S) / (DD*s) + ox, v = (-dx*sin + dy*cos) / scale_y * (D*S) / (DD*s) + oy
     * (physical pixels of the source, whose scale is D / DD).
     * The coefficients are fixed-point numbers with MF fractional bits, and each pixel needs only additions. */
    int64_t inv_x = ((int64_t)1 << 32) / scale_x, inv_y = ((int64_t)1 << 32) / scale_y;
    int64_t m00 = (cs * inv_x * D * S / (DD * s)) >> (32 - MF), m01 = (sn * inv_x * D * S / (DD * s)) >> (32 - MF);
    int64_t m10 = (-sn * inv_y * D * S / (DD * s)) >> (32 - MF), m11 = (cs * inv_y * D * S / (DD * s)) >> (32 - MF);
    /* Start of the frame: 1 byte per pixel for indexed images, 2 for RGB565, 4 for 32-bit color and
     * true color with alpha */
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
#ifndef GWR_RGB565_ONLY
    j.frame = frame;
#endif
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
    /* Expanded once by pixel format and blend mode (the parameters are constants, so after inlining only one
     * algorithm is left); the result is the same as testing them for every pixel. */
    int wide = WIDE(c);
#ifndef GWR_RGB565_ONLY
    j.lit = NULL;
    if (lit.count != 0) {
        const int32_t fx = j.fx != (scale_x < 0) ? -1 : 1, fy = j.fy != (scale_y < 0) ? -1 : 1;
        lit.map = normal;
        lit.normal = (const uint32_t *)(const void *)normal->pixels + (size_t)frame * normal->width * normal->height;
        lit.alpha = normal->colors == GWR_RGBA;
        lit.turned = angle != 0 || fx < 0 || fy < 0;
        lit.m[0] = (int32_t)cs * fx;
        lit.m[1] = (int32_t)-sn * fy;
        lit.m[2] = (int32_t)sn * fx;
        lit.m[3] = (int32_t)cs * fy;
        j.lit = &lit;
    }
#endif
    if (copy) {
        int64_t Xi = X >> 16, Yi = Y >> 16;
#ifndef GWR_RGB565_ONLY /* the G&W always draws at scale 1 */
        if (S != 1 && (d->flags & (GW_DRAW_SUBPIXEL | GW_FLIP_X | GW_FLIP_Y)) == 0 && img->first_char == 0 && img->colors != GWR_RGBA) {
            /* Part of a canvas: the same pixels as when the whole canvas is drawn at the matching place. Rounding the
             * position of the part and its position in the canvas separately could shift it by one pixel */
            int64_t bx = gwr_px(c, lx - lsx), by = gwr_px(c, ly - lsy);
            Xi = gwr_px(c, lx);
            Yi = gwr_px(c, ly);
            j.ox = j.oy = 0;
            j.sx = (int32_t)(Xi - bx);
            j.sy = (int32_t)(Yi - by);
            j.sw = (int32_t)min64(gwr_px(c, lx + lsw) - Xi, (int64_t)img->width - j.sx);
            j.sh = (int32_t)min64(gwr_px(c, ly + lsh) - Yi, (int64_t)img->height - j.sy);
            if (j.sw <= 0 || j.sh <= 0) {
                return;
            }
        }
        if (S != 1 && (d->flags & GW_DRAW_SUBPIXEL) == 0) {
            /* A block of w logical pixels covers one physical pixel more at some positions than at others. The image has
             * only one size: where it is a pixel short, the last column (row) is drawn once more, so that neighboring
             * blocks leave no gap */
            int64_t ex = Xi - j.ox + j.sw, ey = Yi - j.oy + j.sh;
            int more_x = gwr_px(c, lx + lsw) == ex + 1, more_y = gwr_px(c, ly + lsh) == ey + 1;
            for (int i = 1; i < 4; i++) {
                if (((i & 1) && !more_x) || ((i & 2) && !more_y)) {
                    continue;
                }
                hd_job e = j;
                e.x0 = (i & 1) ? max64(x0, ex) : x0;
                e.x1 = (i & 1) ? min64(x1, ex + 1) : min64(x1, ex);
                e.y0 = (i & 2) ? max64(y0, ey) : y0;
                e.y1 = (i & 2) ? min64(y1, ey + 1) : min64(y1, ey);
                hd_copy(&e, Xi + (i & 1), Yi + (i >> 1), wide);
            }
        }
#endif
        hd_copy(&j, Xi, Yi, wide);
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        put_image(&j, X, Y, smooth);
        return;
    }
#endif
#ifdef GWR_NEON /* with NEON, nearest and bilinear sampling are expanded separately: in one shared loop, nearest
                 * sampling would be a tenth slower */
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

/* ---- Resampling true-color images by area (gwr_resample_rgba in gw_render.h): only used by devices with the modern
 * profile, not in the G&W build ---- */
#ifndef GWR_RGB565_ONLY

/* Resample a row of n source pixels to m by area: the new pixel x covers [x*n/m, (x+1)*n/m) of the source. Weights
 * are in units of 1/m source pixel, so the weights of each new pixel add up to n.
 * acc holds the four channels after premultiplying by alpha (a, r*a, g*a, b*a), each already multiplied by the
 * vertical weight; out has the same four channels. */
static void resample_row(const uint64_t *acc, uint32_t n, uint64_t *out, uint32_t m)
{
    for (uint32_t x = 0; x < m; x++) {
        uint64_t lo = (uint64_t)x * n, hi = lo + n; /* in units of 1/m */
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
        uint64_t total = (uint64_t)sw * sh; /* sum of the weights of each new pixel */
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

/* ---- Blur ---- */

static inline uint32_t expand565_px(uint32_t v)
{
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* Reading and writing for the blur: wide is a constant (4-byte 0x00RRGGBB, or RGB565 expanded to 8-bit components). */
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

/* Blur several lines side by side (lanes of them; line l starts at start + l*lane_step) with one box blur of radius r
 * each, written back in place; each line has n pixels, and neighboring pixels are step apart. Where the window goes
 * beyond the ends, the pixel at the end is used. ring keeps the original values at the left of the window that have
 * already been overwritten (r + 1 of them, used in a circle). The lines do not affect each other: a vertical blur
 * handles several neighboring columns at once, which reads and writes neighboring pixels of the same row together and
 * is easier on the cache than going column by column, with the same result. */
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
    int32_t wpos = 0; /* original value x is stored at ring[x mod (r + 1)]; value x - r is then
                       * exactly in the next slot */
    for (int32_t x = 0; x < n; x++) {
        int32_t rpos = wpos + 1 == ring_n ? 0 : wpos + 1, in = x + r + 1;
        for (int l = 0; l < lanes; l++) {
            int64_t base = start + l * lane_step, i = base + (int64_t)x * step;
            ring[l][wpos] = blur_get(pixels, wide, i);
            blur_put(pixels, wide, i,
                     ((uint32_t)sum[l][0] * inv >> 16) << 16 | ((uint32_t)sum[l][1] * inv >> 16) << 8 | ((uint32_t)sum[l][2] * inv >> 16));
            /* Move the window right by one: add x + r + 1, subtract x - r */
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
        /* Both horizontally and vertically in groups of 4 lines; a group finishes its three passes before the next
         * one starts (the lines do not affect each other), and fewer than 4 remaining lines use the scalar code */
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
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        gwr_prim p = prim(c, GWR_PRIM_BLUR, 0, 0, 0, 0);
        p.u.blur.pixels = pixels;
        p.u.blur.width = width;
        p.u.blur.height = height;
        p.u.blur.r = (int32_t)r;
        c->sink->put(c->sink, c, &p);
        return;
    }
#endif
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

/* ==== Smooth text (gwa_tfont in gwa.h, rules at draw_text_ex in gw_api.h) ==== */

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

/* The glyph table (1x, or drawn from the outlines): the bitmaps of all glyphs are in this block. */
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
/* ---- Drawing glyphs from outlines (a step-by-step C version of aaRasterize in tools/assets/aafont.go) ----
 * A quadratic curve is split evenly into line segments (their number depends on how far the curve is from its chord,
 * for an error of at most 1/64 pixel). Each segment adds its signed area to the pixels it crosses, and the coverage
 * is then summed along each row from left to right. For the scale n / d, the font unit v lies at
 * round(v * size * n * AA_SUB / (2 * upem * d)) (points are in units of 1/2 font unit), and the baseline is
 * round(baseline * n * AA_SUB / d) below the top of the line. */
#define AA_SUB 256
#define AA_FULL (2 * AA_SUB * AA_SUB)
#define AA_MAX_EM 512 /* at most this many physical pixels per em (size 85 * scale 6) */

/* a / b rounded down; b can be negative (floorDiv in Go). */
static int64_t floor_div_any(int64_t a, int64_t b)
{
    int64_t q = a / b;
    return (a % b != 0) && ((a < 0) != (b < 0)) ? q - 1 : q;
}
static int64_t round_div_any(int64_t a, int64_t b) { return floor_div_any(2 * a + b, 2 * b); }

typedef struct aa_raster {
    int64_t w, h;
    int32_t *cover, *area;
    int64_t minx, miny, maxx, maxy; /* bounding box (in local coordinates), used when measuring */
    int measure;
    int64_t ox, oy;                  /* origin of the local coordinates: subtracted from the coordinates of the edges */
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

/* One edge (global coordinates in units of 1/AA_SUB physical pixel, y pointing down): when measuring, only the
 * bounding box is updated; otherwise the origin is subtracted and the edge is accumulated. */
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

/* Turn the points of a glyph (gwa_tfont_point) into edges and pass them to aa_edge. */
static void aa_outline(aa_raster *r, const gwa_tfont_point *pt, uint32_t np, int64_t size, int64_t upem, int64_t n, int64_t d,
                       int64_t base)
{
#define TX(v) round_div_any((int64_t)(v) * size * n * AA_SUB, 2 * upem * d)
#define TY(v) (base - round_div_any((int64_t)(v) * size * n * AA_SUB, 2 * upem * d))
    for (uint32_t i = 0; i + 1 < np;) {
        if (pt[i + 1].flags & GWA_TFONT_START) {
            i++; /* this contour ends here */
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
        /* Split evenly into m parts, the curve is at most |a - 2c + b| / (4m^2) away from its chords; m is chosen so
         * that this is at most 1/64 pixel */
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

/* The points of glyph i in the outline table; returns NULL if they are invalid. */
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

/* Bounding box of a glyph at scale n / d (physical pixels): an empty glyph if w and h of r are 0. */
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
        /* Sum up the coverage row by row (0..255), and at the same time find the bounding box of the pixels that are
         * not 0 (like trimAlpha in aafont.go) */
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
        /* Trim to the bounding box: move the rows forward one by one (the destination is always before the source
         * or at the same place) */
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

/* Binary search for the index of a character by code point; returns -1 if there is none. */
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

/* Convert a 16.16 logical coordinate to physical pixels, rounded to the nearest value (the scale can be fractional). */
static int64_t tfont_px(const gwr_canvas *c, int64_t v)
{
    int64_t p = v * c->snum;
    return ((c->sden == 1u ? p : floor_div(p, c->sden)) + 32768) >> 16; /* a 64-bit division needs a
                                                                         * library call on a 32-bit CPU */
}

/* Draw the rectangle [x0, x1) x [y0, y1) of physical pixels fully covered in v (after clipping). */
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
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        put_fill(c, x0, y0, x1, y1, v);
        return;
    }
#endif
    for (int64_t y = y0; y < y1; y++) {
        for (int64_t x = x0; x < x1; x++) {
            put_cov(c, y * c->width + x, 256u, v);
        }
    }
}

/* One glyph: a bitmap of w x h (each pixel is enlarged to a k x k block) with its top left corner at the physical
 * pixel (x0, y0). If r is greater than 0, the outline is drawn: each pixel takes the maximum coverage within r
 * (dx^2 + dy^2 <= r^2 + r). */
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
    if (DRY(c)) {
        return;
    }
#ifndef GWR_RGB565_ONLY
    if (SINK(c)) {
        gwr_prim p = prim(c, GWR_PRIM_GLYPH, cx0, cy0, cx1, cy1);
        p.color = v;
        p.u.glyph.bits = bits;
        p.u.glyph.w = (int32_t)w;
        p.u.glyph.h = (int32_t)h;
        p.u.glyph.x = (int32_t)x0;
        p.u.glyph.y = (int32_t)y0;
        p.u.glyph.k = (int32_t)k;
        p.u.glyph.r = (int32_t)r;
        c->sink->put(c->sink, c, &p);
        return;
    }
#endif
    if (r == 0) {
        /* No outline: each row is written expanded by blend mode (the same as put_cov pixel by pixel); when k is 1,
         * pixels are read directly by index */
        uint32_t a = c->blend_weight;
        /* The loop variables have the native word size: 64-bit indices and divisions are expensive on a 32-bit
         * CPU (a division needs a library call). The row of the glyph advances by one every k rows instead of
         * dividing for each row (skipping the division when k == 1 would not help: the compiler merges it back
         * into a division by k). */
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
    /* Outline: row dy takes the part with |dx| <= hw[dy] (that is dx^2 + dy^2 <= r^2 + r); the half width of each
     * row is computed first */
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

/* Draw the whole text once: (x, y) is the left end of the top of the first line (16.16 logical coordinates with the
 * drawing origin already added), and r is the width of the outline in physical pixels (0 draws no outline). */
static void tfont_pass(gwr_canvas *c, const gwr_tfont *f, const char *text, int64_t x, int64_t y, int64_t r, uint32_t v)
{
    /* Scale 1: the 1x glyphs; scale greater than 1: the set drawn at exactly this scale (hd), or without one the 1x
     * glyphs enlarged (whole-number scales) or drawn 1:1 (fractional scales) */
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
            /* A character that is not in the font: a hollow box, missing - 1 wide, with one logical pixel left free
             * above and below, its lines one logical pixel wide */
            if (r == 0) {
                int64_t bx0 = tfont_px(c, pen), bx1 = tfont_px(c, pen + f->missing - 65536);
                int64_t by0 = tfont_px(c, top + 65536), by1 = tfont_px(c, top + line - 65536);
                int64_t t = max64(1, (int64_t)((c->snum * 2u + c->sden) / (2u * c->sden))); /* the lines of the box are
                                                                                             * one logical pixel wide */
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
