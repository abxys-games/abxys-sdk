/* The ABI between games and the system (v2): the entry function, the events and the tables of system service functions.
 * A game exports only gw_main and reaches every system service through the const gw_api* passed to it.
 * Resources are integer handles, and the API never exposes pointers internal to the system. If privilege separation is
 * added later, only the entry has to change to an SVC.
 * The versioning rules are in gw_common.h. */
#ifndef GW_API_H
#define GW_API_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

/* ---- Basic types ---- */

typedef uint32_t gw_handle;        /* Resource handle; 0 means invalid */
/* Color: 0xRRGGBB, 8 bits each for red, green and blue; the top byte is unused. The classic profile draws in RGB565
 * (the high bits of each component), the modern profile in 8 bits per component. */
typedef uint32_t gw_color;
typedef int32_t  gw_fixed;         /* 16.16 fixed point */

typedef struct gw_rect {
    int16_t x, y, w, h;
} gw_rect;

/* ---- Lifecycle events ---- */

typedef uint32_t gw_event;
#define GW_EVENT_INIT           1u  /* Initialize */
#define GW_EVENT_UPDATE         2u  /* Fixed-step logic update; its rate is the frame rate the game declares */
#define GW_EVENT_RENDER         3u  /* Draw */
#define GW_EVENT_SUSPEND        4u  /* Reserved, not sent at present: the game does not run during sleep, and its memory
                                     * and picture are kept */
#define GW_EVENT_RESUME         5u  /* After waking from sleep, before the next frame */
#define GW_EVENT_LOW_BATTERY    6u  /* Battery low (the system does not send it yet) */
#define GW_EVENT_EXIT_REQUESTED 7u  /* About to exit; save now, the time is limited */
#define GW_EVENT_SHUTDOWN       8u  /* The game ends */
#define GW_EVENT_MENU_CLOSED    9u  /* The system menu (GAME key) was closed and the next frame is about to run; a game
                                     * can use it to count down before it resumes */
#define GW_EVENT_SEAT_LEFT      10u /* ABI 2.13: in a match, seat arg disconnected or left; sent before the next frame.
                                     * The game lets the CPU play that seat to the end */

/* ---- Logical buttons (bit mask) ---- */

#define GW_BUTTON_UP     (1u << 0)
#define GW_BUTTON_DOWN   (1u << 1)
#define GW_BUTTON_LEFT   (1u << 2)
#define GW_BUTTON_RIGHT  (1u << 3)
#define GW_BUTTON_A      (1u << 4)
#define GW_BUTTON_B      (1u << 5)
#define GW_BUTTON_START  (1u << 6)
#define GW_BUTTON_SELECT (1u << 7)
/* Buttons that only the modern profile has. Every modern handheld has X, Y, L1 and R1; L2 and R2 may be missing (check
 * with buttons_available). */
#define GW_BUTTON_X      (1u << 8)
#define GW_BUTTON_Y      (1u << 9)
#define GW_BUTTON_L1     (1u << 10)
#define GW_BUTTON_R1     (1u << 11)
#define GW_BUTTON_L2     (1u << 12)
#define GW_BUTTON_R2     (1u << 13)

/* ---- Sub-tables ----
 * Each sub-table starts with size, the number of bytes of that sub-table in the system's implementation. Before calling
 * a field, use GW_HAS(table, field) to check that the system's sub-table is long enough. Fields are only ever appended,
 * never reordered or removed. */

#define GW_HAS(table, field) \
    ((table)->size >= offsetof(__typeof__(*(table)), field) + sizeof((table)->field))

/* ---- Constants and parameters for drawing (how to use them is described in gw_gfx_api) ---- */

#define GW_FLIP_X    (1u << 0)
#define GW_FLIP_Y    (1u << 1)
#define GW_DRAW_TINT (1u << 2) /* draw_image_ex: draw every opaque pixel of the image in tint (white flash, shadow,
                                * silhouette) */
#define GW_DRAW_KEYED (1u << 3) /* draw_canvas, draw_pixels: pixels whose color equals GW_COLOR_KEY are transparent */
/* ABI 2.1, for draw_image_ex, draw_canvas and draw_pixels: sample at the physical pixels of the target (for the scale
 * see "Screen modes" below).
 *   GW_DRAW_SUBPIXEL: x and y are 16.16 logical coordinates and may fall between pixels; samples the nearest pixel.
 *   GW_DRAW_SMOOTH: bilinear sampling, smooth when scaled or rotated, with edges translucent by coverage. x and y are
 *     still integers unless GW_DRAW_SUBPIXEL is set too.
 * With neither flag: if the scales of source and target are both 1, drawing is the same as it was before ABI 2.1; if
 * the scale of the target is greater than 1, each logical pixel is sampled once and drawn as one solid block.
 * A source (an HD canvas) with a scale greater than 1 is always sampled at physical pixels. */
#define GW_DRAW_SUBPIXEL (1u << 4)
#define GW_DRAW_SMOOTH   (1u << 5)
/* ABI 2.20: lamps shine on the whole image from where they are seen from its middle, instead of from each pixel. This is
 * cheaper, and only this way (and with lights that are directions) do shiny surfaces get highlights. For characters and
 * objects; leave it out for the ground. */
#define GW_DRAW_LIT_WHOLE (1u << 6)
#define GW_COLOR_KEY  ((gw_color)0xFF00FF) /* Magenta: the color treated as transparent in canvases and pixel blocks (on
                                            * classic profile canvases the values are compared after truncation to
                                            * RGB565) */

#define GW_GRADIENT_HORIZONTAL (1u << 0) /* fill_gradient: change from left to right; without it, from top to bottom */
#define GW_GRADIENT_DITHER     (1u << 1) /* fill_gradient: 4x4 ordered dithering, reduces the RGB565 color banding of
                                          * the classic profile; the modern profile does not need it and ignores it */

/* Cells of a tile layer (map of draw_tile_layer, 16 bits per cell): the low 12 bits n draw frame n-1 of the tile image,
 * 0 is empty; there are also flip bits. */
#define GW_TILE_INDEX  0x0FFFu
#define GW_TILE_FLIP_X 0x1000u
#define GW_TILE_FLIP_Y 0x2000u
#define GW_TILES_WRAP  (1u << 0) /* draw_tile_layer: the map repeats endlessly in both directions (looping scrolling
                                  * backgrounds) */

/* Parameters of draw_tile_layer. With everything 0 except size, tiles, map, map_w and map_h, the whole map is drawn
 * starting at the top left corner of the target. */
typedef struct gw_tile_layer {
    uint32_t size;             /* sizeof(gw_tile_layer); later parameters are added at the end */
    gw_handle tiles;           /* Tile image: one tile per frame; the size of a tile is the size of a frame */
    const uint16_t *map;       /* map_w x map_h cells, stored row by row */
    uint16_t map_w, map_h;
    gw_rect dest;              /* The rectangle of the target to draw in (affected by the drawing origin); if w or h is
                                * 0, the whole target */
    int32_t scroll_x, scroll_y;/* The map pixel that is at the top left corner of dest (scrolling) */
    const int16_t *line_scroll;/* Optional: an additional horizontal offset for each row of dest (dest.h entries), for
                                * waves, parallax or a ground in perspective; NULL means none */
    uint32_t flags;            /* GW_TILES_WRAP */
} gw_tile_layer;

#define GW_BLEND_NONE  0u /* Overwrite */
#define GW_BLEND_ALPHA 1u /* Translucent */
#define GW_BLEND_ADD   2u /* Brighten (glow, sparks) */
#define GW_BLEND_MULTIPLY 3u /* Multiply (darkening, light masks, tinting): white changes nothing, black gives black */

