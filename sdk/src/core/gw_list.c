/* Recording and drawing lists of commands (gw_list.h). */
#include "gw_list.h"

#include <stddef.h>
#include <string.h>

#define MAX_PAYLOAD 0xFFFFFFu /* the header has 24 bits for the size */
#define WORDS(bytes) (((bytes) + 3u) / 4u)

/* The payloads. Everything is made of 4-byte fields, except gw_rect and the structures of gw_api.h, which are copied as
 * they are (both sides are always built from the same version). */
typedef struct { gw_rect r; uint32_t a, b, c; } p_rect;     /* fill_rect, rect: color; gradient: from, to, flags */
typedef struct { uint32_t first, count; } p_palette;        /* followed by the colors */
typedef struct { int32_t v[6]; uint32_t color, fill; } p_points; /* line: 4 values, circle: 3, triangle: 6 */
typedef struct { uint32_t ref, frame; int32_t x, y; uint32_t flags; } p_image;
typedef struct { uint32_t w[GW_IMAGE_DRAW_LEAST / 4u]; } p_draw; /* gw_image_draw up to the light: behind it is a pointer */
typedef struct { uint32_t ref, frame; p_draw d; } p_image_ex;
typedef struct { uint32_t ref, normal, frame, lights; p_draw d; } p_image_lit; /* followed by the lights */
typedef struct { uint32_t w, h; p_draw d; } p_pixels; /* followed by the pixels */
typedef struct { uint32_t ref; int32_t x, y; uint32_t color; } p_text; /* followed by the text and its 0 */
typedef struct { uint32_t ref; gw_text_draw d; } p_text_ex; /* the same */
typedef struct { uint32_t ref, w, h; int32_t x, y; } p_tiles; /* followed by the map */
typedef struct { uint32_t ref, w, h; gw_rect dest; int32_t sx, sy; uint32_t flags, lines; } p_layer; /* followed by the map
                                                                                                      * and `lines` offsets */
typedef struct { uint32_t a, b; } p_two; /* blend, origin, blur; clear and target use only a */

/* ---- Recording ---- */

/* Append a command: the fixed part, then two optional blocks, each filled up to whole words with 0. */
static int add(gwr_list *l, uint32_t op, const void *fixed, size_t n, const void *a, uint64_t na, const void *b, uint64_t nb)
{
    uint64_t words = WORDS(n) + WORDS(na) + WORDS(nb);
    if (words > MAX_PAYLOAD || words + 1u > (uint64_t)l->cap - l->used) {
        return -1;
    }
    uint32_t *w = l->words + l->used;
    l->used += (uint32_t)words + 1u;
    *w++ = op | (uint32_t)words << 8;
    const void *const part[3] = {fixed, a, b};
    const uint64_t len[3] = {n, na, nb};
    for (int i = 0; i < 3; i++) {
        if (len[i] != 0) {
            w[WORDS(len[i]) - 1u] = 0;
            memcpy(w, part[i], (size_t)len[i]);
            w += WORDS(len[i]);
        }
    }
    return 0;
}
#define ADD(l, op, p) add(l, op, &(p), sizeof(p), NULL, 0, NULL, 0)

static int two(gwr_list *l, uint32_t op, uint32_t a, uint32_t b)
{
    p_two p = {a, b};
    return ADD(l, op, p);
}
int gwr_list_clear(gwr_list *l, gw_color color) { return two(l, GWR_OP_CLEAR, color, 0); }
int gwr_list_origin(gwr_list *l, int32_t x, int32_t y) { return two(l, GWR_OP_ORIGIN, (uint32_t)x, (uint32_t)y); }
int gwr_list_blend(gwr_list *l, uint32_t mode, uint32_t alpha) { return two(l, GWR_OP_BLEND, mode, alpha); }
int gwr_list_target(gwr_list *l, uint32_t ref) { return two(l, GWR_OP_TARGET, ref, 0); }
int gwr_list_blur(gwr_list *l, uint32_t ref, gw_fixed radius) { return two(l, GWR_OP_BLUR, ref, (uint32_t)radius); }

