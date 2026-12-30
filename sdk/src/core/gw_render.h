/* Software renderer: draws the gfx operations of gw_api into a framebuffer. The Host Runtime and the firmware share
 * this code, so screenshots are identical pixel by pixel on both.
 * It allocates no memory and depends on nothing except libc.
 *
 * The pixel format follows the profile (GW_TIER_* in gw_common.h): RGB565 on the classic profile (2 bytes per pixel),
 * 0x00RRGGBB on the modern profile (4 bytes).
 * A "native value" is a value in the pixel format of the canvas. On the classic profile a color is truncated to RGB565
 * as soon as it comes in, so its pictures are identical pixel by pixel to those from when there was only RGB565.
 * The G&W firmware is compiled with -DGWR_RGB565_ONLY and contains only the code of the classic profile. */
#ifndef GW_RENDER_H
#define GW_RENDER_H

#include "gw/gw_api.h"

/* One of the values of gwr_image.colors: each pixel of the true-color image is a 4-byte 0xAARRGGBB (straight alpha,
 * HD images), and it is only drawn by sampling at physical pixels. */
#define GWR_RGBA 5u

/* A parsed image; the pixels point directly into the asset data.
 *   - Indexed images (assets): first_char is not 0, pixels are indices, and colors is the number of colors in the
 *     image's own palette (0 means that the palette of the canvas is used). The palette lies directly before pixels,
 *     and its entries are native values of the canvas (see gwa.h: game packages of the classic profile store RGB565,
 *     those of the modern profile 32 bits).
 *   - True-color images (canvases, pixel blocks computed by the game): first_char is 0, and colors is the number of
 *     bytes per pixel: 2 is RGB565 (canvases of the classic profile), 4 is 0x00RRGGBB (canvases of the modern
 *     profile, or gw_color values from the game).
 * Reason: the structure has to fit in the 16 bytes that the image cache reserves, so there is no room for another
 * field. */
typedef struct gwr_image {
    uint16_t width;
    uint16_t height;
    uint16_t frames;
    uint8_t first_char;   /* When used as a font, the character of frame 0, with 0 already replaced by 32; 0
                           * means a true-color image */
    uint8_t colors;
    const uint8_t *pixels;
} gwr_image;

/* Canvas: pixels are stored as physical pixels. The scale snum / sden is how many physical pixels one logical pixel
 * covers (gw_api.h, "Screen modes"); it can be fractional (9/2 on a 1080-line screen). The logical coordinate v lies
 * on the edge of physical pixel gwr_px(c, v) = round(v * scale), and neighboring logical pixels share that edge.
 * Coordinates and the drawing origin are logical; the clip rectangle is stored twice, in physical pixels (converted
 * with gwr_px) and in logical pixels.
 * When the scale is greater than 1 (only on 4-byte canvases), the original drawing functions first draw logical
 * pixels into the scratch area stage (of the logical size; what has not been drawn is GWR_STAGE_EMPTY). Afterwards
 * the range that was drawn is enlarged block by block (with a fractional scale some blocks are one pixel wider than
 * others) and written to the physical pixels with the blend mode, and the scratch area is made empty again. Reason:
 * the large body of original drawing code does not have to change. HD drawing (fill_shape, images sampled at physical
 * pixels) draws the physical pixels directly. */
