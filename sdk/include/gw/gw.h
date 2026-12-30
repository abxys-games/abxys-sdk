/* The C interface for writing games. A game only needs to include this one header and implement the three callbacks
 * below:
 *
 *     #include <gw/gw.h>
 *     void game_init(void)   { ... }   // called once at startup
 *     void game_update(void) { ... }   // once per frame with a fixed step; handles input and logic
 *     void game_render(void) { ... }   // once per frame after update; draws the whole screen
 *
 * The SDK provides gw_main (the ABI entry), which receives the events and calls these callbacks; the global variable gw
 * points to the table of system functions.
 * The gw_* inline functions below are shorthand for the function table; calling gw->gfx->... directly works too. */
#ifndef GW_H
#define GW_H

#include "gw_api.h"
#include "gw_math.h"

GW_EXTERN_C_BEGIN

/* The table of system functions, set before game_init. */
extern const gw_api *gw;

void game_init(void);
void game_update(void);
void game_render(void);
/* Optional: the other events (GW_EVENT_RESUME, GW_EVENT_EXIT_REQUESTED and so on). If it is not implemented, they are
 * ignored. */
void game_event(gw_event ev, uint32_t arg);

/* ---- Screen and colors ---- */

/* Height of the screen: 240 on both profiles. The width depends on the profile and the screen (320 on the classic
 * profile, 240-427 on the modern profile); get it with gw_width(). (In native mode the height is 480; gw_height()
 * always gives the current one.)
 * The size of the playfield and of the levels are constants of the game itself; do not use the screen width as the
 * width of the playfield (the width may only affect what is drawn). */
#define GW_SCREEN_HEIGHT 240

/* A color; the components are 0-255. */
#define GW_RGB(r, g, b) ((gw_color)((((uint32_t)(r) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(b) & 0xFFu)))

/* The 15 named colors of the default palette (indexes 1-15); text sprites use the letter in the comment. */
#define GW_BLACK      GW_RGB(0x00, 0x00, 0x00) /* k */
#define GW_DARK_GRAY  GW_RGB(0x55, 0x55, 0x60) /* d */
#define GW_LIGHT_GRAY GW_RGB(0xAA, 0xAA, 0xB4) /* l */
#define GW_WHITE      GW_RGB(0xFF, 0xFF, 0xFF) /* w */
#define GW_RED        GW_RGB(0xE8, 0x38, 0x38) /* r */
#define GW_ORANGE     GW_RGB(0xF8, 0x90, 0x30) /* o */
#define GW_YELLOW     GW_RGB(0xF8, 0xE0, 0x48) /* y */
#define GW_GREEN      GW_RGB(0x48, 0xC8, 0x48) /* g */
#define GW_DARK_GREEN GW_RGB(0x20, 0x78, 0x40) /* e */
#define GW_CYAN       GW_RGB(0x48, 0xD0, 0xE8) /* c */
#define GW_BLUE       GW_RGB(0x30, 0x60, 0xE0) /* b */
#define GW_NAVY       GW_RGB(0x18, 0x28, 0x78) /* n */
#define GW_PURPLE     GW_RGB(0x90, 0x48, 0xC8) /* p */
#define GW_PINK       GW_RGB(0xF0, 0x70, 0xB8) /* m */
#define GW_BROWN      GW_RGB(0xA0, 0x68, 0x30) /* t */

/* ---- Drawing ---- */

static inline gw_rect gw_make_rect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    gw_rect r = {(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
    return r;
}

/* Fill the whole screen with a color; not affected by the clip rectangle. */
static inline void gw_clear(gw_color c) { gw->gfx->clear(c); }
static inline void gw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, gw_color c)
{
    gw->gfx->fill_rect(gw_make_rect(x, y, w, h), c);
}
/* Drawing from now on only lands inside this rectangle; gw_reset_clip goes back to the whole screen. */
static inline void gw_set_clip(int32_t x, int32_t y, int32_t w, int32_t h)
{
    gw->gfx->set_clip(gw_make_rect(x, y, w, h));
}
/* Width and height of the screen (classic profile 320x240; modern profile 240 high and 240-427 wide; native mode 480
 * high and 640, 720 or 853 wide). */
static inline int32_t gw_width(void) { return (int32_t)gw->sys->screen_width(); }
static inline int32_t gw_height(void) { return (int32_t)gw->sys->screen_height(); }
static inline void gw_reset_clip(void) { gw_set_clip(0, 0, gw_width(), gw_height()); }
/* Draw text with the system font, 6x8 pixels per character. */
static inline void gw_text(int32_t x, int32_t y, const char *text, gw_color c)
{
    gw->gfx->draw_text(0, x, y, text, c);
}
/* Draw text in printf format; the result is at most 127 characters long. */
void gw_textf(int32_t x, int32_t y, gw_color c, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
/* Draw text with a font asset (a font block in the assets, a smooth text font, or an image with one frame per character
 * starting at the space); font 0 is the system font. */
static inline void gw_text_font(gw_handle font, int32_t x, int32_t y, const char *text, gw_color c)
{
    gw->gfx->draw_text(font, x, y, text, c);
}
void gw_textf_font(gw_handle font, int32_t x, int32_t y, gw_color c, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));
/* Width of the longest line of the text (pixels), for centering or right alignment; font 0 measures with the system
 * font. */