static int rects(gwr_list *l, uint32_t op, gw_rect r, uint32_t a, uint32_t b, uint32_t c)
{
    p_rect p = {r, a, b, c};
    return ADD(l, op, p);
}
int gwr_list_fill_rect(gwr_list *l, gw_rect r, gw_color color) { return rects(l, GWR_OP_FILL_RECT, r, color, 0, 0); }
int gwr_list_rect(gwr_list *l, gw_rect r, gw_color color) { return rects(l, GWR_OP_RECT, r, color, 0, 0); }
int gwr_list_clip(gwr_list *l, gw_rect r) { return rects(l, GWR_OP_CLIP, r, 0, 0, 0); }
int gwr_list_gradient(gwr_list *l, gw_rect r, gw_color from, gw_color to, uint32_t flags)
{
    return rects(l, GWR_OP_GRADIENT, r, from, to, flags);
}

int gwr_list_palette(gwr_list *l, const gw_color *colors, uint32_t first, uint32_t count)
{
    if (colors == NULL || first >= 256u) {
        return 0;
    }
    p_palette p = {first, count > 256u - first ? 256u - first : count};
    return add(l, GWR_OP_PALETTE, &p, sizeof(p), colors, (uint64_t)p.count * sizeof(gw_color), NULL, 0);
}

int gwr_list_line(gwr_list *l, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color)
{
    p_points p = {{x0, y0, x1, y1, 0, 0}, color, 0};
    return ADD(l, GWR_OP_LINE, p);
}
int gwr_list_circle(gwr_list *l, int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill)
{
    p_points p = {{cx, cy, r, 0, 0, 0}, color, fill};
    return ADD(l, GWR_OP_CIRCLE, p);
}
int gwr_list_triangle(gwr_list *l, const int32_t xy[6], gw_color color)
{
    p_points p = {{xy[0], xy[1], xy[2], xy[3], xy[4], xy[5]}, color, 0};
    return ADD(l, GWR_OP_TRIANGLE, p);
}

/* The structures with a size in front: a game built with a newer SDK can have a longer one, only the known part is kept;
 * with a shorter one the renderer draws nothing but still counts the call, so size stays 0. */
#define KNOWN(T, out, d)                                                                                               \
    do {                                                                                                               \
        memset(&(out), 0, sizeof(out));                                                                                \
        if ((d) != NULL && (d)->size >= sizeof(T)) {                                                                   \
            memcpy(&(out), (d), sizeof(T));                                                                            \
            (out).size = sizeof(T);                                                                                    \
        }                                                                                                              \
    } while (0)

/* The same for gw_image_draw, without the light. */
_Static_assert(offsetof(gw_image_draw, size) == 0 && GW_IMAGE_DRAW_LEAST % 4u == 0, "size is word 0 of p_draw");
static p_draw pack(const gw_image_draw *d)
{
    p_draw p;
    memset(&p, 0, sizeof(p));
    if (d != NULL && d->size >= sizeof(p)) {
        memcpy(&p, d, sizeof(p));
        p.w[0] = sizeof(p);
    }
    return p;
}
static gw_image_draw unpack(const p_draw *p)
{
    gw_image_draw d;
    memset(&d, 0, sizeof(d));
    memcpy(&d, p, sizeof(*p));
    d.size = d.size >= sizeof(*p) ? sizeof(*p) : 0u;
    return d;
}

