#include "services/screen.h"

#include "hal/hal.h"
#include "services/settings.h"
#include "gw/gwp.h"

#include <string.h>

static gwr_canvas canvas;      /* the canvas of the classic profile and the system: 320x240, RGB565 */
static gwr_canvas ui_canvas;   /* the UI canvas at density 2: the screen's native resolution,
                                * drawn on the back buffer */
static gwr_canvas *active;     /* the canvas being shown: the classic one or the modern one */
static void *front, *back, *spare; /* spare: when the platform has a third buffer the three rotate
                                    * (hal_display_buffer); NULL when it does not */
static uint32_t dev_w, dev_h, dev_bpp; /* pixels of the screen and bytes per pixel */
static int lit;

#if HAL_SCALED_SCREEN
/* When the canvas and the screen differ in size or pixel format, the canvas is a separate block. When shown, it is
 * scaled up by scale, converted to the screen's format and drawn at (off_x, off_y) in the framebuffer.
 * One buffer is sized for the largest modern-profile picture (427x240, 32-bit), and the classic profile uses it too.
 * scale 0 means the canvas is the back buffer. */
#define LOGICAL_MAX (SCREEN_MODERN_MAX_W * SCREEN_H)
HAL_BULK_BSS static uint32_t logical[LOGICAL_MAX];
static gwr_canvas modern;      /* the modern-profile canvas: width given by the device, 240 high, 32-bit */
static uint32_t scale, off_x, off_y;
/* When scaling up, a row is first put together in memory and then copied whole to the framebuffer scale times. The
 * framebuffer is usually uncached, so reading it is slow (about 200 MB/s on the RG34XX; reading the previous row back
 * from the framebuffer to copy it took 10 ms for a full screen), and writing it in scattered pixels is slow too. When
 * a scaled row does not fit, the scale is reduced to match. */
static uint32_t row_buf[2048];

/* Upscaling filters (docs/launcher.md): the last row of each scaled block (scanlines), or its last column and last
 * row (LCD grid), is darkened. This is only computed just before showing and does not touch the canvas. The top-left
 * pixel of a block is unchanged, so unscale still gets the original picture back. */
#define SCANLINE_SHADE 141u /* darkened to 55% */
#define LCD_SHADE      200u /* darkened to 78% */
static uint32_t shade_buf[2048]; /* the last row of the blocks */

static uint32_t shade(uint32_t v, uint32_t k)
{
    return (((v & 0xFF00FFu) * k >> 8) & 0xFF00FFu) | (((v & 0x00FF00u) * k >> 8) & 0x00FF00u);
}

/* row_buf holds a scaled row (n pixels): computes the last row of the blocks; for the LCD grid it also darkens the
 * last column of each block. */
static void shade_row(uint32_t filter, uint32_t n)
{
    uint32_t k = filter == SETTINGS_FILTER_LCD ? LCD_SHADE : SCANLINE_SHADE;
    for (uint32_t i = 0; i < n; i += scale) {
        uint32_t d = shade(row_buf[i], k);
        for (uint32_t j = 0; j < scale; j++) {
            shade_buf[i + j] = d;
        }
        if (filter == SETTINGS_FILTER_LCD) {
            row_buf[i + scale - 1u] = d;
        }
    }
}

/* At density 2 the UI is drawn on this canvas in memory; to show it, the whole screen is written to the back buffer,
 * and nothing is read back from the framebuffer. Reason: the framebuffer is usually uncached and reading a full
 * screen is slow (about 7 ms on the RG34XX). Reading the front buffer into the back buffer each time the UI is shown
 * would cost that on every page turn in the launcher. The canvas in memory always holds the latest picture, so the UI
 * can keep drawing on top of it. It is sized for a large screen and only the part the size of the actual screen is
 * used (on Linux, pages never touched take no memory); a larger screen falls back to drawing on the back buffer. */
#define UI_COPY_MAX (1920u * 1200u)
HAL_BULK_BSS static uint32_t ui_copy[UI_COPY_MAX];
static int ui_in_ram;