typedef struct gw_image_info {
    uint16_t width, height; /* Size of one frame */
    uint16_t frames;
    uint16_t reserved;
} gw_image_info;

/* ABI 2.20: one light for normal and lights of gw_image_draw. x, y, z and radius are 16.16.
 * With a radius it is a lamp: x and y are its position in the coordinates of the target, like the position of the image,
 * z is how high it hangs above the picture (counted as at least a quarter of the radius and at most the radius), and it fades
 * out to nothing at the radius (at most 2000 logical pixels).
 * Without a radius it is a direction, the same everywhere: (x, y, z) points from the picture to the light, x to the right,
 * y down, z towards the player; only the ratio counts. */
typedef struct gw_light {
    gw_fixed x, y, z, radius;
    gw_color color;
    uint32_t strength; /* 256 is the color as it is, 0 is off; the result is limited to white */
} gw_light;
#define GW_LIGHTS_MAX 8u

/* Parameters of draw_image_ex. With everything 0 except size, x and y, it draws the whole frame, like draw_image.
 * How it is drawn: the block src is taken out of the frame and flipped according to flags; the point (origin_x,
 * origin_y) of the block is placed at (x, y) on the screen, and the block is first scaled around that point, then
 * rotated around it. Scaling and rotation sample the nearest pixel, without smoothing, unless flags has
 * GW_DRAW_SMOOTH. */
typedef struct gw_image_draw {
    uint32_t size;              /* sizeof(gw_image_draw); later parameters are added at the end */
    int32_t  x, y;              /* Position of the origin on the screen (16.16 with GW_DRAW_SUBPIXEL) */
    gw_rect  src;               /* Draw only this block of the frame; if w or h is 0, the whole frame */
    int16_t  origin_x, origin_y;/* Position of the origin in the block (the top left corner of a pixel); (0, 0) is the
                                 * top left corner of the block */
    gw_fixed scale_x, scale_y;  /* 16.16 scale factors; 0 means not scaled (1.0), negative values mirror. Nothing is
                                 * drawn below 1/256; the maximum is 256 */
    int32_t  angle;             /* Rotation angle, 4096 is a full turn, consistent with gw_sin / gw_cos: an image that
                                 * faces right faces (gw_cos(angle), gw_sin(angle)) after the rotation, which is
                                 * clockwise on the screen (y points down) */
    uint32_t flags;             /* GW_FLIP_X, GW_FLIP_Y, GW_DRAW_* */
    gw_color tint;              /* The color for GW_DRAW_TINT */
    /* ABI 2.20: light the image with its normal map; older systems leave this out and draw it as it is. The picture itself
     * is what it looks like without these lights, and every light adds to it.
     * normal has the same size and frames as what is drawn: an HD image for draw_image_ex, an HD canvas for draw_canvas
     * (draw_pixels has none). In its pixels, red, green and blue are the direction the surface faces: 128 + 127 times x
     * (right), y (down) and z (towards the player), so 0x8080FF is flat. Alpha is how shiny it is: 128 is matte, 255 is
     * polished metal, 0 is not lit at all; canvases have no alpha and are matte.
     * Ignored on the classic profile, with GW_DRAW_TINT, and when normal does not fit the image. */
    gw_handle normal;
    const gw_light *lights;
    uint32_t light_count;       /* At most GW_LIGHTS_MAX, further ones are ignored */
} gw_image_draw;
/* The size of gw_image_draw before ABI 2.20: the least that is accepted. */
#define GW_IMAGE_DRAW_LEAST offsetof(gw_image_draw, normal)

/* ---- Screen modes (ABI 2.1, docs/sdk-and-abi.md) ----
 * A game declares in "screens" in game.json which layers it provides. The system uses the highest layer that works on
 * this device (the player can switch to pixel in the system menu), and the game reads it with
 * gw_info(GW_INFO_SCREEN_MODE). The mode changes only at the start of the game and after the system menu closes (the
 * mode is switched first, then GW_EVENT_MENU_CLOSED is sent). When it changes, the size of the screen (gw_width(),
 * gw_height()) and the scale change with it, and the picture that was on the screen is kept, enlarged or reduced to the
 * new size.
 * Every drawing target (the screen or a canvas) has a scale: one logical pixel covers scale x scale physical pixels.
 * Coordinates, sizes, the clip rectangle and the drawing origin are all logical; the renderer converts them to physical
 * pixels with the scale of the target.
 *   GW_SCREEN_PIXEL: pixel, the default. The screen is gw_width() x 240, the scale is 1, and it is enlarged by a whole
 *     number for display.
 *   GW_SCREEN_HD: hd. The logical size of the screen stays the same, and drawing uses the physical pixels of the
 *     screen. The scale is screen height / 240 (or screen width / picture width when the width would not fit) and can
 *     be fractional (ABI 2.5, GW_INFO_SCALE; 4.5 on a 1080-line screen): the logical coordinate v lies on the edge of
 *     physical pixel round(v * scale). The original drawing functions draw each logical pixel as one solid block (with
 *     a fractional scale some blocks are one pixel wider than others, with no gaps between neighbors); fill_shape,
 *     GW_DRAW_SUBPIXEL, GW_DRAW_SMOOTH and HD canvases draw at physical pixels, so a game can be moved to HD drawing
 *     one thing at a time.
 *   GW_SCREEN_NATIVE: native, a version with its own layout for the aspect ratio of the screen (ABI 2.16). The screen
 *     is the canvas of that ratio: 640x480 for 4:3, 720x480 for 3:2, 853x480 for 16:9 (GW_NATIVE_HEIGHT high); the game
 *     has three layouts, chosen by width. The scale is the factor that enlarges the canvas to the screen (at least 1,
 *     can be fractional, GW_INFO_SCALE); drawing works as in hd, and the area the canvas does not fill is left black.
 *     Of the ratios the game provides ("screens" in game.json), the system uses the one that covers the most of the
 *     screen; a ratio whose canvas does not fit on the screen is not used (docs/sdk-and-abi.md).
 * HD images (ABI 2.2, asset NAME@2x.png, GWA_IMAGE_RGBA_MAGIC in gwa.h) have a logical size (image_info works as
 * usual), are always sampled at physical pixels, and have edges smoothed by alpha. When one is drawn enlarged in
 * physical pixels (the scale of the target times the scaling of this draw is greater than 1), the copy at the density
 * of this device is used, otherwise the 1x copy. They cannot be used for tile maps, tile layers or fonts (nothing is
 * drawn). */
#define GW_SCREEN_PIXEL  0u
#define GW_SCREEN_HD     1u
#define GW_SCREEN_NATIVE 2u

/* Canvases of native mode (ABI 2.16): the height is always 480, the width follows the ratio. */
#define GW_NATIVE_HEIGHT    480u
#define GW_NATIVE_WIDTH_4_3  640u
#define GW_NATIVE_WIDTH_3_2  720u
#define GW_NATIVE_WIDTH_16_9 853u

/* Shapes for fill_shape. All coordinates are 16.16 logical coordinates and are affected by the drawing origin. */
#define GW_SHAPE_RECT     0u /* Rounded rectangle: top left (x0, y0), bottom right (x1, y1), corner radius given by
                              * radius (0 gives square corners, the maximum is half of the shorter side) */
#define GW_SHAPE_CIRCLE   1u /* Circle: center (x0, y0), radius given by radius */
#define GW_SHAPE_LINE     2u /* Line segment: from (x0, y0) to (x1, y1), 2 * radius wide, with semicircular ends */
#define GW_SHAPE_TRIANGLE 3u /* Triangle: (x0, y0), (x1, y1), (x2, y2), in any vertex order */