int gwr_list_image(gwr_list *l, uint32_t ref, uint32_t frame, int32_t x, int32_t y, uint32_t flags)
{
    p_image p = {ref, frame, x, y, flags};
    return ADD(l, GWR_OP_IMAGE, p);
}
int gwr_list_image_ex(gwr_list *l, uint32_t ref, uint32_t frame, const gw_image_draw *d)
{
    p_image_ex p = {ref, frame, pack(d)};
    return ADD(l, GWR_OP_IMAGE_EX, p);
}
int gwr_list_image_lit(gwr_list *l, uint32_t ref, uint32_t normal, uint32_t frame, const gw_image_draw *d)
{
    p_image_lit p = {ref, normal, frame, d->light_count < GW_LIGHTS_MAX ? d->light_count : GW_LIGHTS_MAX, pack(d)};
    return add(l, GWR_OP_IMAGE_LIT, &p, sizeof(p), d->lights, p.lights * sizeof(gw_light), NULL, 0);
}
int gwr_list_pixels(gwr_list *l, const gw_color *pixels, uint32_t width, uint32_t height, const gw_image_draw *d)
{
    p_pixels p = {width, height, pack(d)};
    if (pixels == NULL || width == 0 || height == 0 || width > 65535u || height > 65535u) {
        p.w = p.h = 0;
    }
    return add(l, GWR_OP_PIXELS, &p, sizeof(p), pixels, (uint64_t)p.w * p.h * sizeof(gw_color), NULL, 0);
}

int gwr_list_text(gwr_list *l, uint32_t ref, int32_t x, int32_t y, const char *text, gw_color color)
{
    p_text p = {ref, x, y, color};
    return add(l, GWR_OP_TEXT, &p, sizeof(p), text, text != NULL ? strlen(text) + 1u : 0u, NULL, 0);
}
int gwr_list_text_ex(gwr_list *l, uint32_t ref, const char *text, const gw_text_draw *d)
{
    p_text_ex p = {.ref = ref};
    KNOWN(gw_text_draw, p.d, d);
    return add(l, GWR_OP_TEXT_EX, &p, sizeof(p), text, text != NULL ? strlen(text) + 1u : 0u, NULL, 0);
}

int gwr_list_tiles(gwr_list *l, uint32_t ref, const uint8_t *map, uint32_t map_w, uint32_t map_h, int32_t x, int32_t y)
{
    p_tiles p = {ref, map_w, map_h, x, y};
    return add(l, GWR_OP_TILES, &p, sizeof(p), map, map != NULL ? (uint64_t)map_w * map_h : 0u, NULL, 0);
}
/* The rows that a tile layer is drawn on, one offset of line_scroll each. */
static uint32_t layer_rows(gw_rect dest, uint32_t target)
{
    return dest.w == 0 || dest.h == 0 ? target : dest.w < 0 || dest.h < 0 ? 0u : (uint32_t)dest.h;
}

int gwr_list_tile_layer(gwr_list *l, uint32_t ref, const gw_tile_layer *t, uint32_t rows)
{
    p_layer p = {.ref = ref};
    if (t == NULL || t->size < sizeof(gw_tile_layer) || t->map == NULL) {
        return ADD(l, GWR_OP_TILE_LAYER, p); /* no map: only the call is counted */
    }
    p = (p_layer){ref, t->map_w, t->map_h, t->dest, t->scroll_x, t->scroll_y, t->flags, 0};
    if (t->line_scroll != NULL) {
        p.lines = layer_rows(t->dest, rows);
    }
    return add(l, GWR_OP_TILE_LAYER, &p, sizeof(p), t->map, (uint64_t)t->map_w * t->map_h * 2u, t->line_scroll,
               (uint64_t)p.lines * 2u);
}

int gwr_list_shape(gwr_list *l, const gw_shape *s)
{
    gw_shape p;
    KNOWN(gw_shape, p, s);
    return ADD(l, GWR_OP_SHAPE, p);
}

/* ---- Drawing ---- */