int32_t gw_text_width(gw_handle font, const char *text);
static inline void gw_image(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags)
{
    gw->gfx->draw_image(image, frame, x, y, flags);
}
static inline void gw_tiles(gw_handle tiles, const uint8_t *map, uint32_t map_w, uint32_t map_h,
                            int32_t x, int32_t y)
{
    gw->gfx->draw_tiles(tiles, map, map_w, map_h, x, y);
}


/* ---- Primitives ---- */

static inline void gw_pixel(int32_t x, int32_t y, gw_color c) { gw->gfx->fill_rect(gw_make_rect(x, y, 1, 1), c); }
/* Line segment; both end points are drawn. */
static inline void gw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color c)
{
    gw->gfx->draw_line(x0, y0, x1, y1, c);
}
/* Rectangle outline (1 pixel wide); for a solid one use gw_fill_rect. */
static inline void gw_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, gw_color c)
{
    gw->gfx->draw_rect(gw_make_rect(x, y, w, h), c);
}
/* Center (cx, cy), radius r (the diameter is 2r + 1 pixels). */
static inline void gw_draw_circle(int32_t cx, int32_t cy, int32_t r, gw_color c) { gw->gfx->draw_circle(cx, cy, r, c, 0); }
static inline void gw_fill_circle(int32_t cx, int32_t cy, int32_t r, gw_color c) { gw->gfx->draw_circle(cx, cy, r, c, 1); }
static inline void gw_fill_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color c)
{
    gw->gfx->fill_triangle(x0, y0, x1, y1, x2, y2, c);
}

/* ---- Drawing state: stays in effect once set, change it back when done ---- */

/* Everything drawn from now on is offset by (x, y): use gw_set_origin(-camera_x, -camera_y) for the camera and
 * gw_set_origin(0, 0) before drawing the interface.
 * gw_clear and the clip rectangle are not affected. */
static inline void gw_set_origin(int32_t x, int32_t y) { gw->gfx->set_origin(x, y); }
/* Everything drawn from now on is translucent, alpha from 0 (invisible) to 255 (opaque); the classic profile has 33
 * actual levels. */
static inline void gw_blend_alpha(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_ALPHA, alpha); }
/* Everything drawn from now on brightens the colors below it (glow, sparks, beams of light); alpha is the strength. */
static inline void gw_blend_add(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_ADD, alpha); }
/* Everything drawn from now on is multiplied with the colors below it: white changes nothing, black gives black. Use it
 * for light masks, darkening everything or tinting the picture; alpha is the strength. */
static inline void gw_blend_multiply(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_MULTIPLY, alpha); }
/* Go back to overwriting. */
static inline void gw_blend_none(void) { gw->gfx->set_blend(GW_BLEND_NONE, 255); }

/* ---- Other ways to draw images ---- */

/* Width and height of one frame of an image; both are 0 if it is not a valid image. */
static inline int32_t gw_image_width(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.width;
}
static inline int32_t gw_image_height(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.height;
}
static inline uint32_t gw_image_frames(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.frames;
}
/* A gw_image_draw at (x, y) with the defaults for all other parameters: start from it, change the fields you need, and
 * pass it to gw_image_ex.
 *     gw_image_draw d = gw_image_draw_at(x, y);
 *     d.angle = angle; d.origin_x = 8; d.origin_y = 8;
 *     gw_image_ex(img, frame, &d);
 * The fields are described at gw_image_draw in gw_api.h. */