/* Fills for fill_shape: a single color, or a gradient between two colors (color and transparency change together; the
 * output is dithered in an ordered pattern, so there is no banding). */
#define GW_PAINT_SOLID  0u /* color0, fade0 */
#define GW_PAINT_LINEAR 1u /* Linear gradient: color0, fade0 at (gx0, gy0) and color1, fade1 at (gx1, gy1); beyond both
                            * ends the end values are kept */
#define GW_PAINT_RADIAL 2u /* Radial gradient: color0, fade0 at the center (gx0, gy0); color1, fade1 at the distance gx1
                            * (the radius) from the center and beyond */

/* Curves: turn a progress t from 0 to 1 into a weight from 0 to 1. */
#define GW_CURVE_LINEAR   0u /* t */
#define GW_CURVE_SMOOTH   1u /* t * t * (3 - 2t), gentle at both ends */
#define GW_CURVE_EASE_OUT 2u /* 1 - (1 - t) * (1 - t), fast, then slow */
#define GW_CURVE_EASE_IN  3u /* t * t, slow, then fast */

/* Parameters of fill_shape. With everything 0 except size, kind, the coordinates and the color, it is a solid, opaque
 * shape with antialiased edges (black if the color is 0 too).
 * The coverage of each physical pixel is computed from the distance of its center to the edge of the shape:
 *   feather is 0: a linear transition within half a physical pixel on each side of the edge (antialiasing);
 *   feather is greater than 0: in a ring of width feather, from the edge inwards, the coverage goes from 0 to full
 *     along the curve edge_curve (a soft edge; a circle whose feather equals its radius is a glow, brightest in the
 *     middle and fading outwards).
 *   stroke is greater than 0: only a ring of width stroke, from the edge inwards, is drawn (a border); its inner and
 *     outer sides both follow the rules above.
 * The color is given by paint and interpolated along the curve paint_curve. The opacity of the pixel is
 * coverage * (255 - fade) / 255; it is then drawn with the current blend mode and opacity (with GW_BLEND_NONE it is
 * laid over with that opacity, and fully covered, opaque pixels are written directly). */
typedef struct gw_shape {
    uint32_t size;          /* sizeof(gw_shape); later parameters are added at the end */
    uint8_t  kind;          /* GW_SHAPE_* */
    uint8_t  paint;         /* GW_PAINT_* */
    uint8_t  edge_curve;    /* Curve of the soft edge (GW_CURVE_*) */
    uint8_t  paint_curve;   /* Curve of the gradient (GW_CURVE_*) */
    gw_fixed x0, y0, x1, y1, x2, y2;
    gw_fixed radius;
    gw_fixed stroke;        /* 0: filled; greater than 0: draw only a border of this width */
    gw_fixed feather;       /* Width of the soft edge; 0: antialiasing over one physical pixel */
    gw_color color0, color1;
    uint8_t  fade0, fade1;  /* Transparency: 0 is opaque, 255 is fully transparent (so all zeros means opaque) */
    uint8_t  reserved[2];
    gw_fixed gx0, gy0, gx1, gy1; /* Position of the gradient (see GW_PAINT_*) */
} gw_shape;

/* Parameters of draw_text_ex. With everything 0 except size, x, y and color, it is text without shadow or outline. */
#define GW_TEXT_SHADOW  0x1u /* First draw the text once in the color shadow, offset by (shadow_x, shadow_y) (together
                              * with the outline if there is one) */
#define GW_TEXT_OUTLINE 0x2u /* Draw a ring in the color outline around each glyph */
typedef struct gw_text_draw {
    uint32_t size;          /* sizeof(gw_text_draw); later parameters are added at the end */
    gw_fixed x, y;          /* Left end of the top of the first line, 16.16 logical coordinates, affected by the drawing
                             * origin */
    gw_color color;
    uint32_t flags;         /* GW_TEXT_SHADOW, GW_TEXT_OUTLINE */
    gw_color shadow;        /* Color of the shadow */
    gw_fixed shadow_x, shadow_y; /* Offset of the shadow from the text (16.16 logical pixels); if both are 0, it is
                                  * (1, 1) */
    gw_color outline;       /* Color of the outline */
    gw_fixed outline_width; /* Width of the outline (16.16 logical pixels); 0 means 1. Converted to physical pixels with
                             * the scale of the target and rounded, 1 to 8 physical pixels: a pixel within this distance
                             * of a glyph takes the maximum coverage found within the distance */
} gw_text_draw;