typedef struct gwr_canvas {
    void *pixels;         /* width x height native values, stored row by row */
    int32_t width;        /* Physical pixels */
    int32_t height;
    uint8_t bpp;          /* Bytes per pixel: 2 (classic profile, RGB565) or 4 (modern profile, 0x00RRGGBB) */
    uint8_t scale;        /* The scale rounded up (1-6): used to tell whether this is an HD target and to choose the
                           * density of glyphs and assets */
    uint16_t snum, sden;  /* The exact scale snum / sden (sden is 1 for whole-number scales) */
    int32_t lw, lh;       /* Logical size (the same as width and height when the scale is 1) */
    int32_t lclip_x0, lclip_y0, lclip_x1, lclip_y1; /* Logical clip rectangle (used when the original drawing
                                                     * functions draw into the scratch area) */
    int32_t clip_x0, clip_y0, clip_x1, clip_y1; /* Half-open range [x0, x1) x [y0, y1), in physical pixels */
    int32_t origin_x, origin_y;                 /* Drawing origin (logical pixels): added to all coordinates except
                                                 * those of clear and the clip rectangle */
    uint8_t blend;                              /* GW_BLEND_* */
    uint16_t blend_weight;                      /* Blend weight: 0..32 on the classic profile, 0..256 on the modern
                                                 * profile, converted from the opacity (see gw_api.h) */
    uint32_t cost;                              /* Draw cost: units accumulated by the operations drawn so far (rules
                                                 * below), limited to UINT32_MAX */
    const struct gwr_costs *costs;              /* Weights for counting the draw cost (the set that was
                                                 * selected at gwr_init) */
#ifndef GWR_RGB565_ONLY
    uint8_t dry;                                /* Not 0: only count the draw cost, exactly as when drawing, and touch
                                                 * no pixels (pixels and stage may be NULL). Used while the drawing is
                                                 * recorded (gw_list.h); only on 4-byte canvases with
                                                 * GWR_COSTS_STD */
    struct gwr_sink *sink;                      /* Not NULL: hand over primitives instead of writing pixels (gwr_sink
                                                 * below). Needs stage at every scale; only on 4-byte canvases */
    const struct gwr_canvas *whole;             /* Inside the renderer: the canvas this one stands in for */
#endif
    uint32_t *stage;                            /* Scratch area when the scale is greater than 1: lw x lh values */
    int32_t dirty_x0, dirty_y0, dirty_x1, dirty_y1; /* Range of the canvas that one drawing operation has drawn (for
                                                     * the scratch area, in logical pixels) */
    union {                                     /* Native values of the palette: p16 on the classic profile, p32
                                                 * on the modern profile */
        uint16_t p16[256];
        uint32_t p32[256];
    } palette;
} gwr_canvas;

#ifndef GWR_RGB565_ONLY
/* What a canvas with a sink draws (gwr_canvas.sink, used to draw with a GPU: gw_gpu.h): positions are already clipped and
 * in physical pixels, with the same rounding as when the renderer writes the pixels itself. Everything the pointers
 * lead to is only valid during the call.
 * FILL: color. SHAPE: fill_shape. IMAGE: one frame sampled at physical pixels. GLYPH: smooth text. BLOCK: what one of
 * the original drawing functions has left in the scratch area, each value covers a whole logical pixel.
 * BLUR: blur the canvas whose pixels are u.blur.pixels. */
enum { GWR_PRIM_FILL, GWR_PRIM_SHAPE, GWR_PRIM_IMAGE, GWR_PRIM_GLYPH, GWR_PRIM_BLOCK, GWR_PRIM_BLUR };
/* The light of an IMAGE. For each light 12 values, the same numbers the CPU works with (lit_light in gw_render.c):
 *   a lamp: x, y (physical pixels), 127 * 4096 / radius, height in 1/127 of the radius (above 0);
 *   a direction: to the light, 0; halfway between the light and the player, 0;
 *   then for both, from the 9th on: blue, green, red. */
typedef struct gwr_lit {
    const gwr_image *normal;            /* the normal map, laid out like the image */
    const uint8_t *pixels;              /* this frame */
    uint32_t count;                     /* 1..GW_LIGHTS_MAX */
    int16_t light[GW_LIGHTS_MAX][12];
} gwr_lit;