static inline gw_image_draw gw_image_draw_at(int32_t x, int32_t y)
{
    gw_image_draw d = {sizeof(gw_image_draw), x, y, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; /* C++ too: no field names */
    return d;
}
static inline void gw_image_ex(gw_handle image, uint32_t frame, const gw_image_draw *draw)
{
    gw->gfx->draw_image_ex(image, frame, draw);
}
/* Draw every opaque pixel of the image in color: white flash on a hit, shadow, silhouette. */
static inline void gw_image_tinted(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags, gw_color color)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.flags = flags | GW_DRAW_TINT;
    d.tint = color;
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* Draw only the block (sx, sy, sw, sh) of a frame, with its top left corner at (x, y): health bars, progress bars, a
 * part of a large image. */
static inline void gw_image_part(gw_handle image, uint32_t frame, int32_t sx, int32_t sy, int32_t sw, int32_t sh, int32_t x,
                                 int32_t y)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.src = gw_make_rect(sx, sy, sw, sh);
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* ABI 2.20: draw the image lit by count lights, with its normal map (docs at gw_image_draw and gw_light in gw_api.h). Add
 * GW_DRAW_LIT_WHOLE to flags for characters and objects. Older systems draw it without the lights. */
static inline void gw_image_lit(gw_handle image, gw_handle normal, uint32_t frame, int32_t x, int32_t y, uint32_t flags,
                                const gw_light *lights, uint32_t count)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.flags = flags;
    d.normal = normal;
    d.lights = lights;
    d.light_count = count;
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* Rotate and scale around the center of the image, with the center drawn at (cx, cy). For angle, 4096 is a full turn,
 * and the direction matches gw_cos / gw_sin (clockwise on the screen); scale is a 16.16 fixed-point number: GW_FX_ONE
 * is the original size, GW_FX(2) is twice the size. */
static inline void gw_image_rotated(gw_handle image, uint32_t frame, int32_t cx, int32_t cy, int32_t angle, gw_fixed scale)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    gw_image_draw d = gw_image_draw_at(cx, cy);
    d.origin_x = (int16_t)(info.width / 2);
    d.origin_y = (int16_t)(info.height / 2);
    d.scale_x = scale;
    d.scale_y = scale;
    d.angle = angle;
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* Enlarge or reduce, with the top left corner at (x, y). */
static inline void gw_image_scaled(gw_handle image, uint32_t frame, int32_t x, int32_t y, gw_fixed scale)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.scale_x = scale;
    d.scale_y = scale;
    gw->gfx->draw_image_ex(image, frame, &d);
}

/* ---- Gradients and tile layers ---- */

/* Fill with a gradient from the color "from" to the color "to"; flags can be GW_GRADIENT_HORIZONTAL (left to right;
 * without it, top to bottom) and GW_GRADIENT_DITHER (dithering, reduces banding). */
static inline void gw_gradient(int32_t x, int32_t y, int32_t w, int32_t h, gw_color from, gw_color to, uint32_t flags)
{
    gw->gfx->fill_gradient(gw_make_rect(x, y, w, h), from, to, flags);
}
/* Draw a map of 16-bit cells at (x, y) (affected by the drawing origin like other drawing, so the camera moves it): the
 * low 12 bits n of a cell draw frame n-1 of the tile image (0 is empty), optionally with GW_TILE_FLIP_X /
 * GW_TILE_FLIP_Y. For scrolling, looping and offsets per row use gw_draw_layer. */
static inline void gw_draw_map(gw_handle tiles, const uint16_t *map, uint32_t map_w, uint32_t map_h, int32_t x, int32_t y)
{
    gw_image_info info = {0, 0, 0, 0};
    gw->gfx->image_info(tiles, &info);
    gw_tile_layer l = {sizeof(gw_tile_layer), tiles, map, (uint16_t)map_w, (uint16_t)map_h,
                       gw_make_rect(x, y, (int32_t)(map_w * info.width), (int32_t)(map_h * info.height)), 0, 0, 0, 0};
    gw->gfx->draw_tile_layer(&l);
}
/* All parameters: gw_tile_layer l = {sizeof(l), tiles, map, map_w, map_h, dest, scroll_x, scroll_y, line_scroll,
 * flags}; see gw_api.h. */
static inline void gw_draw_layer(const gw_tile_layer *layer) { gw->gfx->draw_tile_layer(layer); }

/* ---- Off-screen canvases ---- */

/* Create a canvas of width x height (same pixel format as the screen; takes width x height x 2 bytes of the game's
 * heap, x 4 on the modern profile; all black at first). Returns 0 on failure. */
static inline gw_handle gw_canvas(uint32_t width, uint32_t height) { return gw->gfx->canvas_create(width, height); }
static inline void gw_canvas_free(gw_handle canvas) { gw->gfx->canvas_free(canvas); }
/* Drawing from now on goes into this canvas; gw_set_target(0) goes back to the screen (this also happens by itself when
 * the game_render of each frame ends). */
static inline void gw_set_target(gw_handle canvas) { gw->gfx->set_target(canvas); }
/* Draw a canvas unchanged at (x, y). For scaling, rotation, translucency (call gw_blend_alpha first) and transparent
 * magenta (GW_DRAW_KEYED) use gw_draw_canvas_ex. */
static inline void gw_draw_canvas(gw_handle canvas, int32_t x, int32_t y)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    gw->gfx->draw_canvas(canvas, &d);
}
static inline void gw_draw_canvas_ex(gw_handle canvas, const gw_image_draw *draw) { gw->gfx->draw_canvas(canvas, draw); }
/* Draw a block of pixels computed by the game (gw_color values, 0xRRGGBB) at (x, y); scale is the enlargement (16.16,
 * GW_FX_ONE is the original size): compute at a low resolution, draw it enlarged. */
