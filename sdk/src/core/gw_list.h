/* A recorded list of drawing commands (docs/render-auto.md): the gfx operations of one frame are
 * written down first and drawn later, by several threads or by another process with a GPU.
 *
 * The list is an array of 32-bit words. Each command is one header word, op | words << 8 (words counts the payload),
 * followed by its payload. There are no pointers in it: images, fonts and canvases are numbers in a table of resources
 * (gwr_res) that the side that draws has, and text, maps and blocks of pixels are copied into the payload. So the same
 * bytes can be drawn in this process and in another one, and every command can be checked before it is drawn: the side
 * that draws treats the list as untrusted data (the caller has to make sure that nobody changes it meanwhile).
 *
 * Only for the modern profile (4-byte canvases); not in the firmware of the G&W. */
#ifndef GW_LIST_H
#define GW_LIST_H

#include "gw_render.h"

enum {
    GWR_OP_END = 0, /* not a command: a word 0 is invalid */
    GWR_OP_CLEAR,
    GWR_OP_FILL_RECT,
    GWR_OP_CLIP,
    GWR_OP_PALETTE,
    GWR_OP_ORIGIN,
    GWR_OP_BLEND,
    GWR_OP_LINE,
    GWR_OP_RECT,
    GWR_OP_CIRCLE,
    GWR_OP_TRIANGLE,
    GWR_OP_IMAGE,
    GWR_OP_IMAGE_EX,
    GWR_OP_IMAGE_LIT,
    GWR_OP_PIXELS,
    GWR_OP_TEXT,
    GWR_OP_TEXT_EX,
    GWR_OP_TILES,
    GWR_OP_TILE_LAYER,
    GWR_OP_GRADIENT,
    GWR_OP_SHAPE,
    GWR_OP_TARGET,
    GWR_OP_BLUR,
    GWR_OP_COUNT
};

/* Numbers in the table of resources; 0 is none (the screen as a target, the system font for text). */
#define GWR_REF_LARGE 0xFFFFFFFFu /* text: the large system font */

typedef struct gwr_list {
    uint32_t *words;
    uint32_t cap, used; /* in words */
} gwr_list;

/* Each function appends one command, with the parameters of the function gwr_* it stands for. They return 0, or -1 when
 * the command does not fit: nothing has been appended then, and the caller draws what is in the list, empties it (used =
 * 0) and tries again; a command that does not fit into an empty list has to be drawn directly. */
int gwr_list_clear(gwr_list *l, gw_color color);
int gwr_list_fill_rect(gwr_list *l, gw_rect r, gw_color color);
int gwr_list_clip(gwr_list *l, gw_rect r);
int gwr_list_palette(gwr_list *l, const gw_color *colors, uint32_t first, uint32_t count);
int gwr_list_origin(gwr_list *l, int32_t x, int32_t y);
int gwr_list_blend(gwr_list *l, uint32_t mode, uint32_t alpha);
int gwr_list_line(gwr_list *l, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color);
int gwr_list_rect(gwr_list *l, gw_rect r, gw_color color);
int gwr_list_circle(gwr_list *l, int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill);
int gwr_list_triangle(gwr_list *l, const int32_t xy[6], gw_color color);
int gwr_list_image(gwr_list *l, uint32_t ref, uint32_t frame, int32_t x, int32_t y, uint32_t flags);
int gwr_list_image_ex(gwr_list *l, uint32_t ref, uint32_t frame, const gw_image_draw *d);
/* An image or a canvas with its normal map (gwr_draw_image_lit); d has to be long enough to have the lights, which are
 * copied. */
int gwr_list_image_lit(gwr_list *l, uint32_t ref, uint32_t normal, uint32_t frame, const gw_image_draw *d);
int gwr_list_pixels(gwr_list *l, const gw_color *pixels, uint32_t width, uint32_t height, const gw_image_draw *d);
int gwr_list_text(gwr_list *l, uint32_t ref, int32_t x, int32_t y, const char *text, gw_color color);
int gwr_list_text_ex(gwr_list *l, uint32_t ref, const char *text, const gw_text_draw *d);
int gwr_list_tiles(gwr_list *l, uint32_t ref, const uint8_t *map, uint32_t map_w, uint32_t map_h, int32_t x, int32_t y);
/* rows: the logical height of the target, for a layer that covers all of it */
int gwr_list_tile_layer(gwr_list *l, uint32_t ref, const gw_tile_layer *layer, uint32_t rows);
int gwr_list_gradient(gwr_list *l, gw_rect r, gw_color from, gw_color to, uint32_t flags);
int gwr_list_shape(gwr_list *l, const gw_shape *s);
int gwr_list_target(gwr_list *l, uint32_t ref);
int gwr_list_blur(gwr_list *l, uint32_t ref, gw_fixed radius);

/* ---- Drawing a list ---- */

enum { GWR_RES_NONE = 0, GWR_RES_IMAGE, GWR_RES_FONT, GWR_RES_TFONT, GWR_RES_CANVAS };

typedef struct gwr_res {
    uint8_t kind;        /* GWR_RES_* */
    uint16_t snum, sden; /* images and canvases: their own scale */
    int32_t lw, lh;      /* canvases: logical size */
    gwr_image img;       /* images and canvases (for a canvas the pixels can be written) */
    union {
        gwr_font font;
        gwr_tfont tfont;
    } u;
} gwr_res;

/* One thread that draws: it owns the rows [lh * band / bands, lh * (band + 1) / bands) of every target. Bands are cut at
 * logical rows, where the clip rectangle can lie too: a band is nothing but a smaller clip rectangle, so all bands
 * together give the same bytes as drawing the list once with one band. */
typedef struct gwr_player {
    gwr_canvas canvas; /* starts as a copy of the canvas of the screen, with its drawing state */
    gwr_canvas screen; /* the screen, to go back to it */
    gw_rect clip;      /* the clip rectangle of the game, in logical pixels, not cut to the band */
    uint32_t target;   /* the resource drawn into; 0 is the screen */
    uint32_t band, bands;
    uint32_t *stage;   /* scratch area of this thread: as many words as the logical pixels of the largest target with a
                        * scale above 1, all GWR_STAGE_EMPTY */
    uint32_t stage_len;
    const gwr_res *res; /* res[0] is not used */
    uint32_t res_count;
} gwr_player;

/* Start drawing with the state that screen has (clip rectangle, origin, blend mode, palette). */
void gwr_player_init(gwr_player *p, const gwr_canvas *screen, const gwr_res *res, uint32_t res_count, uint32_t *stage,
                     uint32_t stage_len, uint32_t band, uint32_t bands);

/* A list is drawn in passes: a pass draws into one target and reads only others, so its bands do not depend on each
 * other; all bands have to finish a pass before the next one starts. Returns the end of the pass that starts at word
 * `from`, or 0 if a command is not valid (unknown op, or its payload has the wrong size). */
uint32_t gwr_list_pass(const uint32_t *words, uint32_t used, uint32_t from);

/* Draw the pass [from, to) in the band of p. Returns 0, or -1 at the first command that is not valid (what comes before
 * it has been drawn): a resource that does not exist or is of another kind, a size that does not match the payload. */
int gwr_list_play(gwr_player *p, const uint32_t *words, uint32_t from, uint32_t to);

#endif
