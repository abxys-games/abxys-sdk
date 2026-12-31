/* Drawing of a frame through a list of commands (gw_list.h, docs/render-auto.md): what the game draws is recorded and
 * drawn when the frame ends, so that it can be split between threads or handed to a GPU. The game notices nothing: the
 * picture is byte-identical, and the draw cost is counted while recording (gwr_canvas.dry).
 * Only on devices with an enlarged screen (HAL_SCALED_SCREEN), only for 4-byte canvases, and only when the platform asks
 * for it (hal_draw_bands). */
#ifndef GWGO_RUNTIME_DRAW_H
#define GWGO_RUNTIME_DRAW_H

#include "hal/hal.h"
#include "gw_list.h"

#if HAL_SCALED_SCREEN

#define DRAW_BANDS_MAX 8u
/* Numbers of the resources: always the same for an asset or a canvas. An HD image has two variants (1x and this
 * device's), everything else uses variant 0. */
#define DRAW_REF_ASSET(h, variant) (((h) - 1u) * 2u + 1u + (variant))

/* Start recording what is drawn on c (which has the screen as its target). The GPU draws it if there is one, gpu is not 0
 * and it keeps up; otherwise it is split into bands, or nothing is recorded with 0 bands. */
void draw_begin(gwr_canvas *c, uint32_t bands, int gpu);
/* Draw what has been recorded. Has to be called before memory that a recorded command reads is freed or reused. */
void draw_flush(void);
/* Draw the rest; c draws directly again. */
void draw_end(void);

/* How the last frame was drawn: 0 directly, 1 to 8 in how many bands, DRAW_GPU (hal_run_times.path). */
#define DRAW_GPU 100u
uint32_t draw_path(void);
/* The microseconds that passing the last frame on to the GPU took outside of this process. */
uint32_t draw_gpu_micros(void);
/* TEMP(gpu-why): the launch is over: leave one line on whether the GPU drew it and why not (hal_gpu_tell). An empty one
 * if tell is 0, or where there is no GPU to draw with. */
void draw_gpu_why(int tell);

/* ---- The newest pixels of the screen and the canvases can be on the GPU ---- */
/* Bring them all here, and expect them to be changed here: call it before drawing directly or copying them. */
void draw_here(void);
/* The memory [p, p + bytes) is freed or handed out again: what the GPU has from there no longer counts. */
void draw_forget(const void *p, uint32_t bytes);
/* Another game: nothing counts any more. */
void draw_reset(void);
/* The game is over: bring everything here and give the memory of the GPU back. */
void draw_stop(void);

/* The list to record into, or NULL while drawing directly. Has to be asked for again after a flush. */
gwr_list *draw_list(void);

/* Enter a resource in the table and return its number; what is entered stays valid until the next flush. */
uint32_t draw_image(uint32_t ref, const gwr_image *img, uint32_t num, uint32_t den); /* 0 if img is NULL */
uint32_t draw_font(uint32_t ref, const gwr_font *f);
uint32_t draw_tfont(uint32_t ref, const gwr_tfont *f);
uint32_t draw_canvas(uint32_t slot, void *pixels, int32_t lw, int32_t lh, uint32_t num, uint32_t den); /* size in logical pixels */

/* The canvas was switched to another target (0: the screen). Call before it is switched. */
void draw_target(uint32_t ref);

/* Record a command, then let the canvas count its cost; one that does not fit into the list even when it is empty is
 * drawn at once. record uses l_ as the list. */
#define DRAW(c, record, draw)                                                                                          \
    do {                                                                                                               \
        gwr_list *l_ = draw_list();                                                                                    \
        if (l_ != NULL && (record) != 0) {                                                                             \
            draw_flush();                                                                                              \
            l_ = draw_list();                                                                                          \
            if ((record) != 0) {                                                                                       \
                draw_flush();                                                                                          \
                draw_here();                                                                                           \
                (c)->dry = 0;                                                                                          \
                draw;                                                                                                  \
                (c)->dry = 1;                                                                                          \
                break;                                                                                                 \
            }                                                                                                          \
        }                                                                                                              \
        draw;                                                                                                          \
    } while (0)

#else

#define draw_begin(c, bands, gpu) ((void)0)
#define draw_flush() ((void)0)
#define draw_end() ((void)0)
#define draw_path() 0u
#define draw_gpu_micros() 0u
#define draw_gpu_why(tell) ((void)0)
#define draw_here() ((void)0)
#define draw_forget(p, bytes) ((void)0)
#define draw_reset() ((void)0)
#define draw_stop() ((void)0)
#define draw_target(ref) ((void)0)
#define DRAW(c, record, draw) draw

#endif
#endif