/* The fixed part of each payload; the ones marked 1 have more data behind it. */
static const struct {
    uint8_t words, more;
} sizes[GWR_OP_COUNT] = {
    [GWR_OP_CLEAR] = {WORDS(sizeof(p_two)), 0},          [GWR_OP_FILL_RECT] = {WORDS(sizeof(p_rect)), 0},
    [GWR_OP_CLIP] = {WORDS(sizeof(p_rect)), 0},          [GWR_OP_PALETTE] = {WORDS(sizeof(p_palette)), 1},
    [GWR_OP_ORIGIN] = {WORDS(sizeof(p_two)), 0},         [GWR_OP_BLEND] = {WORDS(sizeof(p_two)), 0},
    [GWR_OP_LINE] = {WORDS(sizeof(p_points)), 0},        [GWR_OP_RECT] = {WORDS(sizeof(p_rect)), 0},
    [GWR_OP_CIRCLE] = {WORDS(sizeof(p_points)), 0},      [GWR_OP_TRIANGLE] = {WORDS(sizeof(p_points)), 0},
    [GWR_OP_IMAGE] = {WORDS(sizeof(p_image)), 0},        [GWR_OP_IMAGE_EX] = {WORDS(sizeof(p_image_ex)), 0},
    [GWR_OP_IMAGE_LIT] = {WORDS(sizeof(p_image_lit)), 1},
    [GWR_OP_PIXELS] = {WORDS(sizeof(p_pixels)), 1},      [GWR_OP_TEXT] = {WORDS(sizeof(p_text)), 1},
    [GWR_OP_TEXT_EX] = {WORDS(sizeof(p_text_ex)), 1},    [GWR_OP_TILES] = {WORDS(sizeof(p_tiles)), 1},
    [GWR_OP_TILE_LAYER] = {WORDS(sizeof(p_layer)), 1},   [GWR_OP_GRADIENT] = {WORDS(sizeof(p_rect)), 0},
    [GWR_OP_SHAPE] = {WORDS(sizeof(gw_shape)), 0},       [GWR_OP_TARGET] = {WORDS(sizeof(p_two)), 0},
    [GWR_OP_BLUR] = {WORDS(sizeof(p_two)), 0},
};

/* The words of the command at `at`, header included; 0 if it is not valid. */
static uint32_t command(const uint32_t *words, uint32_t end, uint32_t at)
{
    uint32_t op = words[at] & 0xFFu, n = words[at] >> 8;
    if (op == GWR_OP_END || op >= GWR_OP_COUNT || n > end - at - 1u || n < sizes[op].words || (n > sizes[op].words && !sizes[op].more)) {
        return 0;
    }
    return n + 1u;
}

uint32_t gwr_list_pass(const uint32_t *words, uint32_t used, uint32_t from)
{
    uint32_t at = from;
    while (at < used) {
        uint32_t op = words[at] & 0xFFu, n = command(words, used, at);
        if (n == 0) {
            return 0;
        }
        if (at != from && (op == GWR_OP_TARGET || op == GWR_OP_BLUR)) {
            return at;
        }
        at += n;
        if (op == GWR_OP_BLUR) {
            return at; /* a blur is a pass of its own */
        }
    }
    return at;
}

/* Set the clip rectangle of the canvas: that of the game, cut to the band. */
static void clip(gwr_player *p)
{
    gwr_canvas *c = &p->canvas;
    gwr_set_clip(c, p->clip);
    int32_t y0 = (int32_t)((int64_t)c->lh * p->band / p->bands), y1 = (int32_t)((int64_t)c->lh * (p->band + 1u) / p->bands);
    y0 = y0 > c->lclip_y0 ? y0 : c->lclip_y0;
    y1 = y1 < c->lclip_y1 ? y1 : c->lclip_y1;
    if (y1 <= y0) { /* nothing of it in this band */
        gwr_set_clip(c, (gw_rect){0, 0, 0, 0});
        return;
    }
    gwr_set_clip(c, (gw_rect){(int16_t)c->lclip_x0, (int16_t)y0, (uint16_t)(c->lclip_x1 - c->lclip_x0), (uint16_t)(y1 - y0)});
}