static inline void gw_draw_pixels(const gw_color *pixels, uint32_t width, uint32_t height, int32_t x, int32_t y, gw_fixed scale)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.scale_x = scale;
    d.scale_y = scale;
    gw->gfx->draw_pixels(pixels, width, height, &d);
}

/* ---- HD (ABI 2.1; for the rules see "Screen modes" and gw_shape in gw_api.h) ----
 * The game writes in "screens" in game.json which layers it provides, and the system picks the highest one that can be
 * used (the player can switch to pixel in the system menu).
 * Check gw_screen_mode() every frame (or on GW_EVENT_MENU_CLOSED) and compute the layout from gw_width() and
 * gw_height(). */

/* The current screen mode: GW_SCREEN_PIXEL, GW_SCREEN_HD, GW_SCREEN_NATIVE. */
static inline uint32_t gw_screen_mode(void) { return gw->sys->info(GW_INFO_SCREEN_MODE); }
/* Which canvas native mode (ABI 2.16) uses, told apart by gw_width(): GW_RATIO_4_3 (640 wide), GW_RATIO_3_2 (720),
 * GW_RATIO_16_9 (853). GW_RATIO_NONE outside native mode. */
#define GW_RATIO_NONE 0u
#define GW_RATIO_4_3  1u
#define GW_RATIO_3_2  2u
#define GW_RATIO_16_9 3u
static inline uint32_t gw_ratio(void)
{
    if (gw_screen_mode() != GW_SCREEN_NATIVE) {
        return GW_RATIO_NONE;
    }
    uint32_t w = gw->sys->screen_width();
    return w == GW_NATIVE_WIDTH_4_3 ? GW_RATIO_4_3 : w == GW_NATIVE_WIDTH_3_2 ? GW_RATIO_3_2 : GW_RATIO_16_9;
}
/* The scale of hd or native mode rounded up (for hd, 2 on RG34XX and 5 on a 1080-line screen); 1 on a device that
 * cannot do hd. Use it to choose assets and line widths. */
static inline uint32_t gw_density(void) { return gw->sys->info(GW_INFO_DENSITY); }
/* The language of the system (ABI 2.7): GW_LANG_EN, GW_LANG_ZH_HANS and so on; show English for a number you do not
 * know. Keep one entry of each text per language:
 *   static const char *const hello[] = {"Hello", "..."};  // English, Simplified Chinese (UTF-8)
 *   uint32_t l = gw_language(); gw_text(..., hello[l < 2 ? l : 0], ...);
 * It may only decide which text is drawn and must not affect game logic. */
static inline uint32_t gw_language(void) { return gw->sys->info(GW_INFO_LANGUAGE); }
/* The exact scale of hd mode (ABI 2.5, 16.16): 2.0 on RG34XX, 4.5 on a 1080-line screen; for a game that can use native
 * mode it is the scale of native mode (1.0 on RG34XX). */
static inline gw_fixed gw_scale(void)
{
    uint32_t s = gw->sys->info(GW_INFO_SCALE);
    return (gw_fixed)(s != 0 ? s : GW_FX_ONE);
}
/* Which device this is ("rg34xx", "gnw-zelda"): for drawing things that depend on the device, such as button
 * pictures. */
static inline const char *gw_device(void) { return gw->sys->device(); }
/* The shape of the body and the buttons (ABI 2.4, see gw_layout in gw_api.h): for drawing button hints; returns NULL on
 * a device whose body is not known. */
static inline const gw_layout *gw_layout_info(void) { return GW_HAS(gw->sys, layout) ? gw->sys->layout() : 0; }
/* The name printed on the key that opens the system menu (ABI 2.4): "GAME" on G&W, "MENU" on RG34XX. Use it in hints
 * such as "press this key to change the volume". */
static inline const char *gw_menu_key_name(void) { return GW_HAS(gw->sys, menu_key) ? gw->sys->menu_key() : "MENU"; }
/* The name printed on a button of this device (L1 on RG34XX is "L"); the usual name ("A", "L1", "START", "UP") if it is
 * not known. */
static inline const char *gw_button_name(uint32_t button)
{
    static const char *const names[14] = {"UP",     "DOWN", "LEFT", "RIGHT", "A",  "B",  "START",
                                          "SELECT", "X",    "Y",    "L1",    "R1", "L2", "R2"};
    const gw_layout *l = gw_layout_info();
    for (uint32_t i = 0; l != 0 && i < l->key_count; i++) {
        if (l->keys[i].button == button) {
            return l->keys[i].name;
        }
    }
    for (uint32_t i = 0; i < 14u; i++) {
        if (button == (1u << i)) {
            return names[i];
        }
    }
    return "?";
}
/* Draw a shape (gw_shape). The common ones are made by gw_shape_* below, and you can change their fields before
 * drawing. */