typedef struct gwr_prim {
    uint32_t kind;
    int32_t x0, y0, x1, y1; /* The pixels to look at: [x0, x1) x [y0, y1), never empty (0 for BLUR) */
    uint32_t blend, weight; /* GW_BLEND_*; 0..256 (256 without blending) */
    uint32_t color;         /* FILL, GLYPH; IMAGE with GW_DRAW_TINT */
    union {
        struct {
            uint8_t kind, edge_curve, paint, paint_curve;
            uint8_t opacity0, opacity1;     /* of the two colors */
            uint32_t color0, color1;
            float ax, ay, bx, by, cx, cy;   /* RECT: center, half width and height; CIRCLE: center; LINE: both ends;
                                             * TRIANGLE: three corners, the inside on the right of each edge */
            float r, stroke, feather;
            float gx, gy, gdx, gdy;         /* LINEAR: start and direction; RADIAL: center, and the radius in gdx */
        } shape;
        struct {
            const gwr_image *img;
            const uint8_t *pixels;          /* this frame */
            uint32_t frame;
            const uint32_t *palette;        /* indexed images: index i has palette[i]; 0 and above limit is not drawn */
            uint32_t limit;
            uint32_t flags;                 /* GW_FLIP_*, GW_DRAW_KEYED, _TINT, _SMOOTH */
            int32_t sx, sy, sw, sh;         /* the block of the frame */
            float x, y, ox, oy;             /* the origin on the target, and in the block */
            const gwr_lit *lit;             /* NULL: without light */
            uint32_t logical;               /* the target is looked at in whole logical pixels: all of x, y, dx, dy are
                                             * logical, taken at the center of the logical pixel */
            float m00, m01, m10, m11;       /* target to block: u = m00 * dx + m01 * dy + ox, v = m10 * dx + m11 * dy + oy */
        } image;
        struct {
            const uint8_t *bits;            /* w x h coverage values, each enlarged to k x k pixels */
            int32_t w, h, x, y;             /* the top left corner on the target */
            int32_t k, r;                   /* r > 0: the outline, the largest coverage within r */
        } glyph;
        struct {
            const uint32_t *pixels;         /* the value of the logical pixel (x, y); GWR_STAGE_EMPTY is not drawn */
            int32_t stride, x, y, w, h;
        } block;
        struct {
            void *pixels;
            int32_t width, height, r;
        } blur;
    } u;
} gwr_prim;
typedef struct gwr_sink {
    void (*put)(struct gwr_sink *s, const gwr_canvas *c, const gwr_prim *p); /* the target is the canvas with c->pixels */
} gwr_sink;
#endif

/* The physical pixel on whose edge the logical coordinate v (can be negative) lies: round(v * snum / sden), which is
 * v * snum for whole-number scales. */
static inline int64_t gwr_px(const gwr_canvas *c, int64_t v)
{
    if (c->sden <= 1u) {
        return v * c->snum;
    }
    int64_t n = v * c->snum * 2 + c->sden, d = 2 * (int64_t)c->sden;
    return n >= 0 ? n / d : -((-n + d - 1) / d);
}

/* A pixel of the scratch area that has not been drawn: native values only use the low 24 bits, so none can equal it. */
#define GWR_STAGE_EMPTY 0xFFFFFFFFu

/* Draw cost: an estimate of the cost of software rendering on the CPU, used to check the draw budget of each frame. It
 * is computed from the area, the number of rows and so on that an operation covers, not timed pixel by pixel.
 * The relative speed of the ways of drawing differs a lot between CPUs (on the Cortex-M7 of the G&W, 64-bit arithmetic
 * and the overhead of each call are much more expensive), so every device has its own set of weights (gwr_costs,
 * measured on the device), and draw cost and budget are numbers for that device. The same sequence of drawing commands
 * gives the same number everywhere for the same device (gw test on the desktop selects the same set with draw_costs in
 * the device profile file). This is how each item is counted, with the weights used in parentheses:
 *   - every drawing call (call); horizontal runs (solid fills of rectangles, circles and triangles): one per row for
 *     each run (span), and fill[blend mode] per pixel; pixels of all other ways of drawing are multiplied by the
 *     weight of the blend mode (px[blend mode]) as described below;
 *   - clear counts 1 for every clear_div pixels; one-pixel lines px + line_px per pixel; circles add circle_row for
 *     each row, triangles tri_row for each row;
 *   - images are counted as whole blocks (including transparent pixels): blit_k * px + blit_a per pixel and blit_row
 *     per row; when scaled or rotated, the bounding box counts xform_k * px + xform_a per pixel, and pixels that are
 *     really drawn add xform_drawn;
 *   - system font dot_k * px + dot_a per dot; image fonts font_k * px + font_a for the whole block of each glyph;
 *     gradient fills grad_k * px + grad_a per pixel; tile layers tile_k * px + tile_a per pixel of the tiles that are
 *     not empty, tile_run for each run (the part of one tile in one row), tile_empty for each run of an empty cell,
 *     and tile_row for each row that lies on the map;
 *   - on targets with a scale greater than 1, the original drawing functions are counted in physical pixels: the
 *     number computed above for logical pixels (without call) times the square of the scale, with no blending in the
 *     scratch area;
 *   - HD drawing is counted by the physical pixels in the bounding box: fill_shape shape_px per pixel, plus shape_grad
 *     for a gradient, shape_feather for a soft edge and shape_stroke for a border (if shape_sum is 0, only the largest
 *     of the three), plus (px - 1) * shape_blend when blending, plus shape_edge per pixel of the width plus the height
 *     of the bounding box (shape_line_edge for line segments);
 *     images sampled at physical pixels hd_k * px + hd_a per pixel for the nearest pixel, plus hd_xform when scaled or
 *     rotated, and for bilinear sampling hd_smooth[0] without blending and hd_smooth[1] with blending; canvas blur is
 *     blur per pixel;
 *     when hd_copy_div is not 0, 1:1 true-color images and HD canvases on a 32-bit canvas (not flipped left to right,
 *     not tinted) cost less: an opaque copy is 1 unit per hd_copy_div pixels, opaque with blending or a color key is
 *     hd_copy per pixel, and with alpha hd_copy_rgba per pixel;
 *     lit images add 1 unit per hd_light_div pixels of the bounding box, and again for every light, counting only where a
 *     lamp reaches;
 *     smooth text tfont_k * px + tfont_a for the whole block of each glyph, and for an outline that times (2r + 1) *
 *     tfont_outline. */