void gwr_player_init(gwr_player *p, const gwr_canvas *screen, const gwr_res *res, uint32_t res_count, uint32_t *stage,
                     uint32_t stage_len, uint32_t band, uint32_t bands)
{
    memset(p, 0, sizeof(*p));
    p->res = res;
    p->res_count = res_count;
    p->stage = stage;
    p->stage_len = stage_len;
    p->band = band;
    p->bands = bands;
    p->screen = *screen;
    p->screen.dry = 0;
    if (p->screen.scale > 1u || p->screen.sink != NULL) {
        p->screen.stage = stage;
    }
    p->canvas = p->screen;
    p->canvas.cost = 0;
    p->clip = (gw_rect){(int16_t)screen->lclip_x0, (int16_t)screen->lclip_y0, (uint16_t)(screen->lclip_x1 - screen->lclip_x0),
                        (uint16_t)(screen->lclip_y1 - screen->lclip_y0)};
    clip(p);
}

static const gwr_res *resource(const gwr_player *p, uint32_t ref, uint32_t kinds)
{
    return ref != 0 && ref < p->res_count && (kinds >> p->res[ref].kind & 1u) != 0 ? &p->res[ref] : NULL;
}
#define KIND(k) (1u << (k))

static int set_target(gwr_player *p, uint32_t ref)
{
    gwr_canvas *c = &p->canvas;
    if (ref == 0) {
        c->pixels = p->screen.pixels;
        c->width = p->screen.width;
        c->height = p->screen.height;
        gwr_set_scale(c, p->screen.snum, p->screen.sden, p->screen.lw, p->screen.lh, p->stage);
    } else {
        const gwr_res *r = resource(p, ref, KIND(GWR_RES_CANVAS));
        if (r == NULL || ((r->snum > r->sden || c->sink != NULL) && (uint64_t)r->lw * (uint64_t)r->lh > p->stage_len)) {
            return -1;
        }
        c->pixels = (void *)(uintptr_t)r->img.pixels;
        c->width = r->img.width;
        c->height = r->img.height;
        gwr_set_scale(c, r->snum, r->sden, r->lw, r->lh, r->snum > r->sden ? p->stage : NULL);
    }
    if (c->sink != NULL) {
        c->stage = p->stage; /* a sink needs it at every scale */
    }
    p->target = ref;
    p->clip = (gw_rect){0, 0, (uint16_t)c->lw, (uint16_t)c->lh};
    return 0;
}

/* The text behind the fixed part: it has to end with a 0 inside the payload. *text is NULL if there is none. */
static int text_of(const uint32_t *w, uint32_t fixed, uint32_t n, const char **text)
{
    const char *s = (const char *)(w + fixed);
    size_t len = (size_t)(n - fixed) * 4u;
    *text = len != 0 ? s : NULL;
    return len == 0 || memchr(s, 0, len) != NULL ? 0 : -1;
}

#define GET(T, name) T name; memcpy(&name, w, sizeof(name))