static inline void gw_fill_shape(const gw_shape *s) { gw->gfx->fill_shape(s); }
/* A gw_shape with everything 0 except size, kind and the color (works in both C and C++). */
static inline gw_shape gw_shape_new(uint32_t kind, gw_color c)
{
    gw_shape s;
    uint8_t *p = (uint8_t *)&s;
    for (uint32_t i = 0; i < sizeof(s); i++) {
        p[i] = 0;
    }
    s.size = sizeof(s);
    s.kind = (uint8_t)kind;
    s.color0 = c;
    return s;
}
/* Antialiased rounded rectangle: top left corner (x, y), width w, height h, corner radius r, all in 16.16 logical
 * coordinates (GW_FX(10.5), gw_fx_from_int(10)). */
static inline gw_shape gw_shape_rect(gw_fixed x, gw_fixed y, gw_fixed w, gw_fixed h, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_RECT, c);
    s.x0 = x;
    s.y0 = y;
    s.x1 = x + w;
    s.y1 = y + h;
    s.radius = r;
    return s;
}
/* Antialiased circle: center (cx, cy), radius r. */
static inline gw_shape gw_shape_circle(gw_fixed cx, gw_fixed cy, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_CIRCLE, c);
    s.x0 = cx;
    s.y0 = cy;
    s.radius = r;
    return s;
}
/* A soft glow: brightest at the center, fading outwards, fast at first and then slowly, to nothing at the radius.
 * Usually drawn after gw_blend_add. */
static inline gw_shape gw_shape_glow(gw_fixed cx, gw_fixed cy, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_circle(cx, cy, r, c);
    s.feather = r;
    s.edge_curve = GW_CURVE_EASE_IN;
    return s;
}
/* Antialiased line segment from (x0, y0) to (x1, y1), as wide as width, with semicircular ends. */
static inline gw_shape gw_shape_line(gw_fixed x0, gw_fixed y0, gw_fixed x1, gw_fixed y1, gw_fixed width, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_LINE, c);
    s.x0 = x0;
    s.y0 = y0;
    s.x1 = x1;
    s.y1 = y1;
    s.radius = width / 2;
    return s;
}
/* HD off-screen canvas (logical size width x height, stored at physical pixels), and blur (for bloom). */
static inline gw_handle gw_canvas_hd(uint32_t width, uint32_t height) { return gw->gfx->canvas_create_hd(width, height); }
static inline void gw_canvas_blur(gw_handle canvas, gw_fixed radius) { gw->gfx->canvas_blur(canvas, radius); }

/* ---- Smooth text (ABI 2.3; for the rules see draw_text_ex in gw_api.h) ----
 * Put NAME.sdkfont in the assets (its content is "noto-sans-sc 16": the sans-serif font for Chinese and English that
 * comes with the SDK, and 16 logical pixels per em) or NAME@16.ttf. The font built from it uses glyphs that match the
 * scale of the screen, is drawn at physical pixels in hd mode, and has the same widths at every density. gw_text_font
 * can use it too. */

/* A gw_text_draw with everything 0 except size, the position (left end of the top of the first line, in 16.16 logical
 * coordinates) and the color (works in both C and C++). */
static inline gw_text_draw gw_text_draw_new(gw_fixed x, gw_fixed y, gw_color c)
{
    gw_text_draw d;
    uint8_t *p = (uint8_t *)&d;
    for (uint32_t i = 0; i < sizeof(d); i++) {
        p[i] = 0;
    }
    d.size = sizeof(d);
    d.x = x;
    d.y = y;
    d.color = c;
    return d;
}
/* Draw text as described by d: the position can be fractional, with an optional shadow (GW_TEXT_SHADOW) and outline
 * (GW_TEXT_OUTLINE). */
static inline void gw_text_ex(gw_handle font, const char *text, const gw_text_draw *d) { gw->gfx->draw_text_ex(font, text, d); }
/* Width of the longest line of the text, in 16.16 logical pixels (to center: x = (gw_fx_from_int(gw_width()) - w) /
 * 2). */
static inline gw_fixed gw_text_width_ex(gw_handle font, const char *text) { return gw->gfx->text_width_ex(font, text); }

/* ---- Assets (compiled into the game package by gw pack, opened by name) ---- */

static inline gw_handle gw_asset(const char *name) { return gw->assets->open(name); }
/* Read an image, a font or a sound effect into memory now, so that the frame that first uses it does not have to read
 * the storage card. Call it in game_init. */