typedef struct gw_gfx_api {
    uint32_t size;
    void (*clear)(gw_color color);
    void (*fill_rect)(gw_rect rect, gw_color color);
    void (*set_clip)(gw_rect rect);
    /* Palette: 256 colors; color 0 is transparent. */
    void (*set_palette)(const gw_color *colors, uint32_t first, uint32_t count);
    /* Draw one frame of an indexed image (sprite or tile); (x, y) is the top left corner. Color 0 is transparent. For
     * flags see GW_FLIP_*. */
    void (*draw_image)(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags);
    /* Draw ASCII text on a transparent background; '\n' starts a new line. With font 0 it uses the system font
     * (GW_FONT_*); GW_FONT_LARGE is the large system font.
     * If font is a font asset (GWA_TYPE_FONT in gwa.h), text is decoded as UTF-8 and each character advances by its own
     * width; a character that is not in the font is drawn as a hollow box; an invalid UTF-8 byte is treated as one
     * missing character.
     * If font is an image asset, it is used as a monospaced font: character c draws frame c - first_char (see gwa.h),
     * and all nonzero pixels of the frame are drawn in color; each character advances by the width of a frame, and '\n'
     * moves down by the height of a frame; a character that is not in the font advances without drawing.
     * If font is not a valid image, the system font is used.
     * If font is a smooth text font (ABI 2.3, GWA_TYPE_TFONT in gwa.h), it draws like draw_text_ex; (x, y) is the left
     * end of the top of the first line. */
    void (*draw_text)(gw_handle font, int32_t x, int32_t y, const char *text, gw_color color);
    /* Draw a tile map: map has map_w x map_h bytes, stored row by row; a value of 0 is empty, a value n draws frame n-1
     * of tiles. The size of each tile is the size of one frame of tiles; (x, y) is the top left corner of the map. */
    void (*draw_tiles)(gw_handle tiles, const uint8_t *map, uint32_t map_w, uint32_t map_h,
                       int32_t x, int32_t y);

    /* Drawing origin: (x, y) is added to the coordinates of every drawing operation from now on; use it for cameras and
     * screen shake. clear and the clip rectangle are not affected (the clip rectangle is always in screen coordinates).
     * The default is (0, 0). It is reset when the game starts and then stays until it is set again. */
    void (*set_origin)(int32_t x, int32_t y);
    /* Blend mode (GW_BLEND_*) and opacity alpha (0-255): apply to the rectangles, primitives, images, tiles and text
     * drawn from now on; clear is not affected.
     * Red, green and blue are computed separately; new is the color being drawn, old is the color already there. The
     * classic profile computes on RGB565 components, with the opacity converted to a weight a = (alpha + 4) >> 3 in
     * 0..32:
     *   GW_BLEND_ALPHA:    (new * a + old * (32 - a)) >> 5
     *   GW_BLEND_ADD:      old + ((new * a) >> 5), limited to the maximum value
     *   GW_BLEND_MULTIPLY: first the product m = (old * (new + 1)) >> 5 (>> 6 for green),
     *                      then (m * a + old * (32 - a)) >> 5
     * The modern profile computes on 8-bit components with the weight a = alpha + (alpha >> 7) (0..256); the formulas
     * are the same with 32 replaced by 256 and >> 5 replaced by >> 8, and the product for multiply is
     * (old * (new + 1)) >> 8.
     * The default is GW_BLEND_NONE (overwrite; alpha has no effect). It is reset when the game starts and then stays
     * until it is set again. */
    void (*set_blend)(uint32_t mode, uint32_t alpha);
    /* Line segment, 1 pixel wide; both end points are drawn. */
    void (*draw_line)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color);
    /* Rectangle outline, 1 pixel wide, drawn on the outermost ring of pixels of rect. */
    void (*draw_rect)(gw_rect rect, gw_color color);
    /* Circle: the center is pixel (cx, cy), the radius is r pixels (diameter 2r + 1; r = 0 is a single dot, a negative
     * r draws nothing). If fill is nonzero it is filled, otherwise only the circumference is drawn. */
    void (*draw_circle)(int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill);
    /* Solid triangle. The vertices are the top left corners of pixels, and a pixel is drawn only if its center is
     * inside the triangle; two triangles that share an edge draw no pixel twice and miss none. */
    void (*fill_triangle)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color color);
    /* Get the width and height of a frame of an image, and the number of frames. Returns 0 on success; if image is not
     * a valid image, returns -1 and leaves info unchanged. */
    int32_t (*image_info)(gw_handle image, gw_image_info *info);
    /* Draw one frame of an image with the parameters in draw: only a part, scaled, rotated, flipped, or in a single
     * color (see gw_image_draw). */
    void (*draw_image_ex)(gw_handle image, uint32_t frame, const gw_image_draw *draw);

    /* Off-screen canvas: a drawing target with the same pixel format as the screen (RGB565 on the classic profile, 32
     * bits on the modern profile). It takes 8 + width x height x bytes per pixel (2 or 4; rounded up to a multiple of
     * 8) bytes of the game's heap.
     * A new canvas is all black. Returns 0 on failure (invalid size, not enough heap, or there are already 16
     * canvases). A canvas handle is not a resource handle and can only be used with the functions below.
     * Uses: draw a background that rarely changes once and use it again and again, or draw into a canvas first and then
     * draw all of it translucent, scaled or rotated. The game cannot read its pixels back. */
    gw_handle (*canvas_create)(uint32_t width, uint32_t height);
    void (*canvas_free)(gw_handle canvas);
    /* Drawing from now on goes into this canvas (0 is the screen). Switching resets the clip rectangle to the whole
     * target; the drawing origin, blend mode and palette do not change.
     * When the RENDER of each frame ends, the system switches back to the screen. A handle that is not a valid canvas
     * is treated as 0. */
    void (*set_target)(gw_handle canvas);
    /* Draw a canvas onto the current target; the parameters are the same as for draw_image_ex (a canvas has only one
     * frame; with GW_DRAW_KEYED magenta is transparent). A canvas cannot be drawn onto itself (nothing is drawn). */
    void (*draw_canvas)(gw_handle canvas, const gw_image_draw *draw);
    /* Draw a block of pixels computed by the game (width x height values of gw_color, stored row by row) onto the
     * current target; the parameters are the same as for draw_image_ex. Use it for procedural textures, plasma and
     * similar effects; on devices with a GPU the whole block is uploaded at once. */
    void (*draw_pixels)(const gw_color *pixels, uint32_t width, uint32_t height, const gw_image_draw *draw);
    /* Gradient: fill rect with colors going from "from" to "to" (GW_GRADIENT_*). The color of each row (each column
     * when horizontal) is interpolated linearly in 8-bit components and rounded.
     * The classic profile then truncates it to RGB565; with GW_GRADIENT_DITHER a 4x4 ordered dithering threshold (by
     * the coordinates on the target) is added before truncation, and the colors at the two ends may be off by one
     * level. */
    void (*fill_gradient)(gw_rect rect, gw_color from, gw_color to, uint32_t flags);
    /* Draw one tile map layer (see gw_tile_layer): 16-bit cells that can be flipped; the map can scroll in a loop, and
     * each row can have its own horizontal offset.
     * Color 0 is transparent; it is drawn with the current blend mode. */
    void (*draw_tile_layer)(const gw_tile_layer *layer);
    /* How wide the text is when drawn with font (the longest line, in pixels), by the same rules as draw_text. Use
     * it to measure text for centering, right alignment and line breaks. For smooth text it is text_width_ex rounded
     * up. */
    int32_t (*text_width)(gw_handle font, const char *text);

    /* ---- ABI 2.1: HD drawing ---- */
    /* HD off-screen canvas: the logical size is width x height, and the scale is that of the layer above pixel
     * (GW_INFO_SCALE). If the scale is greater than 1, it can have at most 853 x 480 logical pixels in total.
     * On the modern profile it does not use the game's heap but HD memory, 128 MB or more of system memory
     * (GW_INFO_HD_MEMORY; returns 0 if there is not enough left); on the classic profile (always the case on G&W) it is allocated from the game's heap, like
     * canvas_create.
     * What is drawn into it is stored at physical pixels; drawing it onto another target samples at physical pixels
     * (see GW_DRAW_SMOOTH). Use it for off-screen compositing and bloom. */
    gw_handle (*canvas_create_hd)(uint32_t width, uint32_t height);
    /* Draw an antialiased shape, which can have a soft edge and a gradient (see gw_shape), at the physical pixels of
     * the current target. */
    void (*fill_shape)(const gw_shape *shape);
    /* Blur a whole canvas: three box blurs in each direction, horizontal and vertical (close to a Gaussian blur).
     * radius is in 16.16 logical pixels (converted to physical pixels with the scale of the canvas and rounded, at most
     * 64 physical pixels; 0 changes nothing). Outside the edges, the outermost pixels are extended. Bloom: draw the
     * bright parts into a small canvas, blur it, then draw it back enlarged with GW_DRAW_SMOOTH and brightening. */
    void (*canvas_blur)(gw_handle canvas, gw_fixed radius);

    /* ---- ABI 2.3: smooth text ---- */
    /* Draw UTF-8 text with a smooth text font (GWA_TYPE_TFONT in gwa.h), optionally with a shadow and an outline (see
     * gw_text_draw).
     * Each character moves to the right by its own advance width (16.16 logical pixels, independent of the density);
     * '\n' goes back to the start of the line and down by one line height; a character that is not in the font is drawn
     * as a hollow box.
     * Glyphs are drawn at the physical pixels of the target. At scale 1 the 1x glyphs are used; at a greater scale the
     * glyphs are drawn from the outlines in the font at exactly that scale. If the font has no outlines, a whole-number
     * scale d enlarges each pixel of the 1x glyphs to a d x d block, and a fractional scale draws the 1x glyphs without
     * enlarging them. The pen position is rounded to physical pixels.
     * Each pixel of a glyph is drawn by its coverage and the current blend mode and opacity (the same rules as
     * fill_shape).
     * If font is not a smooth text font, it draws like draw_text: the coordinates are rounded down to whole numbers,
     * and shadow and outline are not drawn. */
    void (*draw_text_ex)(gw_handle font, const char *text, const gw_text_draw *draw);
    /* Width of the longest line of smooth text (16.16 logical pixels): the sum of the advance widths, the same at every
     * density. If font is not a smooth text font, it is text_width times 65536. */
    gw_fixed (*text_width_ex)(gw_handle font, const char *text);
} gw_gfx_api;