static int draw(gwr_player *p, uint32_t op, const uint32_t *w, uint32_t n)
{
    gwr_canvas *c = &p->canvas;
    const uint32_t fixed = sizes[op].words;
    switch (op) {
    case GWR_OP_CLEAR: {
        /* clear ignores the clip rectangle, so the band fills its own rows of the target */
        int64_t y0 = gwr_px(c, (int64_t)c->lh * p->band / p->bands), y1 = gwr_px(c, (int64_t)c->lh * (p->band + 1u) / p->bands);
        gwr_canvas part = *c;
        part.pixels = (uint32_t *)c->pixels + y0 * c->width;
        part.height = (int32_t)(y1 - y0);
        gwr_clear(&part, w[0]);
        return 0;
    }
    case GWR_OP_FILL_RECT: {
        GET(p_rect, v);
        gwr_fill_rect(c, v.r, v.a);
        return 0;
    }
    case GWR_OP_RECT: {
        GET(p_rect, v);
        gwr_draw_rect(c, v.r, v.a);
        return 0;
    }
    case GWR_OP_GRADIENT: {
        GET(p_rect, v);
        gwr_fill_gradient(c, v.r, v.a, v.b, v.c);
        return 0;
    }
    case GWR_OP_CLIP: {
        GET(p_rect, v);
        p->clip = v.r;
        clip(p);
        return 0;
    }
    case GWR_OP_PALETTE: {
        GET(p_palette, v);
        if (v.first >= 256u || v.count > 256u - v.first || n != fixed + v.count) {
            return -1;
        }
        gwr_set_palette(c, w + fixed, v.first, v.count);
        return 0;
    }
    case GWR_OP_ORIGIN: gwr_set_origin(c, (int32_t)w[0], (int32_t)w[1]); return 0;
    case GWR_OP_BLEND: gwr_set_blend(c, w[0], w[1]); return 0;
    case GWR_OP_LINE: {
        GET(p_points, v);
        gwr_draw_line(c, v.v[0], v.v[1], v.v[2], v.v[3], v.color);
        return 0;
    }
    case GWR_OP_CIRCLE: {
        GET(p_points, v);
        gwr_draw_circle(c, v.v[0], v.v[1], v.v[2], v.color, v.fill);
        return 0;
    }
    case GWR_OP_TRIANGLE: {
        GET(p_points, v);
        gwr_fill_triangle(c, v.v[0], v.v[1], v.v[2], v.v[3], v.v[4], v.v[5], v.color);
        return 0;
    }
    case GWR_OP_IMAGE: {
        GET(p_image, v);
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_IMAGE));
        if (r == NULL && v.ref != 0) {
            return -1;
        }
        gwr_draw_image(c, r != NULL ? &r->img : NULL, v.frame, v.x, v.y, v.flags);
        return 0;
    }
    case GWR_OP_IMAGE_EX: {
        GET(p_image_ex, v);
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_IMAGE) | KIND(GWR_RES_CANVAS));
        if ((r == NULL && v.ref != 0) || (v.ref != 0 && v.ref == p->target)) {
            return -1; /* a canvas is never drawn onto itself: other bands are writing to it */
        }
        gw_image_draw d = unpack(&v.d);
        gwr_draw_image_scaled(c, r != NULL ? &r->img : NULL, r != NULL ? r->snum : 1u, r != NULL ? r->sden : 1u, v.frame, &d);
        return 0;
    }
    case GWR_OP_IMAGE_LIT: {
        GET(p_image_lit, v);
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_IMAGE) | KIND(GWR_RES_CANVAS));
        const gwr_res *normal = resource(p, v.normal, KIND(GWR_RES_IMAGE) | KIND(GWR_RES_CANVAS));
        if (r == NULL || normal == NULL || v.ref == p->target || v.normal == p->target || v.lights > GW_LIGHTS_MAX ||
            n != fixed + v.lights * WORDS(sizeof(gw_light))) {
            return -1;
        }
        gw_image_draw d = unpack(&v.d);
        d.lights = (const gw_light *)(const void *)(w + fixed);
        d.light_count = v.lights;
        gwr_draw_image_lit(c, &r->img, &normal->img, r->snum, r->sden, v.frame, &d);
        return 0;
    }
    case GWR_OP_PIXELS: {
        GET(p_pixels, v);
        if (v.w > 65535u || v.h > 65535u || (uint64_t)v.w * v.h != n - fixed) {
            return -1;
        }
        gwr_image img;
        gwr_image_pixels(&img, v.w != 0 ? w + fixed : NULL, v.w, v.h, 4u);
        gw_image_draw d = unpack(&v.d);
        gwr_draw_image_ex(c, &img, 0, &d);
        return 0;
    }
    case GWR_OP_TEXT: {
        GET(p_text, v);
        const char *t;
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_FONT) | KIND(GWR_RES_IMAGE));
        if (text_of(w, fixed, n, &t) != 0 || (r == NULL && v.ref != 0 && v.ref != GWR_REF_LARGE)) {
            return -1;
        }
        if (v.ref == GWR_REF_LARGE) {
            gwr_draw_text_large(c, v.x, v.y, t, v.color);
        } else if (r != NULL && r->kind == GWR_RES_FONT) {
            gwr_draw_text_font(c, &r->u.font, v.x, v.y, t, v.color);
        } else {
            gwr_draw_text_image(c, r != NULL ? &r->img : NULL, v.x, v.y, t, v.color);
        }
        return 0;
    }
    case GWR_OP_TEXT_EX: {
        GET(p_text_ex, v);
        const char *t;
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_TFONT));
        if (r == NULL || text_of(w, fixed, n, &t) != 0) {
            return -1;
        }
        gwr_draw_text_tfont(c, &r->u.tfont, t, &v.d);
        return 0;
    }
    case GWR_OP_TILES: {
        GET(p_tiles, v);
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_IMAGE));
        uint64_t bytes = (uint64_t)v.w * v.h;
        if ((r == NULL && v.ref != 0) || (n != fixed && WORDS(bytes) != n - fixed)) {
            return -1;
        }
        gwr_draw_tiles(c, r != NULL ? &r->img : NULL, n != fixed ? (const uint8_t *)(w + fixed) : NULL, v.w, v.h, v.x, v.y);
        return 0;
    }
    case GWR_OP_TILE_LAYER: {
        GET(p_layer, v);
        const gwr_res *r = resource(p, v.ref, KIND(GWR_RES_IMAGE));
        uint64_t map = WORDS((uint64_t)v.w * v.h * 2u), lines = WORDS((uint64_t)v.lines * 2u);
        if ((r == NULL && v.ref != 0) || v.w > 65535u || v.h > 65535u || map + lines != n - fixed ||
            (v.lines != 0 && v.lines != layer_rows(v.dest, (uint32_t)c->lh))) {
            return -1;
        }
        gw_tile_layer t;
        memset(&t, 0, sizeof(t));
        t.size = sizeof(t);
        t.map = map != 0 ? (const uint16_t *)(const void *)(w + fixed) : NULL;
        t.map_w = (uint16_t)v.w;
        t.map_h = (uint16_t)v.h;
        t.dest = v.dest;
        t.scroll_x = v.sx;
        t.scroll_y = v.sy;
        t.line_scroll = v.lines != 0 ? (const int16_t *)(const void *)(w + fixed + map) : NULL;
        t.flags = v.flags;
        gwr_draw_tile_layer(c, r != NULL ? &r->img : NULL, &t);
        return 0;
    }
    case GWR_OP_SHAPE: {
        GET(gw_shape, v);
        gwr_fill_shape(c, &v);
        return 0;
    }
    case GWR_OP_TARGET:
        if (set_target(p, w[0]) != 0) {
            return -1;
        }
        clip(p);
        return 0;
    case GWR_OP_BLUR: {
        const gwr_res *r = resource(p, w[0], KIND(GWR_RES_CANVAS));
        if (r == NULL) {
            return -1;
        }
        if (p->band == 0) { /* each pixel depends on rows of other bands: one thread does all of it */
            gwr_blur(c, (void *)(uintptr_t)r->img.pixels, r->img.width, r->img.height, 4u, r->snum, r->sden, (gw_fixed)w[1]);
        }
        return 0;
    }
    default: return -1;
    }
}

int gwr_list_play(gwr_player *p, const uint32_t *words, uint32_t from, uint32_t to)
{
    while (from < to) {
        uint32_t n = command(words, to, from);
        if (n == 0 || draw(p, words[from] & 0xFFu, words + from + 1u, n - 1u) != 0) {
            return -1;
        }
        from += n;
    }
    return 0;
}