static inline int32_t gw_preload(gw_handle asset) { return gw->assets->preload(asset); }
/* Preload all assets with handles 1..count: gw_preload_all(ASSET_COUNT) (ASSET_COUNT is in the generated assets.h). */
static inline void gw_preload_all(uint32_t count)
{
    for (gw_handle h = 1; h <= count; h++) {
        (void)gw->assets->preload(h);
    }
}
/* Apply a palette asset (a palette block in a text sprite file): writes its colors to the matching indexes of the
 * palette; everything drawn from now on uses the new colors. */
void gw_use_palette(gw_handle palette);

/* ---- Input (GW_BUTTON_* bit masks) ---- */

static inline uint32_t gw_held(void) { return gw->input->held(); }
static inline uint32_t gw_pressed(void) { return gw->input->pressed(); }
static inline uint32_t gw_released(void) { return gw->input->released(); }
/* Rumble (ABI 2.12) with strength 0-255 for this many frames (at most GW_RUMBLE_MAX_FRAMES). A short rumble for
 * impacts, explosions and injuries: gw_rumble(200, 8); a light one: gw_rumble(90, 4). Does nothing on a device without
 * a motor. */
static inline void gw_rumble(uint32_t strength, uint32_t frames)
{
    if (GW_HAS(gw->input, rumble)) {
        gw->input->rumble(strength, frames);
    }
}

/* Buttons of a seat (ABI 2.13): in a match every seat has its own; in single player seat 0 is this device. All game
 * logic reads buttons by seat; for CPU seats the AI of the game provides the buttons. */
static inline uint32_t gw_seat_held(uint32_t seat)
{
    return GW_HAS(gw->input, seat_held) ? gw->input->seat_held(seat) : seat == 0 ? gw->input->held() : 0u;
}
static inline uint32_t gw_seat_pressed(uint32_t seat)
{
    return GW_HAS(gw->input, seat_pressed) ? gw->input->seat_pressed(seat) : seat == 0 ? gw->input->pressed() : 0u;
}
static inline uint32_t gw_seat_released(uint32_t seat)
{
    return GW_HAS(gw->input, seat_released) ? gw->input->seat_released(seat) : seat == 0 ? gw->input->released() : 0u;
}

/* ---- Sound ---- */

static inline void gw_play_sfx(gw_handle sound, uint32_t channel, uint32_t volume)
{
    (void)gw->audio->play_sfx(sound, channel, volume);
}
static inline void gw_play_music(gw_handle music, uint32_t loop) { (void)gw->audio->play_music(music, loop); }
static inline void gw_stop_music(void) { gw->audio->stop_music(); }
/* Music volume, 0-255, set separately from the volume of sound effects (which is a parameter of gw_play_sfx). */
static inline void gw_set_music_volume(uint32_t volume) { gw->audio->set_music_volume(volume); }

/* Play at a given pitch: pitch is the 16.16 playback speed; GW_FX_ONE is the original speed, GW_FX(2) one octave
 * higher, GW_FX(0.5) one octave lower.
 * Playing one sound effect at different pitches avoids making an asset for each pitch (for example a combo sound that
 * keeps rising). */
static inline void gw_play_sfx_pitch(gw_handle sound, uint32_t channel, uint32_t volume, gw_fixed pitch)
{
    gw_sfx s = {sizeof(gw_sfx), channel, volume, pitch, 0, 0, 0};
    (void)gw->audio->play_sfx_ex(sound, &s);
}
/* No channel given: the system picks a free one; if all are busy, it replaces the one that started earliest. Returns
 * the channel used, or -1 if nothing was played. */
static inline int32_t gw_play_sfx_auto(gw_handle sound, uint32_t volume)
{
    gw_sfx s = {sizeof(gw_sfx), GW_CHANNEL_AUTO, volume, 0, 0, 0, 0};
    return gw->audio->play_sfx_ex(sound, &s);
}
/* Play a sound effect in a loop until gw_stop_sfx(channel); its volume and pitch can then be changed with gw_set_sfx
 * (engines, alarms). */
static inline void gw_loop_sfx(gw_handle sound, uint32_t channel, uint32_t volume)
{
    gw_sfx s = {sizeof(gw_sfx), channel, volume, 0, 0, GW_SOUND_LOOP, 0};
    (void)gw->audio->play_sfx_ex(sound, &s);
}
static inline void gw_stop_sfx(uint32_t channel) { gw->audio->stop_sfx(channel); }
/* Change the volume and pitch of a sound effect that is playing (pitch 0 leaves the pitch unchanged). */
static inline void gw_set_sfx(uint32_t channel, uint32_t volume, gw_fixed pitch) { gw->audio->set_sfx(channel, volume, pitch); }
/* Whether this channel is still playing (derived from commands and the number of frames, so replays give the same
 * result and it can be used in logic). */