/* System font: monospaced, 6x8 pixels per character (the glyphs are 5x7). */
#define GW_FONT_WIDTH  6
#define GW_FONT_HEIGHT 8
/* Large system font: monospaced, 12x16 pixels per character (the same glyphs, enlarged smoothly). Pass it as font to
 * draw_text. */
#define GW_FONT_LARGE        0xFFFF0001u
#define GW_FONT_LARGE_WIDTH  12
#define GW_FONT_LARGE_HEIGHT 16

typedef struct gw_input_api {
    uint32_t size;
    uint32_t (*held)(void);      /* Buttons held down now */
    uint32_t (*pressed)(void);   /* Buttons that went down in this frame */
    uint32_t (*released)(void);  /* Buttons that were released in this frame */
    /* ABI 2.12: rumble. Starting with this frame, rumbles with strength (0-255, 0 stops) for this many frames, then
     * stops by itself; frames is at most GW_RUMBLE_MAX_FRAMES, and larger values are treated as that. Another call
     * replaces the strength and the number of frames. It has no effect on a device without a motor or when the player
     * has turned rumble off in the settings, so there is no need to check before calling. The system stops it when the
     * system menu opens, when the device goes to sleep and when the game exits. It is only for feel and must not affect
     * game logic. For continuous rumble (an engine, charging up), call it again every frame. */
    void (*rumble)(uint32_t strength, uint32_t frames);
    /* ABI 2.13: logical buttons of one seat (0-7), with the same three states as above. In a match (gw_match_api) every
     * seat has its own buttons; in single player seat 0 is this device and the others are 0. held, pressed and released
     * are always those of seat 0. In a match the START bit is always 0 (START belongs to the system), and seats of the
     * CPU or of players who left are 0. */
    uint32_t (*seat_held)(uint32_t seat);
    uint32_t (*seat_pressed)(uint32_t seat);
    uint32_t (*seat_released)(uint32_t seat);
} gw_input_api;

#define GW_RUMBLE_MAX_FRAMES 120u /* At most 2 seconds per call (at 60 frames per second): a game that forgets to stop
                                   * it does not rumble forever */

/* ---- Constants and parameters for sound (how to use them is described in gw_audio_api) ---- */

#define GW_CHANNEL_AUTO 0xFFFFFFFFu /* play_sfx_ex: the system picks a free channel */
#define GW_SOUND_LOOP   (1u << 0)   /* Play in a loop until stopped */

/* Parameters of play_sfx_ex. With everything 0 except size, channel and volume, it is the same as play_sfx. */
typedef struct gw_sfx {
    uint32_t size;     /* sizeof(gw_sfx); later parameters are added at the end */
    uint32_t channel;  /* 0-7, or GW_CHANNEL_AUTO */
    uint32_t volume;   /* 0-255 */
    gw_fixed pitch;    /* 16.16 playback speed: 0 or GW_FX_ONE is the original speed, twice the speed is one octave
                        * higher; the range is 1/4 to 4, and values outside it are limited to its ends */
    int32_t  pan;      /* Panning: -255 is far left, 0 is the center, 255 is far right. No effect on mono devices */
    uint32_t flags;    /* GW_SOUND_LOOP */
    uint32_t priority; /* For GW_CHANNEL_AUTO: when all channels are busy, it replaces the one that started earliest
                        * among those whose priority is not higher than this one; if all are higher, it does not play.
                        * Larger numbers are more important */
} gw_sfx;

/* Parameters of play_music_ex. With everything 0 except size, it plays once from the beginning. */
typedef struct gw_music {
    uint32_t size;        /* sizeof(gw_music) */
    uint32_t flags;       /* GW_SOUND_LOOP: at the end, go back to the loop point (after the intro if the asset has a
                           * loop point, otherwise the beginning) */
    uint32_t start_ms;    /* Start playing at this position (milliseconds), moved back to the nearest data block
                           * boundary (a block is about 23 ms) */
    uint32_t fade_frames; /* Nonzero: the volume starts at 0 and rises to the current music volume over this many
                           * frames */
} gw_music;

typedef struct gw_audio_api {
    uint32_t size;
    /* Play a sound effect on channel (0-7); returns 0 on success. Commands take effect at frame boundaries. */
    int32_t (*play_sfx)(gw_handle sound, uint32_t channel, uint32_t volume);
    void (*stop_sfx)(uint32_t channel);
    int32_t (*play_music)(gw_handle music, uint32_t loop);
    void (*stop_music)(void);
    void (*set_volume)(uint32_t volume); /* Master volume of the game, 0-255; sound effects and music are both
                                          * multiplied by it */
    /* Music volume, 0-255 (255 by default); applies to the music playing now and to music played later. Takes effect at
     * a frame boundary. */
    void (*set_music_volume)(uint32_t volume);

    /* ---- For everything below, "is it playing" and "how far has it played" are derived from the commands issued
     * and the number of frames, not from the actual progress of the mixer. The same input therefore gives the same
     * results on every device and in replay, and the results can be used in game logic (except music_position, see
     * there). ---- */

    /* Play a sound effect with parameters (see gw_sfx). Returns the channel used, 0-7; returns -1 if a parameter is
     * wrong, the sound is invalid or no channel is available. */
    int32_t (*play_sfx_ex)(gw_handle sound, const gw_sfx *sfx);
    /* Change a sound effect that is playing: volume 0-255 and playback speed (16.16, 0 leaves it unchanged). Use it for
     * engine and charging sounds that change with the state. */
    void (*set_sfx)(uint32_t channel, uint32_t volume, gw_fixed pitch);
    /* Whether this channel is still playing: a looping sound always counts as playing; one that does not loop counts
     * until the frame where it ends, computed from its length and speed. */
    uint32_t (*sfx_playing)(uint32_t channel);
    /* Play music with parameters (see gw_music). Returns 0 on success. */
    int32_t (*play_music_ex)(gw_handle music, const gw_music *params);
    /* Pause (nonzero) or resume (0) the music; it resumes from where it stopped. */
    void (*pause_music)(uint32_t paused);
    /* The position the music has reached (milliseconds from the beginning of the sound; after looping it continues from
     * the loop point). 0 if there is no music or it has ended.
     * This is the position that can be heard now: the delay of the device from mixing to sound is subtracted (about 40
     * ms on RG34XX, different on each device). Use it to make the picture follow the beat; it must not affect the state
     * of the game. */
    uint32_t (*music_position)(void);
    /* Whether music is playing (also true while paused; false after music that does not loop has ended). */
    uint32_t (*music_playing)(void);
    /* Fade the music volume from its current value to volume (0-255) over this many frames, then keep it at volume; if
     * frames is 0 it changes at once. To stop after fading out: fade_music(0, 30), then stop_music after 30 frames. */
    void (*fade_music)(uint32_t volume, uint32_t frames);
} gw_audio_api;

typedef struct gw_assets_api {
    uint32_t size;
    /* Open an asset in the game package by name and return its handle; returns 0 if there is none. */
    gw_handle (*open)(const char *name);
    /* Done with an asset: frees the cache of an image or bitmap font in the heap; the next time it is drawn it is read
     * from the storage card again (that frame is a little slower). Close a large image that is used only once (a
     * background drawn into a canvas when the level changes) when you are done with it, and the heap does not fill up
     * more and more. The caches of sound effects, HD images and smooth text fonts are not freed; nothing happens for an
     * asset that was never cached. On systems before 0.2.26 it does nothing (the game still works, it just does not
     * save heap). */
    void (*close)(gw_handle asset);
    /* Read raw data: reads at most len bytes starting at offset, returns the number of bytes actually read, or a
     * negative number on error. */
    int32_t (*read)(gw_handle asset, uint32_t offset, void *buf, uint32_t len);
    uint32_t (*length)(gw_handle asset);
    /* Read an image, a font or a sound effect into memory now. Without this call, an asset is read from the storage
     * card in the frame that first draws or plays it, and that frame is slower.
     * It takes the same amount of heap as the first use would. Returns 0 on success (or if this kind of asset needs no
     * preloading: music, palettes, data); returns -1 if the handle is invalid, there is not enough heap or the data is
     * invalid. */
    int32_t (*preload)(gw_handle asset);
} gw_assets_api;

