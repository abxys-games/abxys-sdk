/* Drawing a list of commands (gw_list.h) with a GPU: the renderer works out where everything goes (gwr_sink in
 * gw_render.h), this turns it into a few simple instructions, and whoever has the GPU carries them out
 * (gwr_gpu_frame is all the two have in common; they can be different processes). See docs/render-auto.md.
 *
 * What stays on the GPU between frames: the screen, the canvases, the images and glyphs drawn so far. This side knows
 * for each canvas and for the screen where the newest pixels are; gwr_gpu_fetch brings them back, and what was drawn by
 * the CPU in the meantime is sent again when it is needed.
 *
 * The GPUs of phones draw a target tile by tile and load and store all of it whenever the target changes. So what is
 * drawn on the screen comes last, in one go: the canvases never need the screen. A small canvas that the screen has been
 * drawn from and that is then drawn on again continues in another texture; with a large one the screen is drawn so far.
 *
 * All pixels and colors are 0xAARRGGBB, that is B, G, R, A in memory. The GPU treats them as R, G, B, A and never has
 * to swap anything except when it shows the picture. Row 0 is the top row everywhere. */
#ifndef GW_GPU_H
#define GW_GPU_H

#include "gw_list.h"

#ifndef GWR_RGB565_ONLY

#define GWR_GPU_SIDE     4096u /* largest width and height of a texture */
#define GWR_GPU_TEXTURES 1024u /* number 0 is the screen */
#define GWR_GPU_UNITS    12u   /* textures that one instruction can draw from */
#define GWR_GPU_CMDS     16384u
#define GWR_GPU_QUADS    16384u
#define GWR_GPU_DATA     (16u * 1024u * 1024u)
#define GWR_GPU_LIGHTS   2048u /* sets of lights */

/* Instructions: the number, then its values, one word each. */
enum {
    GWR_GPU_TEXTURE = 1, /* t, format, w, h: a new texture with this number, instead of the old one */
    GWR_GPU_UPLOAD,      /* t, x, y, w, h, offset: pixels from data, row by row without gaps (offset is a multiple of 4) */
    GWR_GPU_TARGET,      /* t: draw on it from now on (the screen at the start of every part) */
    GWR_GPU_DRAW,        /* first, count, multiply, then GWR_GPU_UNITS texture numbers (0: none) */
    GWR_GPU_BLUR,        /* t, r: like gwr_blur, r in pixels */
    GWR_GPU_READ,        /* t, y, h, offset: copy rows of a color texture to data */
    GWR_GPU_COPY,        /* t: begin to copy a color texture to where the next instruction finds it, without waiting */
    GWR_GPU_COPIED,      /* bytes: what the last COPY copied, to the start of data; waits if it is not done yet */
    GWR_GPU_FREE,        /* t */
    GWR_GPU_RESET,       /* free all textures but the screen (the first one of a new runtime) */
    GWR_GPU_OPS
};
enum { GWR_GPU_COLOR, GWR_GPU_COVERAGE }; /* formats: 4 bytes; 1 byte per pixel */

enum { GWR_QUAD_FILL, GWR_QUAD_SHAPE, GWR_QUAD_NEAREST, GWR_QUAD_SMOOTH, GWR_QUAD_GLYPH };
enum {
    GWR_QUAD_FLIP_X = 1, GWR_QUAD_FLIP_Y = 2, GWR_QUAD_TINT = 4,
    GWR_QUAD_OPAQUE = 8,  /* the texture has no alpha */
    GWR_QUAD_KEYED = 16,  /* pixels with the color key are not drawn */
    GWR_QUAD_ADD = 32,    /* GW_BLEND_ADD */
    GWR_QUAD_LIT = 64,    /* textures: with a normal map and lights */
    GWR_QUAD_MATTE = 128  /* the normal map has no alpha */
};
/* One rectangle on the target. For what the values of a SHAPE mean see gwr_prim. */
typedef struct gwr_gpu_quad {
    float rect[4];           /* x0, y0, x1, y1 */
    float a[4];              /* textures: m00, m01, m10, m11; SHAPE: ax, ay, bx, by */
    float b[4];              /* textures: x, y, ox, oy; SHAPE: cx, cy, r, stroke */
    float c[4];              /* textures: the block sx, sy, sw, sh; SHAPE: gx, gy, gdx, gdy */
    float weight, feather;   /* weight: 0..256 */
    float step;              /* textures: not 0: logical pixels per physical one; the position is that of the center of the
                              * logical pixel, and all the values above are logical */
    float lights;            /* LIT: which set */
    uint32_t color0, color1; /* SHAPE: with the opacity in the top byte; otherwise color0 is the color or the tint.
                              * LIT: color1 is where the same block of the normal map starts, x | y << 16 */
    uint8_t kind, unit, flags, shape;
    uint8_t edge_curve, paint, paint_curve, pad; /* LIT: the unit of the normal map, how many lights, 0, 0 */
} gwr_gpu_quad;