typedef struct gwr_costs {
    uint32_t call, span, clear_div, fill[4], px[4]; /* fill and px are indexed by GW_BLEND_* */
    uint32_t line_px, circle_row, tri_row;
    uint32_t blit_k, blit_a, blit_row, xform_k, xform_a, xform_drawn;
    uint32_t dot_k, dot_a, font_k, font_a, grad_k, grad_a, tile_k, tile_a, tile_run, tile_empty, tile_row;
    uint32_t shape_px, shape_grad, shape_feather, shape_stroke, shape_sum, shape_blend, shape_edge, shape_line_edge;
    uint32_t hd_k, hd_a, hd_xform, hd_smooth[2], hd_copy_div, hd_copy, hd_copy_rgba, hd_light_div, blur, tfont_k, tfont_a, tfont_outline;
} gwr_costs;

/* The sets of weights (draw_costs in the device profile file profile.json):
 * GWR_COSTS_STD comes from measurements on the RG34XX (docs/target-rg34xx.md): in real pictures one unit is about
 * 9 ns, so the budget of 1200000 units is about 11 ms; every device without draw_costs uses it. GWR_COSTS_GNW comes
 * from measuring each item on the G&W (docs/target-hardware.md): 1 unit is about 1 pixel of an opaque full-screen
 * fill (about 2.3 cycles). */
#define GWR_COSTS_STD 0u
#define GWR_COSTS_GNW 1u
extern const gwr_costs gwr_costs_table[2];
/* Which set the canvases of later gwr_init calls use (GWR_COSTS_STD for an unknown number); the platform calls it
 * once at startup according to the device parameters. */
void gwr_select_costs(uint32_t id);

/* Default palette: 0 is transparent, 1-15 are the named colors (the same as GW_BLACK and so on in gw.h), 16-231 are a
 * 6x6x6 color cube, 232-255 are 24 levels of gray. */
void gwr_default_palette(gw_color out[256]);

/* Initialize a canvas: bpp is the number of bytes per pixel (2 or 4); default palette, the clip rectangle is the
 * whole screen, origin (0, 0), no blending, draw cost 0. */
void gwr_init(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp);

/* The native value of a color on this canvas; and the reverse, a native value expanded to 0xRRGGBB (for RGB565 the
 * high bits are copied into the low bits). */
uint32_t gwr_native(const gwr_canvas *c, gw_color color);
gw_color gwr_color(const gwr_canvas *c, uint32_t native);

/* Check the asset data and fill in img. Returns -1 if the data is invalid. */
int gwr_image_parse(gwr_image *img, const void *data, uint32_t len);

void gwr_clear(gwr_canvas *c, gw_color color);
void gwr_fill_rect(gwr_canvas *c, gw_rect rect, gw_color color);
void gwr_set_clip(gwr_canvas *c, gw_rect rect);
void gwr_set_palette(gwr_canvas *c, const gw_color *colors, uint32_t first, uint32_t count);
void gwr_draw_image(gwr_canvas *c, const gwr_image *img, uint32_t frame, int32_t x, int32_t y, uint32_t flags);
/* A parsed bitmap font (gwa_font in gwa.h): the data points directly into the asset. The structure has to fit in the
 * 16 bytes that the font cache reserves. */
typedef struct gwr_font {
    const uint8_t *data; /* gwa_font header */
    uint16_t height;
    uint16_t glyphs;
    uint16_t missing;
} gwr_font;

/* Check a font asset and fill in font (code points in ascending order, all bitmaps inside the data). Returns -1
 * if the data is invalid. */