static inline uint32_t gw_sfx_playing(uint32_t channel) { return gw->audio->sfx_playing(channel); }
/* All parameters: gw_sfx s = {sizeof(gw_sfx), channel, volume, pitch, pan, flags, priority}; see gw_sfx in gw_api.h. */
static inline int32_t gw_play_sfx_ex(gw_handle sound, const gw_sfx *sfx) { return gw->audio->play_sfx_ex(sound, sfx); }

/* Pause and resume the music (for the game's own pause screen; the system pauses it by itself while the system menu is
 * open). */
static inline void gw_pause_music(void) { gw->audio->pause_music(1); }
static inline void gw_resume_music(void) { gw->audio->pause_music(0); }
/* Position the music has reached (milliseconds); 0 without music. To make the picture follow the beat: beat =
 * gw_music_position() * bpm / 60000. */
static inline uint32_t gw_music_position(void) { return gw->audio->music_position(); }
static inline uint32_t gw_music_playing(void) { return gw->audio->music_playing(); }
/* Fade the volume of the music to volume over this many frames. To fade out: gw_fade_music(0, 30). */
static inline void gw_fade_music(uint32_t volume, uint32_t frames) { gw->audio->fade_music(volume, frames); }
/* Play music and fade it in over fade_frames frames (0 means no fade); loops if loop is nonzero. */
static inline void gw_play_music_fade(gw_handle music, uint32_t loop, uint32_t fade_frames)
{
    gw_music m = {sizeof(gw_music), loop ? GW_SOUND_LOOP : 0u, 0, fade_frames};
    (void)gw->audio->play_music_ex(music, &m);
}
/* Play music starting at start_ms milliseconds (to switch to a "danger" version at the same position:
 * gw_play_music_at(next, 1, gw_music_position())). */
static inline void gw_play_music_at(gw_handle music, uint32_t loop, uint32_t start_ms)
{
    gw_music m = {sizeof(gw_music), loop ? GW_SOUND_LOOP : 0u, start_ms, 0};
    (void)gw->audio->play_music_ex(music, &m);
}

/* ---- Time and random numbers ---- */

/* Number of frames since game_init. */
static inline uint32_t gw_frame(void) { return gw->time->frame(); }
/* The random number generator of the system; the system provides and records the seed, so replays give the same
 * numbers. */
static inline uint32_t gw_random(void) { return gw->time->random(); }
/* Evenly distributed integer from 0 to n-1. */
static inline uint32_t gw_random_below(uint32_t n) { return (uint32_t)(((uint64_t)gw_random() * n) >> 32); }

/* ---- Save data: slots 0-3, protected against power loss by the system ---- */

static inline int32_t gw_save(uint32_t slot, const void *data, uint32_t len)
{
    return gw->storage->save(slot, data, len);
}
static inline int32_t gw_load(uint32_t slot, void *data, uint32_t len)
{
    return gw->storage->load(slot, data, len);
}

/* ---- Records: personal bests, lines to chase and achievements (ABI 2.8, see gw_records_api in gw_api.h and
 * docs/records.md) ----
 * On an older system without this table, submitting and unlocking do nothing, and there are no lines. */

static inline int gw_records_ok(void) { return GW_HAS(gw, records) && gw->records != 0; }
/* A run starts: which mode of records.modes is played in this run (index from 0). */
static inline void gw_record_begin(uint32_t mode)
{
    if (gw_records_ok()) {
        gw->records->begin(mode);
    }
}
/* A run ends, submit the score. Returns the bits GW_RECORD_* (GW_RECORD_NEW_BEST), or -1 if it was not accepted. */
static inline int32_t gw_record_submit(uint32_t mode, int32_t score)
{
    return gw_records_ok() ? gw->records->submit(mode, score) : -1;
}
/* Write the lines of this mode (personal best, the one to chase) to out; returns how many. */
static inline uint32_t gw_record_lines(uint32_t mode, gw_record_line *out, uint32_t max)
{
    return gw_records_ok() ? gw->records->lines(mode, out, max) : 0;
}
/* Unlock an achievement of records.achievements (index from 0): returns 1 if this call unlocked it, 0 if it was already
 * unlocked. */
static inline int32_t gw_unlock(uint32_t achievement)
{
    return gw_records_ok() ? gw->records->unlock(achievement) : -1;
}
static inline int gw_unlocked(uint32_t achievement)
{
    return gw_records_ok() && gw->records->unlocked(achievement) == 1;
}
/* Seed of the daily run (ABI 2.11): today (UTC) as the number of days since 1970-01-01. Returns 0 if the date is not
 * known or the system is older; do not offer the daily run then. */
static inline uint32_t gw_record_today(void)
{
    return gw_records_ok() && GW_HAS(gw->records, today) ? gw->records->today() : 0u;
}

