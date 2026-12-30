/* Screen: two framebuffers shown in turn. The system UI and games all draw on a canvas, and screen_present shows
 * it at vertical blank. What is on the canvas carries over from frame to frame, as with a single buffer.
 * The canvas has the game's logical resolution and pixel format: 320x240 RGB565 for the classic profile and the
 * system; for the modern profile, 240 high, a width given by the device, 32-bit (see docs/sdk-and-abi.md). When
 * the screen has the same size and format as the canvas, the canvas is the back buffer (after showing it, its
 * content is copied to the new back buffer). Otherwise the canvas is a separate block, scaled up by an integer,
 * centered and converted to the screen's format when shown, with black borders around it.
 * The system UI (launcher, settings, system menu) uses the UI canvas. When both the width and height of the screen
 * are at least twice the logical resolution, the density is 2 and the UI canvas has the screen's native
 * resolution; otherwise the density is 1 and the UI canvas is the canvas above. The UI layer (apps/ui.h) converts
 * coordinates by the density. */
#ifndef GWGO_SCREEN_H
#define GWGO_SCREEN_H

#include <stdint.h>

#include "gw_render.h"

/* Logical resolution of the canvas of the classic profile and the system. The modern profile has the same height and
 * a width in the range below. */
#define SCREEN_W 320
#define SCREEN_H 240
#define SCREEN_MODERN_MIN_W 240
#define SCREEN_MODERN_MAX_W 427

/* Lights up the screen (the LCD is initialized only on the first call; the backlight follows the system
 * settings) and returns the canvas of the classic profile and the system. Devices whose screen is smaller than
 * the picture are not supported. */
gwr_canvas *screen_init(void);
/* The game's canvas: switches to the canvas of the profile (GW_TIER_*), which is what is shown from then on. Returns
 * 0 when the device cannot run this profile.
 * ratios says which native ratios a modern-profile game has (GWP_SCREENS_4_3 etc. in gwp.h). The one for this screen
 * is chosen from them (docs/sdk-and-abi.md); when none fits, the game has no native mode. */
gwr_canvas *screen_game(uint32_t tier, uint32_t ratios);
/* The UI density (1 or 2, decided only by the device's screen size) and the UI canvas (available after screen_init). */
uint32_t screen_density(void);
/* How many pixels one UI unit takes, as the fraction num / den in lowest terms (docs/launcher.md): 1 at density 1; at
 * density 2 the largest scale at which 360x240 units (the layout of the RG34XX) still fit, and at least 2. It can be
 * fractional: 8/3 at 960x640. */
void screen_ui_scale(uint32_t *num, uint32_t *den);
/* Whether this device can apply an upscaling filter to classic-profile games (docs/launcher.md): the screen is 32-bit
 * and the scale is at least 2. If so, screen_present applies settings_filter to pictures of the classic profile and
 * of the pixel mode of the modern profile; the hd and native modes and the UI are not filtered. */
int screen_filters(void);
gwr_canvas *screen_ui(void);
/* Shows the UI canvas (its content carries over from frame to frame). */
void screen_present_ui(void);
/* The current canvas. */
gwr_canvas *screen_canvas(void);
/* Screen modes of modern-profile games (see gw_api.h; for use after screen_game has switched to the modern profile).
 * screen_game_density: the scale from screen_game_scale rounded up (the scale may be fractional); 1 when there is
 * only the pixel layer.
 * screen_best_mode: the highest layer this device can use (native when the game can use it, otherwise hd or pixel).
 * screen_set_mode: changes the mode (an unsupported one falls back to the highest usable layer). The screen canvas
 * changes to the new size and scale in place, the old picture is scaled and kept, and the clip rectangle is reset.
 * Returns the actual mode.
 * screen_mode_now: the current mode.
 * screen_stage: the scratch area shared by canvases with a scale above 1 (at most 853x480 logical pixels). */
uint32_t screen_game_density(void);
/* The exact scale num / den of the layer above pixel (may be fractional, e.g. 9/2): when the game can use native, the
 * scale from the native canvas to the screen; otherwise that of hd. 1/1 when the picture is not modern profile. It
 * does not change during a game (assets are prepared for it in advance). */
void screen_game_scale(uint32_t *num, uint32_t *den);
uint32_t screen_best_mode(void);
uint32_t screen_set_mode(uint32_t mode);
uint32_t screen_mode_now(void);
uint32_t *screen_stage(void);
/* Shows the canvas: switches at vertical blank, then the two buffers change places. */
void screen_present(void);
/* The next picture of the game is on the GPU and not in the canvas (runtime/draw.c); bring puts it there and is called if
 * the pixels are needed after all. NULL: it is in the canvas. */
void screen_on_gpu(void (*bring)(void));
/* Something was drawn over the last game picture (a notice, the results bar): while it lasts, the CPU should draw. */
int screen_covered(void);
/* The framebuffer being shown (shown again after waking from sleep). */
const void *screen_shown(void);
/* Waits for one vertical blank (the picture does not change). */
void screen_wait_frame(void);
/* Overlay (the system menu): first call screen_overlay_begin, which puts the last frame of the game on the UI
 * canvas. After drawing on top of it, screen_show_overlay shows it without swapping, so the front buffer is still
 * the last frame of the game. */
void screen_overlay_begin(void);
void screen_show_overlay(void);
/* Closes the overlay: the canvas goes back to the content of the front buffer (the last frame of the game), and the
 * front buffer is shown again. */
void screen_close_overlay(void);
/* A notice on top of everything (the volume notice): from now on, before each frame is shown, draw is called to draw
 * it on the back buffer (coordinates are the screen's native pixels; nothing is left on the canvas). 0 means none.
 * Only drawn on devices with density 2 where the whole back buffer is rewritten every time (RG34XX). */
void screen_set_osd(void (*draw)(gwr_canvas *c));
/* A layer over the game's picture (the records results bar and achievement badges, apps/records_ui.c): from now on,
 * draw is called before each game frame is shown (coordinates are the screen's native pixels; the clip rectangle is
 * the game's picture, so when scaled the black borders are not touched). 0 means none. Drawn at every density. Before
 * draw reads or changes any rows it must call screen_layer_rows (rows [y0, y1) in physical pixels; the rows of
 * separate calls must not overlap). Only the reported rows hold the game's picture, and only they are shown; nothing
 * is left on the game's canvas. When it returns -1, do not draw in this frame. */
void screen_set_layer(void (*draw)(gwr_canvas *c));
int screen_layer_rows(int32_t y0, int32_t y1);
/* Shows again what was last shown (UI, game or overlay): used when a notice appears, changes or goes away and the UI
 * has not been redrawn. */
void screen_redisplay(void);

#endif