int gwr_font_parse(gwr_font *font, const void *data, uint32_t len);
/* Draw UTF-8 text with a bitmap font / ASCII text with the large system font (rules at draw_text in gw_api.h). */
void gwr_draw_text_font(gwr_canvas *c, const gwr_font *font, int32_t x, int32_t y, const char *text, gw_color color);
void gwr_draw_text_large(gwr_canvas *c, int32_t x, int32_t y, const char *text, gw_color color);
/* Width of the longest line of text drawn with a bitmap font. */
int32_t gwr_text_width_font(const gwr_font *font, const char *text);
/* Bitmap of one glyph: font->height rows of (width + 7) / 8 bytes, highest bit on the left; advance is how many
 * pixels the pen moves right.
 * Returns NULL if the character is not in the font, with width 0 and advance font->missing. Used by the system
 * interface to draw text at its own scale. */
const uint8_t *gwr_font_glyph(const gwr_font *font, uint32_t code, int32_t *width, int32_t *advance);
/* Decode one UTF-8 character from *s and move *s past it; an invalid byte decodes to 0xFFFD and
 * consumes only one byte. */
uint32_t gwr_utf8_next(const char **s);

/* Smooth text (gwa_tfont in gwa.h): the header and the character table are read first (data); the 1x glyph table is
 * read when it is needed (block); with outlines, hd mode draws a set of glyphs at the scale of the target (hd,
 * gwr_tfont_raster). The pointers point directly into the asset or into memory given by the caller. */
typedef struct gwr_tfont {
    const uint8_t *data;  /* Header and character table */
    const uint8_t *block; /* 1x glyph table and bitmaps; NULL if they have not been read */
    uint32_t block_len;
    const uint8_t *hd;    /* Glyph table and bitmaps drawn at scale hd_n / hd_d, in the same format as block;
                           * NULL if there are none */
    uint32_t hd_len;
    uint16_t hd_n, hd_d;
    uint16_t glyphs;
    uint16_t line;
    int32_t missing;
} gwr_tfont;

/* Check the header and the character table (len is the number of bytes read, at least up to the end of the character
 * table) and fill in f, with the other blocks empty. Returns -1 if the data is invalid. */
int gwr_tfont_parse(gwr_tfont *f, const void *data, uint32_t len);
/* Position and length in the asset of the 1x glyph table (outline is 0) or the outline table (outline is 1) (size is
 * the number of bytes of the whole asset); returns -1 if there is none. */
int gwr_tfont_block_range(const gwr_tfont *f, int outline, uint32_t size, uint32_t *offset, uint32_t *len);
/* Check the 1x glyph table that was read and attach it to f. Returns -1 if the data is invalid. */
int gwr_tfont_set_block(gwr_tfont *f, const void *block, uint32_t len);
#ifndef GWR_RGB565_ONLY
/* Memory needed to draw all glyphs at scale n / d: *out is the number of bytes of the finished glyph table and
 * bitmaps (an upper limit), *scratch the number of bytes needed temporarily while drawing one glyph.
 * outline is the outline table that was read (len bytes). Returns -1 if the outlines are invalid or too large. */
int gwr_tfont_raster_size(const gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, uint32_t *out,
                          uint32_t *scratch);
/* Draw all glyphs at scale n / d into out (the number of bytes given by gwr_tfont_raster_size, aligned to 4 bytes)
 * and attach them to hd of f. The algorithm is the same as in tools/assets/aafont.go: at whole-number scales the
 * result is byte-identical to what gw pack draws. */
int gwr_tfont_raster(gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, void *out, uint32_t out_len,
                     void *scratch, uint32_t scratch_len);
#endif
/* Draw UTF-8 text with smooth text / measure the width of the longest line (16.16 logical pixels). For the rules see
 * draw_text_ex and text_width_ex in gw_api.h.
 * A target of scale 1 uses the 1x glyphs; at a greater scale hd is used if it has exactly that scale, otherwise the
 * 1x glyphs are enlarged (whole-number scales) or drawn 1:1 (fractional scales).
 * If the block it needs has not been read, only the hollow boxes of characters that are not in the font are drawn.
 * Draw cost: each glyph counts by its physical pixels inside the clip rectangle (for the weights see "Draw cost"
 * above), times 2r + 1 for an outline (r is the width of the outline in physical pixels); shadow and outline are each
 * counted as one more pass. */