typedef struct gwr_gpu_frame {
    uint32_t width, height;                     /* the screen */
    uint32_t cmd_count, quad_count, data_count, light_count; /* words, quads, bytes, sets in use */
    uint32_t cmds[GWR_GPU_CMDS];
    gwr_gpu_quad quads[GWR_GPU_QUADS];
    int16_t lights[GWR_GPU_LIGHTS][GW_LIGHTS_MAX][12]; /* gwr_lit */
    uint32_t data[GWR_GPU_DATA / 4u];           /* pixels to the GPU, or back from it */
} gwr_gpu_frame;

typedef struct gwr_gpu gwr_gpu;
/* How many bytes the state takes (aligned to 8 bytes); at most GWR_GPU_STATE. */
#define GWR_GPU_STATE (320u * 1024u)
uint32_t gwr_gpu_size(void);
/* run carries out what is in frame so far and returns 0, or -1 if it cannot; frame is then used again from the start.
 * room is how many bytes of textures the GPU may hold. */
void gwr_gpu_init(gwr_gpu *g, gwr_gpu_frame *frame, uint64_t room, int (*run)(void *user), void *user);

/* Play a list from its beginning, with the screen and the drawing state from before it. The last instructions are left in
 * the frame: call gwr_gpu_run, or let the other side fetch them when the frame is over.
 * Returns -1 if the GPU cannot draw it or run has failed; the whole list can then still be drawn by the CPU, after
 * gwr_gpu_fetch and then gwr_gpu_lost. */
int gwr_gpu_play(gwr_gpu *g, const gwr_canvas *screen, const gwr_res *res, uint32_t res_count, uint32_t *stage,
                 uint32_t stage_len, const uint32_t *words, uint32_t used);
/* The screen is about to be shown: make sure the GPU has it, also if nothing was drawn. The same results as above. */
int gwr_gpu_screen(gwr_gpu *g, const gwr_canvas *screen);
int gwr_gpu_run(gwr_gpu *g);
/* A frame begins, and the other side has carried out what was left in the frame. Textures not used for the longest time
 * make room for new ones, but never those of the current frame. */
void gwr_gpu_begin(gwr_gpu *g);
/* Bring the newest pixels of the screen and of all canvases back into their memory. -1 if that failed: they stay as they
 * were when the CPU last had them. */
int gwr_gpu_fetch(gwr_gpu *g);
/* Bring back one canvas that has not been drawn on for a while, if there is one: should the GPU lose everything, what is
 * drawn only once is still there. It takes a few frames, so that nothing has to wait for the GPU. Call it once per frame,
 * before drawing. */
void gwr_gpu_settle(gwr_gpu *g);
/* Read the screen of the GPU without storing it, and count the pixels that are off by more than most in some component
 * from those the CPU has drawn. UINT32_MAX if it could not be read. */
uint32_t gwr_gpu_compare(gwr_gpu *g, uint32_t most);
/* The CPU has drawn on the canvas (or the screen) whose pixels are these; NULL: on any of them. */
void gwr_gpu_touched(gwr_gpu *g, const void *pixels);
/* The memory [from, from + len) is freed or gets other contents: forget the images, glyphs and canvases in it. */
void gwr_gpu_forget(gwr_gpu *g, const void *from, uint64_t len);
/* The GPU has lost everything, or is to forget everything. The pixels are those the CPU last had. */
void gwr_gpu_lost(gwr_gpu *g);

#endif
#endif