/* Screen modes of modern-profile games (see gw_api.h): pictures of the hd and native modes are in hd_pixels (physical
 * pixels, no larger than the screen) and are shown centered at 1x. When the scale is above 1, the original drawing
 * calls first draw into the scratch area stage (logical size, at most the 16:9 native canvas); canvases with a scale
 * above 1 share it too (only one target is drawn at a time). A row has at most 2048 physical pixels (row_buf). */
#define STAGE_MAX (GW_NATIVE_WIDTH_16_9 * GW_NATIVE_HEIGHT)
HAL_BULK_BSS static uint32_t hd_pixels[UI_COPY_MAX];
HAL_BULK_BSS static uint32_t stage[STAGE_MAX];
/* The scale hd_num / hd_den of the hd mode: the smaller of screen height / 240 and screen width / picture width, in
 * lowest terms. It may be fractional (9/2 on a screen with 1080 rows, docs/sdk-and-abi.md). There is no hd mode
 * when it is not above 1. */
static uint32_t modern_w, hd_num = 1, hd_den = 1, screen_mode;
/* Native mode (docs/sdk-and-abi.md): the width of the canvas of the chosen ratio (0: this game cannot use native) and
 * the scale nat_num / nat_den from the canvas to the screen (not below 1, may be fractional). */
static uint32_t native_w, nat_num = 1, nat_den = 1;
#define ROW_MAX (sizeof(row_buf) / sizeof(row_buf[0]))
/* Physical pixels of a logical length at scale n / d: round(v * n / d), the same as gwr_px. */
static uint32_t px(uint32_t v, uint32_t n, uint32_t d) { return (uint32_t)(((uint64_t)v * n * 2u + d) / (2u * d)); }
static uint32_t hd_px(uint32_t v) { return px(v, hd_num, hd_den); }

/* Reduces to lowest terms. */
static void reduce(uint32_t *n, uint32_t *d)
{
    uint32_t a = *n, b = *d;
    while (b != 0) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    *n /= a;
    *d /= a;
}

/* The scale n / d that fits a cw x ch picture into the screen with its aspect ratio kept (the smaller of screen width
 * / cw and screen height / ch), in lowest terms. Returns 0 when it is below 1, above 6, or the result does not fit (a
 * row larger than row_buf, or the whole larger than hd_pixels). */
static int fit(uint32_t cw, uint32_t ch, uint32_t *n, uint32_t *d)
{
    if ((uint64_t)dev_h * cw <= (uint64_t)dev_w * ch) {
        *n = dev_h;
        *d = ch;
    } else {
        *n = dev_w;
        *d = cw;
    }
    reduce(n, d);
    uint32_t pw = px(cw, *n, *d), ph = px(ch, *n, *d);
    return *n >= *d && *n <= 6u * *d && pw <= ROW_MAX && pw <= dev_w && ph <= dev_h && (uint64_t)pw * ph <= UI_COPY_MAX;
}

/* Resamples a whole picture to a new size by nearest pixel (keeps the old picture when the mode changes). */
static void resample(const uint32_t *src, uint32_t sw, uint32_t sh, uint32_t *dst, uint32_t dw, uint32_t dh)
{
    for (uint32_t y = 0; y < dh; y++) {
        const uint32_t *row = src + (uint64_t)y * sh / dh * sw;
        for (uint32_t x = 0; x < dw; x++) {
            dst[y * dw + x] = row[(uint64_t)x * sw / dw];
        }
    }
}