typedef struct gw_storage_api {
    uint32_t size;
    /* Read and write the game's own save data (the system takes care of the A/B double slots). Returns the number of
     * bytes, or a negative number on error. */
    int32_t (*load)(uint32_t slot, void *buf, uint32_t len);
    int32_t (*save)(uint32_t slot, const void *buf, uint32_t len);
} gw_storage_api;

typedef struct gw_time_api {
    uint32_t size;
    uint32_t (*frame)(void);           /* Number of frames since INIT */
    uint32_t (*random)(void);          /* Deterministic random number, seeded by the system */
    uint32_t (*seed)(void);            /* The seed of this run, for recording */
} gw_time_api;

typedef struct gw_mem_api {
    uint32_t size;
    void *(*alloc)(uint32_t bytes);
    void (*free)(void *ptr);
    uint32_t (*heap_free)(void);       /* Free heap space */
} gw_mem_api;

/* ---- Shape of the body and the buttons (ABI 2.4, sys->layout) ----
 * For versions made for one device: use it to draw "press this button" pictures and button guides. The body is seen
 * from the front, the origin is the top left corner of its outline, and the unit is 0.1 mm. It was measured from photos
 * of the real device with an error of about 2 mm, so use it only for schematic drawings. Only buttons the game can read
 * are listed; the system keys (GAME, MENU, power) are not.
 * Shoulder buttons are drawn on the top edge: y is negative, and (x, y, w, h) is the part that sticks out above the top
 * edge when seen from the front. Like sys->device, it may only affect what is drawn.
 * When scaled down, the small buttons (START and SELECT are only about 4 mm) have no room for text; write their names
 * beside them. */
#define GW_KEY_DPAD     1u /* D-pad: one entry stands for all four directions; button is the bitwise OR of the four
                            * direction buttons, w and h are the outline of the whole cross */
#define GW_KEY_ROUND    2u /* Round button; w = h is the diameter */
#define GW_KEY_PILL     3u /* Small pill-shaped button (START, SELECT); w and h are the outline, the radius of the round
                            * ends is h / 2 */
#define GW_KEY_SHOULDER 4u /* Shoulder button (sticks out of the top edge of the body) */

typedef struct gw_key {
    uint32_t button;  /* GW_BUTTON_* (for the D-pad see GW_KEY_DPAD) */
    const char *name; /* The text printed on the body, e.g. "L" for L1 on RG34XX; for a button with nothing printed, its
                       * usual name */
    uint8_t kind;     /* GW_KEY_* */
    int16_t x, y;     /* Center */
    uint16_t w, h;    /* Size of the outline */
} gw_key;

typedef struct gw_layout {
    uint16_t width, height;     /* Outline of the body */
    uint16_t radius;            /* Corner radius of the outline */
    int16_t screen_x, screen_y; /* Top left corner of the display area of the screen */
    uint16_t screen_w, screen_h;
    uint32_t key_count;
    const gw_key *keys; /* key_count entries */
} gw_layout;

/* ABI 2.21: the effects of a game, generated from "effects" in game.json. The unit is 1/256 of a layer; one layer is the draw
 * cost of filling the whole picture once with an opaque color, so the numbers hold for every resolution. */
#define GW_EFFECTS_MAX 16u
typedef struct gw_effect_list {
    uint32_t size;        /* sizeof(gw_effect_list) */
    uint32_t base;        /* the most expensive frame with all effects off */
    uint32_t count;       /* at most GW_EFFECTS_MAX */
    const uint32_t *cost; /* what each one adds to its most expensive frame, the most important effect first */
} gw_effect_list;

typedef struct gw_sys_api {
    uint32_t size;
    void (*request_exit)(void);
    /* Width and height of the screen (logical pixels): 320x240 on the classic profile; on the modern profile the height
     * is 240 and the width, from 240 to 427, is given by the device; in native mode (GW_SCREEN_NATIVE) it is the canvas
     * of that ratio (640, 720 or 853 x 480). They change only when the screen mode changes.
     * Width and height may only affect what is drawn, never the gameplay (docs/sdk-and-abi.md). */
    uint32_t (*screen_width)(void);
    uint32_t (*screen_height)(void);
    uint32_t (*buttons_available)(void); /* Which logical buttons this platform has */
    /* Get one capability of the device by its number (GW_INFO_*); returns 0 for a number it does not know.
     * The result may only be used to decide what to draw and what to play. It must not affect game logic: the same
     * input must lead to the same state on every device. */
    uint32_t (*info)(uint32_t key);
    /* ABI 2.1: which device this is, as the id in the device description ("rg34xx", "gnw-zelda"; "libretro" if the
     * libretro core cannot tell the device). Versions made for one device use it to choose the layout and the button
     * pictures; like info, it may only affect what is drawn. */
    const char *(*device)(void);
    /* ABI 2.4: the shape of the body and the buttons (gw_layout); returns NULL on a device whose body is not known (the
     * libretro core). */
    const gw_layout *(*layout)(void);
    /* ABI 2.4: the name printed on the key that opens the system menu (volume, brightness, exit): "GAME" on G&W, "MENU"
     * on RG34XX, "L3" on the libretro core. Use it in the hints of the game instead of a fixed name. */
    const char *(*menu_key)(void);
    /* ABI 2.21: whether effect number i of the list is on here (1 or 0). Use gw_effect_on (effects.h, which gw generates
     * from "effects" in game.json). The system hands out the draw budget of this device, the most important effect first.
     * While the game runs, effects are only ever turned off, when frames take too long; always 0 on the classic profile. It
     * may only decide what is drawn or played and must not affect game logic. */
    int32_t (*effect_on)(const gw_effect_list *list, uint32_t i);
} gw_sys_api;

/* Effect level: 1 is basic (MCU handhelds), 2 is enhanced (Linux handhelds), and later devices may be higher; test it
 * with "at least". */
#define GW_INFO_EFFECTS 1u
/* Draw budget per frame (already converted for the frame rate of the game: a game at 30 frames per second has twice the
 * budget of one at 60). The draw cost is estimated from the pixels an operation covers: one physical pixel of opaque
 * fill is 1, and the other ways of drawing are weighted by how expensive they were measured to be on this device (on
 * RG34XX images are 2, translucent images 6, smooth shapes 4 and up); each device has its own set of weights. When a
 * frame goes over the budget, gw test reports an error and lists the most expensive items of that frame. */
#define GW_INFO_DRAW_BUDGET 2u
/* Draw cost of the previous frame (in the same unit). Particles and effects can use it to reduce themselves and stay
 * within the budget. */
#define GW_INFO_DRAW_LAST 3u
/* 1 while a promotional video is being recorded (the frames recorded by gw run --record), 0 otherwise; always 0 on a
 * handheld. The demo mode then does not draw hints such as "DEMO" or "PRESS ANY KEY", so that the video shows only the
 * game. */