void gwr_draw_text_tfont(gwr_canvas *c, const gwr_tfont *f, const char *text, const gw_text_draw *d);
gw_fixed gwr_text_width_tfont(const gwr_tfont *f, const char *text);

/* Wrap a block of true-color pixels as an image with one frame: RGB565 if bpp is 2 (canvases of the classic profile),
 * 0x00RRGGBB if it is 4. */
void gwr_image_pixels(gwr_image *img, const void *pixels, uint32_t width, uint32_t height, uint32_t bpp);
/* For the rules of everything below see the gfx functions of the same names in gw_api.h. */
void gwr_fill_gradient(gwr_canvas *c, gw_rect rect, gw_color from, gw_color to, uint32_t flags);
/* tiles is the parsed tile image (layer->tiles is not used). */
void gwr_draw_tile_layer(gwr_canvas *c, const gwr_image *tiles, const gw_tile_layer *layer);
void gwr_set_origin(gwr_canvas *c, int32_t x, int32_t y);
void gwr_set_blend(gwr_canvas *c, uint32_t mode, uint32_t alpha);
void gwr_draw_line(gwr_canvas *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color);
void gwr_draw_rect(gwr_canvas *c, gw_rect rect, gw_color color);
void gwr_draw_circle(gwr_canvas *c, int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill);
void gwr_fill_triangle(gwr_canvas *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color color);
void gwr_draw_image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *draw);
void gwr_draw_tiles(gwr_canvas *c, const gwr_image *tiles, const uint8_t *map, uint32_t map_w,
                    uint32_t map_h, int32_t x, int32_t y);
void gwr_draw_text(gwr_canvas *c, int32_t x, int32_t y, const char *text, gw_color color);
/* Draw text with an image as a monospaced font (rules at draw_text in gw_api.h). */
void gwr_draw_text_image(gwr_canvas *c, const gwr_image *font, int32_t x, int32_t y, const char *text, gw_color color);

/* ---- HD (gw_api.h, "Screen modes") ---- */

/* Set the scale num / den (1 to 6), the logical size lw x lh and the scratch area (required if the scale is
 * greater than 1: lw x lh values, all GWR_STAGE_EMPTY); the clip rectangle is reset to the whole canvas. width and
 * height have to be exactly gwr_px(lw) and gwr_px(lh); if the requirements are not met or the canvas has 2-byte
 * pixels, the scale is 1. */
void gwr_set_scale(gwr_canvas *c, uint32_t num, uint32_t den, int32_t lw, int32_t lh, uint32_t *stage);
/* Resample a true-color image of sw x sh (0xAARRGGBB, straight alpha) to dw x dh: each new pixel is the average of
 * the old pixels it covers, weighted by area; colors are also weighted by alpha (transparent pixels do not bring in
 * their color); rounded to the nearest value. Enlarging works by area in the same way. All arithmetic is on integers;
 * sw and dw are at most 2048.
 * On screens with a fractional scale, an HD image is resampled once to the scale of this device when it is first
 * used, and after that it is copied 1:1 (docs/sdk-and-abi.md). */
void gwr_resample_rgba(const uint32_t *src, uint32_t sw, uint32_t sh, uint32_t *dst, uint32_t dw, uint32_t dh);
/* Draw one frame of an image whose own scale (an HD canvas or an HD image) is inum / iden; gwr_draw_image_ex
 * is the same with 1 / 1. */
void gwr_draw_image_scaled(gwr_canvas *c, const gwr_image *img, uint32_t inum, uint32_t iden, uint32_t frame,
                           const gw_image_draw *d);
/* The same, lit by the lights in d with the normal map normal (rules at gw_image_draw; d must be long enough to have
 * them). Drawn without light when normal is NULL or does not have the size, frames and scale of img. Every pixel depends
 * only on its position on the target, not on the clip rectangle, so a picture can be drawn in bands. */
void gwr_draw_image_lit(gwr_canvas *c, const gwr_image *img, const gwr_image *normal, uint32_t inum, uint32_t iden,
                        uint32_t frame, const gw_image_draw *d);
void gwr_fill_shape(gwr_canvas *c, const gw_shape *s);
/* Blur a block of pixels (width x height native values of bpp bytes each, scale snum / sden) (rules at canvas_blur in
 * gw_api.h); the draw cost is counted on c. */
void gwr_blur(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp, uint32_t snum, uint32_t sden,
              gw_fixed radius);

#endif