static uint32_t expand565(uint32_t v)
{
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

static uint32_t pack565(uint32_t c)
{
    return ((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu);
}

static void layout(void)
{
    uint32_t w = (uint32_t)active->width, h = (uint32_t)active->height;
    scale = dev_w / w < dev_h / h ? dev_w / w : dev_h / h;
    scale = scale * w * dev_bpp > sizeof(row_buf) ? (uint32_t)sizeof(row_buf) / (w * dev_bpp) : scale;
    off_x = (dev_w - w * scale) / 2u;
    off_y = (dev_h - h * scale) / 2u;
}

/* Writes screen rows y0 to y1 (y1 not included, all inside the picture) of the scaled picture to
 * the same position in fb. */
static void blit_rows(void *fb, uint32_t y0, uint32_t y1)
{
    uint32_t w = (uint32_t)active->width, bytes = w * scale * dev_bpp;
    /* The upscaling filter is only applied to a pixel layer scaled by an integer: the classic profile, or the pixel
     * mode of the modern profile (the hd and native modes are copied at 1x without it) */
    int pixel_layer = active == &canvas || (active == &modern && screen_mode == GW_SCREEN_PIXEL);
    uint32_t filter = pixel_layer && dev_bpp == 4u && scale >= 2u ? settings_filter() : SETTINGS_FILTER_SHARP;
    for (uint32_t y = (y0 - off_y) / scale; off_y + y * scale < y1; y++) {
        const uint32_t *s32 = (const uint32_t *)active->pixels + y * w;
        const uint16_t *s16 = (const uint16_t *)active->pixels + y * w;
        if (dev_bpp == 4u) {
            uint32_t *o = row_buf;
            for (uint32_t x = 0; x < w; x++) {
                uint32_t v = active->bpp == 4u ? s32[x] : expand565(s16[x]);
                for (uint32_t k = 0; k < scale; k++) {
                    *o++ = v;
                }
            }
            if (filter != SETTINGS_FILTER_SHARP) {
                shade_row(filter, w * scale);
            }
        } else {
            uint16_t *o = (uint16_t *)row_buf;
            for (uint32_t x = 0; x < w; x++) {
                uint16_t v = (uint16_t)(active->bpp == 2u ? s16[x] : pack565(s32[x]));
                for (uint32_t k = 0; k < scale; k++) {
                    *o++ = v;
                }
            }
        }
        for (uint32_t k = 0; k < scale; k++) {
            uint32_t at = off_y + y * scale + k;
            if (at >= y0 && at < y1) {
                memcpy((uint8_t *)fb + (at * dev_w + off_x) * dev_bpp,
                       filter != SETTINGS_FILTER_SHARP && k == scale - 1u ? shade_buf : row_buf, bytes);
            }
        }
    }
}

static void front_here(void);

static void blit_scaled(void *fb)
{
    blit_rows(fb, off_y, off_y + (uint32_t)active->height * scale);
}

/* Writes the whole UI canvas in memory to the back buffer (the framebuffer is only written). */
static void ui_copy_to_back(void)
{
    memcpy(back, ui_copy, dev_w * dev_h * dev_bpp);
}

/* Start of an overlay: the UI canvas in memory becomes the scaled last frame of the game. The black borders may still
 * hold the previous overlay, so they are cleared first. */
static void ui_copy_from_game(void)
{
    memset(ui_copy, 0, dev_w * dev_h * dev_bpp);
    blit_scaled(ui_copy);
}

/* Clears the part of framebuffer fb outside the scaled picture (the black borders): only writes, no reads. */
static void clear_borders(void *fb)
{
    uint32_t h = (uint32_t)active->height * scale, w = (uint32_t)active->width * scale, row = dev_w * dev_bpp;
    uint8_t *p = (uint8_t *)fb;
    memset(p, 0, off_y * row);
    memset(p + (off_y + h) * row, 0, (dev_h - off_y - h) * row);
    for (uint32_t y = off_y; y < off_y + h; y++) {
        memset(p + y * row, 0, off_x * dev_bpp);
        memset(p + y * row + (off_x + w) * dev_bpp, 0, (dev_w - off_x - w) * dev_bpp);
    }
}

/* The reverse of scaling up: takes one of every scale pixels and converts it back to the canvas format (the screen's
 * format is no coarser than the canvas's, so nothing is lost). */
static void unscale(const void *fb)
{
    uint32_t w = (uint32_t)active->width, h = (uint32_t)active->height;
    for (uint32_t y = 0; y < h; y++) {
        uint32_t row = (off_y + y * scale) * dev_w + off_x;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v = dev_bpp == 4u ? ((const uint32_t *)fb)[row + x * scale] : ((const uint16_t *)fb)[row + x * scale];
            if (active->bpp != dev_bpp) {
                v = active->bpp == 4u ? expand565(v) : pack565(v);
            }
            if (active->bpp == 4u) {
                ((uint32_t *)active->pixels)[y * w + x] = v;
            } else {
                ((uint16_t *)active->pixels)[y * w + x] = (uint16_t)v;
            }
        }
    }
}
#else
#define scale 0u
#define ui_in_ram 0
static void ui_copy_to_back(void) {}
static void ui_copy_from_game(void) {}
static void blit_scaled(void *fb) { (void)fb; }
static void unscale(const void *fb) { (void)fb; }
static void clear_borders(void *fb) { (void)fb; }
#endif

gwr_canvas *screen_init(void)
{
    if (!lit) {
        const hal_device *dev = hal_device_info();
        gwr_select_costs(dev->draw_costs); /* canvases created from now on count draw cost by this device's weights */
        dev_w = dev->screen_width;
        dev_h = dev->screen_height;
        dev_bpp = dev->display_bpp;
        front = hal_display_buffer(0);
        back = hal_display_buffer(1);
        spare = hal_display_buffer(2);
        memset(front, 0, dev_w * dev_h * dev_bpp);
        memset(back, 0, dev_w * dev_h * dev_bpp);
        if (spare != 0) {
            memset(spare, 0, dev_w * dev_h * dev_bpp);
        }
        void *pixels = back;
        active = &canvas;
#if HAL_SCALED_SCREEN
        if (dev_w != SCREEN_W || dev_h != SCREEN_H || dev_bpp != 2u) {
            pixels = logical;
            if (screen_density() == 2) {
                ui_in_ram = dev_w * dev_h <= UI_COPY_MAX;
                gwr_init(&ui_canvas, ui_in_ram ? (void *)ui_copy : back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
            }
        }
#endif
        hal_display_on(front);
        settings_apply_brightness();
        gwr_init(&canvas, pixels, SCREEN_W, SCREEN_H, 2);
#if HAL_SCALED_SCREEN
        if (pixels == logical) {
            layout();
        }
#endif
        lit = 1;
    }
    return &canvas;
}

gwr_canvas *screen_game(uint32_t tier, uint32_t ratios)
{
    screen_init();
#if HAL_SCALED_SCREEN
    native_w = 0;
    nat_num = nat_den = 1;
#else
    (void)ratios;
#endif
    if (tier == GW_TIER_CLASSIC) {
        active = &canvas;
#if HAL_SCALED_SCREEN
        if (canvas.pixels == logical) {
            layout();
        }
#endif
        return &canvas;
    }
#if HAL_SCALED_SCREEN
    uint32_t w = hal_device_info()->modern_width;
    if (tier == GW_TIER_MODERN && w >= SCREEN_MODERN_MIN_W && w <= SCREEN_MODERN_MAX_W) {
        gwr_init(&modern, logical, (int32_t)w, SCREEN_H, 4);
        memset(logical, 0, w * SCREEN_H * 4u);
        memset(stage, 0xFF, sizeof(stage)); /* all GWR_STAGE_EMPTY */
        active = &modern;
        layout();
        modern_w = w;
        if (dev_bpp != 4u || !fit(w, SCREEN_H, &hd_num, &hd_den) || hd_num == hd_den) {
            hd_num = hd_den = 1;
        }
        /* Native: of the ratios the game has, take the one that covers the most of the screen when scaled; ratios
         * whose canvas does not fit the screen are not used. */
        static const uint32_t bits[3] = {GWP_SCREENS_4_3, GWP_SCREENS_3_2, GWP_SCREENS_16_9};
        static const uint32_t widths[3] = {GW_NATIVE_WIDTH_4_3, GW_NATIVE_WIDTH_3_2, GW_NATIVE_WIDTH_16_9};
        uint64_t best = 0;
        for (uint32_t k = 0; dev_bpp == 4u && k < 3u; k++) {
            uint32_t n, d;
            if ((ratios & bits[k]) != 0 && fit(widths[k], GW_NATIVE_HEIGHT, &n, &d)) {
                uint64_t area = (uint64_t)px(widths[k], n, d) * px(GW_NATIVE_HEIGHT, n, d);
                if (area > best) {
                    best = area;
                    native_w = widths[k];
                    nat_num = n;
                    nat_den = d;
                }
            }
        }
        screen_mode = GW_SCREEN_PIXEL;
        return &modern;
    }
#endif
    return 0;
}

gwr_canvas *screen_canvas(void)
{
    return active;
}

uint32_t screen_game_density(void)
{
#if HAL_SCALED_SCREEN
    uint32_t n, d;
    screen_game_scale(&n, &d);
    return (n + d - 1u) / d;
#else
    return 1;
#endif
}

void screen_game_scale(uint32_t *num, uint32_t *den)
{
#if HAL_SCALED_SCREEN
    *num = active != &modern ? 1u : native_w != 0 ? nat_num : hd_num;
    *den = active != &modern ? 1u : native_w != 0 ? nat_den : hd_den;
#else
    *num = *den = 1;
#endif
}

uint32_t screen_best_mode(void)
{
#if HAL_SCALED_SCREEN
    if (active != &modern || dev_bpp != 4u) {
        return GW_SCREEN_PIXEL;
    }
    if (native_w != 0) {
        return GW_SCREEN_NATIVE;
    }
    return hd_num > hd_den ? GW_SCREEN_HD : GW_SCREEN_PIXEL;
#else
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t screen_set_mode(uint32_t mode)
{
#if HAL_SCALED_SCREEN
    if (active != &modern) {
        return GW_SCREEN_PIXEL;
    }
    if (mode == GW_SCREEN_HD && native_w != 0) {
        mode = GW_SCREEN_NATIVE; /* for a game that can use native, native is the only layer above pixel */
    }
    if (mode > screen_best_mode()) {
        mode = screen_best_mode();
    }
    if (mode == screen_mode) {
        return mode;
    }
    front_here();
    uint32_t w = modern_w, h = SCREEN_H, n = 1, d = 1, lw = modern_w, lh = SCREEN_H;
    uint32_t *pixels = logical;
    if (mode == GW_SCREEN_HD) {
        n = hd_num;
        d = hd_den;
        w = hd_px(modern_w);
        h = hd_px(SCREEN_H);
        pixels = hd_pixels;
    } else if (mode == GW_SCREEN_NATIVE) {
        n = nat_num;
        d = nat_den;
        lw = native_w;
        lh = GW_NATIVE_HEIGHT;
        w = px(lw, n, d);
        h = px(lh, n, d);
        pixels = hd_pixels;
    }
    if (pixels != modern.pixels) {
        resample((const uint32_t *)modern.pixels, (uint32_t)modern.width, (uint32_t)modern.height, pixels, w, h);
    } else {
        memset(pixels, 0, w * h * 4u);
    }
    modern.pixels = pixels;
    modern.width = (int32_t)w;
    modern.height = (int32_t)h;
    memset(stage, 0xFF, sizeof(stage)); /* the logical size changed: fill the scratch area with GWR_STAGE_EMPTY again */
    gwr_set_scale(&modern, n, d, (int32_t)lw, (int32_t)lh, stage);
    screen_mode = mode;
    memset(front, 0, dev_w * dev_h * dev_bpp); /* the picture's position and size changed: clear
                                                * the black borders again */
    memset(back, 0, dev_w * dev_h * dev_bpp);
    if (spare != 0) {
        memset(spare, 0, dev_w * dev_h * dev_bpp);
    }
    layout();
    return mode;
#else
    (void)mode;
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t screen_mode_now(void)
{
#if HAL_SCALED_SCREEN
    return active == &modern ? screen_mode : GW_SCREEN_PIXEL;
#else
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t *screen_stage(void)
{
#if HAL_SCALED_SCREEN
    return stage;
#else
    return 0;
#endif
}

uint32_t screen_density(void)
{
#if HAL_SCALED_SCREEN
    const hal_device *dev = hal_device_info();
    return dev->screen_width >= 2u * SCREEN_W && dev->screen_height >= 2u * SCREEN_H ? 2u : 1u;
#else
    return 1;
#endif
}

void screen_ui_scale(uint32_t *num, uint32_t *den)
{
    *num = screen_density();
    *den = 1;
#if HAL_SCALED_SCREEN
    const hal_device *dev = hal_device_info();
    uint32_t w = dev->screen_width, h = dev->screen_height, n = w * 2u <= h * 3u ? w : h, d = w * 2u <= h * 3u ? 360u : 240u;
    if (*num == 2u && n > 2u * d) {
        uint32_t a = n, b = d;
        while (b != 0) {
            uint32_t r = a % b;
            a = b;
            b = r;
        }
        *num = n / a;
        *den = d / a;
    }
#endif
}

int screen_filters(void)
{
#if HAL_SCALED_SCREEN
    return screen_density() == 2 && hal_device_info()->display_bpp == 4u;
#else
    return 0;
#endif
}

gwr_canvas *screen_ui(void)
{
    return screen_density() == 2 ? &ui_canvas : active;
}

/* The back buffer just shown becomes the front buffer. The new back buffer is the one off the screen the longest (the
 * third buffer when there is one; the old front buffer goes to the end of the line). */
static void swap(void)
{
    void *shown = back;
    if (spare != 0) {
        back = spare;
        spare = front;
    } else {
        back = front;
    }
    front = shown;
}

/* ---- A picture drawn by the GPU ----
 * It stays there and is shown from there. As soon as something here needs the pixels, they are brought into the canvas,
 * and from then on the picture is like any other. */
static void (*bring)(void); /* not NULL: the newest picture of the game is on the GPU only */
static int covered;
#if HAL_SCALED_SCREEN
static int gpu_shown; /* what is on the screen came from the GPU: the front buffer is older */

static void pixels_here(void)
{
    void (*fn)(void) = bring;
    bring = 0;
    if (fn != 0) {
        fn();
    }
}

/* The front buffer is the picture on the screen again. */
static void front_here(void)
{
    pixels_here();
    if (gpu_shown) {
        gpu_shown = 0;
        blit_scaled(back);
        swap();
    }
}
#else
static void pixels_here(void) {}
static void front_here(void) {}
#endif

void screen_on_gpu(void (*fn)(void))
{
    bring = fn;
}

int screen_covered(void)
{
    return covered;
}

/* ---- Notice on top (the volume notice, apps/ui.c): drawn on the back buffer before showing, without touching the
 * canvases of the UI and the game ---- */
static void (*osd_draw)(gwr_canvas *c);
static gwr_canvas osd_canvas;
enum { SHOWN_NONE, SHOWN_UI, SHOWN_GAME, SHOWN_OVERLAY };
static int last_shown; /* what was last shown: screen_redisplay shows the same again */

void screen_set_osd(void (*draw)(gwr_canvas *c))
{
    osd_draw = draw;
}

/* ---- A layer over the game's picture (the records results bar and achievement badges, apps/records_ui.c) ----
 * Drawn before a game frame is shown, only inside the game's picture (when scaled it does not touch the black borders,
 * which are only cleared at initialization). Before drawing, the rows to be covered are reported (screen_layer_rows):
 * - When the game's picture is shown scaled, these rows of it are put together in the UI canvas in memory, the layer
 *   is drawn there, and the finished rows are written to the back buffer whole. Reason: frosted glass and text need to
 *   read the picture below, and the framebuffer is uncached, so reading it pixel by pixel is slow (on the RG34XX,
 *   drawing directly on the back buffer made the results bar take over 8 ms per frame). Nobody uses this canvas while
 *   a game runs, and it is rewritten as a whole when the system menu opens.
 * - When the game draws directly on the back buffer (not scaled), these rows are saved and restored after showing, so
 *   nothing of the layer is left on the game's canvas. */
static void (*layer_draw)(gwr_canvas *c);
static gwr_canvas layer_canvas;
#if HAL_SCALED_SCREEN
#define LAYER_SAVE_MAX (1920u * 4u * 480u) /* the tallest is 92 units, at up to 5 pixels each */
#else
#define LAYER_SAVE_MAX (320u * 2u * 48u) /* G&W: the results bar and the achievement badge take 22 rows
                                          * each (AHB SRAM is tight) */
#endif
HAL_BULK_BSS static uint8_t layer_save[LAYER_SAVE_MAX];
static int32_t layer_rows[4][2];
static uint32_t layer_bands, layer_used;

void screen_set_layer(void (*draw)(gwr_canvas *c))
{
    layer_draw = draw;
}

#if HAL_SCALED_SCREEN
static int scaled_rows(int32_t y0, int32_t y1)
{
    int32_t top = (int32_t)off_y, end = (int32_t)(off_y + (uint32_t)active->height * scale);
    y0 = y0 < top ? top : y0;
    y1 = y1 > end ? end : y1;
    if (y1 <= y0 || !ui_in_ram) {
        return 0; /* screens whose UI canvas is not in memory: draw directly on the back buffer; the game's picture is
                   * copied whole every frame, so there is nothing to save */
    }
    if (layer_bands == 4u) {
        return -1;
    }
    if (bring != 0) {
        pixels_here();
        blit_scaled(back);
    }
    covered = 1;
    blit_rows(ui_copy, (uint32_t)y0, (uint32_t)y1);
    layer_rows[layer_bands][0] = y0;
    layer_rows[layer_bands][1] = y1;
    layer_bands++;
    return 0;
}

/* Writes the finished rows to the back buffer (only writes the framebuffer, and leaves the black borders alone). */
static void scaled_rows_to_back(void)
{
    size_t row = (size_t)dev_w * dev_bpp, x = (size_t)off_x * dev_bpp, n = (size_t)active->width * scale * dev_bpp;
    for (uint32_t i = 0; i < layer_bands; i++) {
        for (int32_t y = layer_rows[i][0]; y < layer_rows[i][1]; y++) {
            memcpy((uint8_t *)back + (size_t)y * row + x, (const uint8_t *)ui_copy + (size_t)y * row + x, n);
        }
    }
    layer_bands = 0;
}
#endif

int screen_layer_rows(int32_t y0, int32_t y1)
{
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        return scaled_rows(y0, y1);
    }
#endif
    y0 = y0 < 0 ? 0 : y0;
    y1 = y1 > (int32_t)dev_h ? (int32_t)dev_h : y1;
    if (y1 <= y0) {
        return 0;
    }
    size_t row = (size_t)dev_w * dev_bpp, n = (size_t)(y1 - y0) * row;
    if (layer_bands == 4u || layer_used + n > sizeof(layer_save)) {
        return -1;
    }
    memcpy(layer_save + layer_used, (uint8_t *)back + (size_t)y0 * row, n);
    layer_rows[layer_bands][0] = y0;
    layer_rows[layer_bands][1] = y1;
    layer_bands++;
    layer_used += n;
    return 0;
}

static void draw_layer(void)
{
    layer_bands = layer_used = 0;
    if (layer_draw == 0) {
        return;
    }
    gwr_init(&layer_canvas, back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        layer_canvas.pixels = ui_in_ram ? (void *)ui_copy : back;
        gwr_set_clip(&layer_canvas, (gw_rect){(int16_t)off_x, (int16_t)off_y, (int16_t)((uint32_t)active->width * scale),
                                              (int16_t)((uint32_t)active->height * scale)});
    }
#endif
    layer_draw(&layer_canvas);
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        scaled_rows_to_back();
    }
#endif
}

/* After showing: the back buffer is now a copy of the frame just shown; restores the covered rows
 * to what the game drew. */
static void restore_layer(void)
{
    size_t row = (size_t)dev_w * dev_bpp, at = 0;
    for (uint32_t i = 0; i < layer_bands; i++) {
        size_t n = (size_t)(layer_rows[i][1] - layer_rows[i][0]) * row;
        memcpy((uint8_t *)back + (size_t)layer_rows[i][0] * row, layer_save + at, n);
        at += n;
    }
    layer_bands = layer_used = 0;
}

/* Only drawn when the whole back buffer is rewritten every time (density 2, with the UI in memory or the game scaled
 * onto it), so the notice does not stay in the picture. */
static void draw_osd(int rewritten)
{
    if (osd_draw != 0 && rewritten && screen_density() == 2) {
        gwr_init(&osd_canvas, back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
        osd_draw(&osd_canvas);
    }
}

void screen_redisplay(void)
{
    front_here();
    if (last_shown == SHOWN_GAME && scale != 0) {
        blit_scaled(back);
        draw_layer();
        draw_osd(1);
        hal_display_show(back);
        swap();
    } else if ((last_shown == SHOWN_UI || last_shown == SHOWN_OVERLAY) && ui_in_ram) {
        ui_copy_to_back();
        draw_osd(1);
        hal_display_show(back);
        if (last_shown == SHOWN_UI) {
            swap(); /* an overlay does not swap: the front buffer stays the last frame of the game */
        }
    }
}

void screen_present_ui(void)
{
    if (screen_density() != 2) {
        screen_present();
        return;
    }
    front_here();
    last_shown = SHOWN_UI;
    if (ui_in_ram) {
        ui_copy_to_back();
        draw_osd(1);
        hal_display_show(back);
        swap();
        return;
    }
    hal_display_show(back);
    swap();
    memcpy(back, front, dev_w * dev_h * dev_bpp);
    ui_canvas.pixels = back;
}

void screen_overlay_begin(void)
{
    front_here();
    if (screen_density() != 2) {
        return;
    }
    if (ui_in_ram) { /* the overlay is drawn on the scaled last frame of the game in memory */
        ui_copy_from_game();
        return;
    }
    blit_scaled(back); /* the back buffer now holds the last frame of the game, and the overlay is drawn on
                        * it at native resolution */
    ui_canvas.pixels = back;
}

void screen_present(void)
{
    last_shown = SHOWN_GAME;
    covered = osd_draw != 0;
    if (covered) {
        pixels_here();
    }
    if (scale != 0 && bring == 0) {
        blit_scaled(back); /* the black borders were cleared at initialization and nothing draws there since (notices
                            * are drawn in the middle of the picture and do not touch them) */
    }
    draw_layer(); /* may bring the picture here */
#if HAL_SCALED_SCREEN
    gpu_shown = bring != 0;
    if (gpu_shown) {
        hal_gpu_show(off_x, off_y);
        return;
    }
#endif
    draw_osd(scale != 0);
    hal_display_show(back);
    swap();
    if (scale == 0) {
        memcpy(back, front, dev_w * dev_h * dev_bpp);
        restore_layer();
        active->pixels = back;
    }
}

const void *screen_shown(void)
{
    front_here();
    return front;
}

void screen_wait_frame(void)
{
#if HAL_SCALED_SCREEN
    if (gpu_shown) {
        hal_gpu_show(off_x, off_y);
        return;
    }
#endif
    hal_display_show(front);
}

void screen_show_overlay(void)
{
    if (scale != 0 && screen_density() != 2) {
        blit_scaled(back);
    }
    last_shown = SHOWN_OVERLAY;
    if (ui_in_ram) {
        ui_copy_to_back();
    }
    draw_osd(ui_in_ram);
    hal_display_show(back);
}

void screen_close_overlay(void)
{
    if (ui_in_ram) {
        /* The overlay wrote the whole back buffer: the next frame redraws the game's picture, so only the black
         * borders need clearing. The front buffer is still the last frame of the game */
        clear_borders(back);
    } else if (screen_density() == 2) {
        memcpy(back, front, dev_w * dev_h * dev_bpp); /* the UI was drawn on the back buffer; the canvas (the last
                                                       * frame of the game) was not touched */
    } else if (scale != 0) {
        unscale(front);
    } else {
        memcpy(back, front, dev_w * dev_h * dev_bpp);
    }
    hal_display_show(front);
}