#define GW_INFO_RECORDING 4u
/* ABI 2.1: density, the scale of hd mode rounded up (for choosing assets and line widths): 1 on G&W and on the classic
 * profile, 2 on RG34XX and on the libretro core at 640x480, 3 on a 720-line screen, 5 on a 1080-line screen (scale
 * 4.5). If it is 1 there is no hd mode. If the game can use native mode (ABI 2.16), it is the scale of native mode
 * rounded up. */
#define GW_INFO_DENSITY 5u
/* ABI 2.1: the current screen mode (GW_SCREEN_*, see "Screen modes"). */
#define GW_INFO_SCREEN_MODE 6u
/* ABI 2.5: the exact scale of hd mode, 16.16 (2.0 on RG34XX, 4.5 on a 1080-line screen); 1.0 if hd is not possible.
 * If the game can use native mode (ABI 2.16), it is the factor that enlarges the native canvas to the screen (1.0 on
 * RG34XX, 2.25 on a 1080-line screen). It does not change while the game runs. */
#define GW_INFO_SCALE 7u
/* ABI 2.7: the language of the system (GW_LANG_*), chosen by the player in the system settings (the language of
 * RetroArch on the libretro core). If the game does not know the number, or does not support the language, it shows
 * English; an older system does not know this key and returns 0, which is English. It may only decide which text is
 * drawn and must not affect game logic. */
#define GW_INFO_LANGUAGE 8u
#define GW_LANG_EN      0u /* English */
#define GW_LANG_ZH_HANS 1u /* Simplified Chinese */
/* ABI 2.15: whether online play is possible now (docs/netplay.md). A game with online play puts an "online play" item
 * in its start menu and uses this to decide whether the item can be chosen and, if not, which reason to show (in the
 * game's own words). An older system does not know this key and returns 0, which means "this device cannot go online".
 * It may only decide what is drawn and must not affect game logic. */
#define GW_INFO_ONLINE 9u
#define GW_ONLINE_NONE    0u /* This handheld cannot play online (G&W, gw run and gw test on the desktop): do not show
                              * the item */
#define GW_ONLINE_READY   1u /* Possible: call gw_match_online when it is chosen */
#define GW_ONLINE_UNBOUND 2u /* The handheld is not linked to an account yet (online play needs a name and win/loss
                              * results) */
#define GW_ONLINE_OFFLINE 3u /* Not connected to the network now */
/* ABI 2.19: how many bytes of HD memory the game has for HD images, HD canvases and smooth text; 0 on the classic
 * profile, which keeps them in the heap. At least 128 MB on every device, more on screens with a larger scale and on machines
 * with more memory. gw test checks with the least, so a game that keeps to that works everywhere; use this to load more or
 * finer images where there is room. HD images released with assets->close stay in it until the space is needed. It may only
 * decide what is drawn and must not affect game logic. */
#define GW_INFO_HD_MEMORY 10u

typedef struct gw_debug_api {
    uint32_t size;
    void (*log)(const char *text);
    uint32_t (*cycles)(void);          /* Number of CPU cycles (wraps at 32 bits; the DWT counter on G&W, converted from
                                        * the highest CPU frequency on Linux handhelds); returns 0 on the desktop */
    /* Export a piece of game state for tests to read. key is a name of at most 31 bytes, data is at most 256 bytes.
     * A game can have at most 256 keys, and all exported values together at most 16KB; what does not fit is dropped,
     * and gw test reports an error that names the key. */
    void (*export_state)(const char *key, const void *data, uint32_t len);
} gw_debug_api;

/* ---- Records (ABI 2.8, records) ----
 * Personal bests, the lines to chase, and achievements; the rules are in docs/records.md. The game declares its ranked
 * modes and its achievements under records in game.json; mode and achievement are indexes into these declarations
 * (counted from 0). The system stores personal bests and achievements on the card (slot 4 in the save directory) and,
 * like save data, includes them in the input recording, so that a replay gives the same results. The game decides where
 * and how a line is drawn, with the color and label given here; when the player passes a line, the game does its own
 * celebration. */
#define GW_LINE_BEST  1u /* Personal best: gold, the icon is a star */
#define GW_LINE_WORLD 2u /* World record: ice blue, the icon is a crown */
#define GW_LINE_RIVAL 3u /* The target in a challenge room, or someone who beat you within the last 24 hours: coral, the
                          * icon is their pixel avatar */

#define GW_RECORD_NEW_BEST 1u /* Result of submit: a new personal best (the first score in this mode counts too) */

typedef struct gw_record_line {
    uint32_t kind;   /* GW_LINE_* */
    int32_t value;   /* The score, the same kind of number as the one submitted */
    gw_color color;  /* Color of the line and its label */
    uint32_t avatar; /* GW_LINE_RIVAL: the seed of that person's pixel avatar; 0 for the others */
    char label[16];  /* Text of the label, written in the display format of the manifest, ASCII only: "58", "182,400",
                      * "1:02.33", "S4 182" */
} gw_record_line;

typedef struct gw_records_api {
    uint32_t size;
    /* A run starts: which mode is played in this run. */
    void (*begin)(uint32_t mode);
    /* A run ends, submit the score: one integer. Whether larger or smaller is better and how it is displayed is set in
     * the manifest. A score displayed as time is a number of frames; a score of grade plus number is grade index *
     * 65536 + number. Only one score is accepted after each begin, and mode must be the one given to begin.
     * Returns the bits GW_RECORD_*; returns -1 and records nothing if mode is wrong, there was no begin, a score was
     * already submitted, or the score is less than 0 or over the limit.
     * Do not submit runs that cannot be compared, such as practice or custom rules. */
    int32_t (*submit)(uint32_t mode, int32_t score);
    /* The lines of this mode now: first the personal best, then the one to chase. Writes at most max entries to out and
     * returns how many were written.
     * Without a score yet there is no gold line; offline and on G&W there is no line to chase. */
    uint32_t (*lines)(uint32_t mode, gw_record_line *out, uint32_t max);
    /* Unlock an achievement: returns 1 if this call unlocked it, 0 if it was already unlocked, -1 if the index is
     * wrong. */
    int32_t (*unlock)(uint32_t achievement);
    /* Whether an achievement is unlocked: returns 1 if it is, 0 if not, -1 if the index is wrong. */
    int32_t (*unlocked)(uint32_t achievement);
    /* ABI 2.11: today (UTC) as the number of days since 1970-01-01. The daily run (a mode with daily in the manifest)
     * takes its seed from it, so it is the same for the whole world on the same day. It is fixed when the game starts,
     * does not change if play goes past midnight, and is stored in the input recording. Returns 0 if the date is not
     * known (G&W, or a handheld whose clock was never set); do not offer the daily run then. */
    uint32_t (*today)(void);
} gw_records_api;

/* ---- Matches (ABI 2.13, match) ----
 * Matches with several players: how many seats there are, which team each one is on, whether it is a human or the CPU;
 * each frame, read the buttons of every seat (seat_held and so on in input). The rules are in docs/netplay.md. What the
 * game sees does not depend on the network; if this is not a match, info returns 0 and the game arranges its seats
 * itself, as usual. */
#define GW_MAX_SEATS  8u
#define GW_SEAT_DATA  16u /* Maximum number of bytes of data each seat brings into the match */
#define GW_SEAT_HUMAN 0u
#define GW_SEAT_CPU   1u  /* A seat filled by the CPU because there were not enough players: its buttons are always 0,
                           * and the AI of the game plays it */
#define GW_SEAT_LEFT  2u  /* A human who disconnected or left (after GW_EVENT_SEAT_LEFT was received); also played by
                           * the CPU */
#define GW_MATCH_ONLINE 1u /* gw_match.flags: online match (START belongs to the system; the game must not show hints
                            * such as "START: PAUSE") */