/* ---- Matches (ABI 2.13, see gw_match_api in gw_api.h and docs/netplay.md) ----
 * An older system without this table has no matches: gw_match_info returns 0 and the rest do nothing. */

static inline int gw_match_ok(void) { return GW_HAS(gw, match) && gw->match != 0; }
/* In a match, fills in m and returns 1; in single player returns 0. */
static inline int gw_match_info(gw_match *m)
{
    m->size = sizeof(*m);
    return gw_match_ok() && gw->match->info(m) != 0;
}
/* The match is over: the place of each team; for co-op modes also whether it was cleared, and the score. Only the first
 * call counts. */
static inline void gw_match_end(const gw_match_result *r)
{
    if (gw_match_ok()) {
        gw->match->end(r);
    }
}
/* In single player, store the data to bring into matches (at most GW_SEAT_DATA bytes). */
static inline int32_t gw_seat_data_set(const void *data, uint32_t len)
{
    return gw_match_ok() ? gw->match->set_seat_data(data, len) : -1;
}
/* At the end of UPDATE, hand over the state that takes part in the logic (no pointers; clear the whole block to zero
 * before assigning); the devices compare its hash. */
static inline void gw_match_check(const void *state, uint32_t len)
{
    if (gw_match_ok()) {
        gw->match->check(state, len);
    }
}
/* "Online play" in the start menu (ABI 2.15): gw_online() tells whether it is possible now (GW_ONLINE_*, defined after
 * gw_info). This function asks the system to find players for online mode number mode (returns 0 if accepted; the game
 * is then asked to exit, and the system starts it again after the match). On an older system gw_online() is
 * GW_ONLINE_NONE and gw_match_online returns -1. */
static inline int32_t gw_match_online(uint32_t mode)
{
    return gw_match_ok() && gw->match->size >= 24u ? gw->match->online(mode) : -1;
}

/* Pixel avatar (ABI 2.9): the 8x8 little monster drawn from the avatar seed of an ABXYS account
 * (gw_record_line.avatar), the same as on the website. Each value in pix is an index into colors:
 * 0 background, 1 body, 2 dark side, 3 eyes. The website adds a border of one background cell on all sides (10x10), and
 * a game can draw it that way too. Pure computation, does not use the system. */
void gw_avatar(uint32_t seed, uint8_t pix[64], gw_color colors[4]);

/* ---- Device capabilities ----
 * The results may only be used to decide what to draw and what to play (how many particles, how rich the effects are);
 * they must not affect game logic: gw test runs the test scripts once on every platform and fails if the exported
 * states differ. */

#define GW_EFFECTS_BASIC    1u /* MCU handhelds such as G&W */
#define GW_EFFECTS_ENHANCED 2u /* Linux handhelds */

/* Get one capability of the device by its number (GW_INFO_*); returns 0 if the system does not know the number. */
static inline uint32_t gw_info(uint32_t key) { return GW_HAS(gw->sys, info) ? gw->sys->info(key) : 0; }
/* Effect level, at least GW_EFFECTS_BASIC. Test it with "at least": if (gw_effects() >= GW_EFFECTS_ENHANCED) { draw
 * more }. */
static inline uint32_t gw_effects(void)
{
    uint32_t level = gw_info(GW_INFO_EFFECTS);
    return level != 0 ? level : GW_EFFECTS_BASIC;
}
/* Whether a promotional video is being recorded. If so, the demo mode does not draw hints such as "DEMO" or "PRESS ANY
 * KEY": if (!gw_recording()) { draw the hint }. */
static inline int gw_recording(void) { return gw_info(GW_INFO_RECORDING) != 0; }
/* Whether online play is possible now (GW_ONLINE_*, ABI 2.15): the "online play" item of the start menu uses it to
 * decide whether it can be chosen and, if not, which reason to show. */
static inline uint32_t gw_online(void) { return gw_info(GW_INFO_ONLINE); }

/* ---- Debugging and testing ---- */

static inline void gw_log(const char *text) { gw->debug->log(text); }
void gw_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Export an integer for automated tests to read (the expect command of gw test). key is at most 31 bytes; at most 256
 * keys. */
static inline void gw_export_int(const char *key, int32_t value)
{
    gw->debug->export_state(key, &value, sizeof(value));
}

GW_EXTERN_C_END

/* The kit: ready-made solutions built on the interfaces above. Compiled into the game from source; only what is used
 * ends up in the game package. */
#include "kit/anim.h"
#include "kit/camera.h"
#include "kit/collide.h"
#include "kit/fx.h"
#include "kit/input.h"
#include "kit/light.h"
#include "kit/map.h"
#include "kit/move.h"
#include "kit/save.h"
#include "kit/scene.h"
#include "kit/text.h"
#include "kit/ui.h"

#endif