#define GW_MAX_TEAMS  4u

typedef struct gw_match {
    uint32_t size;   /* Set to sizeof(gw_match) before calling info; later additions go at the end */
    uint8_t mode;    /* Index into netplay.modes in game.json */
    uint8_t seats;   /* Number of seats, 1-8 */
    uint8_t me;      /* The seat of this device: only for deciding what to draw (whom the camera follows, whose status
                      * is shown); the logic must not read it */
    uint8_t flags;   /* GW_MATCH_* */
    uint8_t team[GW_MAX_SEATS];                 /* Which team each seat is on, counted from 0 */
    uint8_t kind[GW_MAX_SEATS];                 /* GW_SEAT_*; during a match it only ever changes from HUMAN to LEFT */
    uint8_t data[GW_MAX_SEATS][GW_SEAT_DATA];   /* The data each seat brings into the match (as written by
                                                 * set_seat_data), padded with 0 */
    char name[GW_MAX_SEATS][24];                /* Names of the players, UTF-8, padded with NUL; empty for the CPU. For
                                                 * display only */
} gw_match;

typedef struct gw_match_result {
    uint32_t size;   /* sizeof(gw_match_result) */
    uint8_t place[GW_MAX_TEAMS]; /* Place of each team, counted from 1; the same place means a draw (in a 1-on-1 draw
                                  * both teams are 1) */
    uint32_t cleared; /* Co-op modes: 1 if the players cleared it */
    int32_t score;    /* Co-op modes: the score (the total score if several levels are played in one match) */
} gw_match_result;

typedef struct gw_match_api {
    uint32_t size;
    /* In a match, fills in out (first set out->size to sizeof(gw_match)) and returns 1; in ordinary single player
     * returns 0. */
    uint32_t (*info)(gw_match *out);
    /* The match is over, report the result: call it once the winner is decided (at most 3 seconds of ending animation
     * before it, without waiting for anyone to press a button). Only the first call counts. The system then shows the
     * result page (play again or leave); the game does not draw its own options for the result of an online match. */
    void (*end)(const gw_match_result *result);
    /* In single player, store the data this player will bring into matches (at most GW_SEAT_DATA bytes, for example the
     * highest level unlocked). The system keeps it in slot 5 of the save directory and sends it to everyone when a
     * match starts. Returns 0 on success, -1 if it is too long or if called during a match. */
    int32_t (*set_seat_data)(const void *data, uint32_t len);
    /* Hand over the state that takes part in the logic: call it at the end of UPDATE with one contiguous block of
     * memory that holds no pointers and whose padding bytes are deterministic too (clear the whole block to zero before
     * assigning).
     * The system computes a hash every 30 frames and the devices compare them; in other frames it returns at once.
     * Outside a match it does nothing. */
    void (*check)(const void *state, uint32_t len);
    /* ABI 2.15: in single player, the player chose online play in the start menu of the game: ask the system to find
     * players for mode number mode (counted from 0) of the netplay section. Returns 0 if the system accepted: after
     * this frame the game receives EXIT_REQUESTED and SHUTDOWN as usual and exits, the system shows its matchmaking and
     * room screens, and after the match (or if the player stops searching) it starts this game again, at its start
     * menu. If online play is not possible now (see GW_INFO_ONLINE), if called during a match, or if mode is wrong, it
     * returns -1 and does nothing. */
    int32_t (*online)(uint32_t mode);
} gw_match_api;

/* ---- Top-level function table ---- */

typedef struct gw_api {
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t size;
    const gw_gfx_api *gfx;
    const gw_input_api *input;
    const gw_audio_api *audio;
    const gw_assets_api *assets;
    const gw_storage_api *storage;
    const gw_time_api *time;
    const gw_mem_api *mem;
    const gw_sys_api *sys;
    const gw_debug_api *debug;
    const gw_records_api *records; /* ABI 2.8 */
    const gw_match_api *match;     /* ABI 2.13 */
} gw_api;

/* The only entry point of a game. Returns 0 for success, nonzero for an error. */
typedef int32_t (*gw_main_fn)(const gw_api *api, gw_event ev, uint32_t arg);
int32_t gw_main(const gw_api *api, gw_event ev, uint32_t arg);

/* ---- Layout checks ---- */

GW_STATIC_ASSERT(sizeof(gw_rect) == 8, "gw_rect layout");
GW_STATIC_ASSERT(sizeof(gw_image_info) == 8, "gw_image_info layout");
GW_STATIC_ASSERT(GW_IMAGE_DRAW_LEAST == 44, "gw_image_draw layout before ABI 2.20");
GW_STATIC_ASSERT(sizeof(gw_light) == 24, "gw_light layout");
GW_STATIC_ASSERT(sizeof(gw_sfx) == 28, "gw_sfx layout");
GW_STATIC_ASSERT(sizeof(gw_music) == 16, "gw_music layout");
GW_STATIC_ASSERT(sizeof(gw_shape) == 72, "gw_shape layout");
GW_STATIC_ASSERT(sizeof(gw_text_draw) == 40, "gw_text_draw layout");
GW_STATIC_ASSERT(offsetof(gw_shape, gx0) == 56, "gw_shape.gx0 offset");
GW_STATIC_ASSERT(offsetof(gw_api, size) == 4, "gw_api header layout");
GW_STATIC_ASSERT(sizeof(gw_record_line) == 32, "gw_record_line layout");
GW_STATIC_ASSERT(sizeof(gw_match) == 344, "gw_match layout");
GW_STATIC_ASSERT(offsetof(gw_match, data) == 24, "gw_match.data offset");
GW_STATIC_ASSERT(sizeof(gw_match_result) == 16, "gw_match_result layout");

#if GW_TARGET_ILP32
GW_STATIC_ASSERT(sizeof(gw_api) == 52, "gw_api layout");
GW_STATIC_ASSERT(offsetof(gw_api, gfx) == 8, "gw_api.gfx offset");
GW_STATIC_ASSERT(offsetof(gw_api, debug) == 40, "gw_api.debug offset");
GW_STATIC_ASSERT(sizeof(gw_gfx_api) == 116, "gw_gfx_api layout");
GW_STATIC_ASSERT(sizeof(gw_tile_layer) == 40, "gw_tile_layer layout");
GW_STATIC_ASSERT(sizeof(gw_input_api) == 32, "gw_input_api layout");
GW_STATIC_ASSERT(sizeof(gw_audio_api) == 60, "gw_audio_api layout");
GW_STATIC_ASSERT(sizeof(gw_assets_api) == 24, "gw_assets_api layout");
GW_STATIC_ASSERT(sizeof(gw_storage_api) == 12, "gw_storage_api layout");
GW_STATIC_ASSERT(sizeof(gw_time_api) == 16, "gw_time_api layout");
GW_STATIC_ASSERT(sizeof(gw_mem_api) == 16, "gw_mem_api layout");
GW_STATIC_ASSERT(sizeof(gw_effect_list) == 16, "gw_effect_list layout");
GW_STATIC_ASSERT(sizeof(gw_sys_api) == 40, "gw_sys_api layout");
GW_STATIC_ASSERT(sizeof(gw_key) == 20, "gw_key layout");
GW_STATIC_ASSERT(sizeof(gw_layout) == 24, "gw_layout layout");
GW_STATIC_ASSERT(sizeof(gw_debug_api) == 16, "gw_debug_api layout");
GW_STATIC_ASSERT(sizeof(gw_records_api) == 28, "gw_records_api layout");
GW_STATIC_ASSERT(sizeof(gw_match_api) == 24, "gw_match_api layout");
#endif

GW_EXTERN_C_END

#endif
