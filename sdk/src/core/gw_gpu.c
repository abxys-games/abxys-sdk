/* Turning a list of commands into instructions for a GPU (gw_gpu.h). */
#include "gw_gpu.h"

#ifndef GWR_RGB565_ONLY

#include <stddef.h>
#include <string.h>

#define ATLAS 1024u       /* side of the textures that hold many glyphs or blocks */
#define GLYPH_PAGES 3u
#define BLOCK_PAGES 3u    /* one for each frame in turn: the GPU is at most two behind, and a driver copies all of a texture that is still
                           * drawn from before it changes a part */
#define GLYPHS 8192u      /* a power of 2 */
#define HEADS 1024u       /* a power of 2 */
#define SHEET_MAX (4u * 1024u * 1024u) /* bytes: up to this, all frames of an image share one texture */
#define SETTLED 120u    /* frames without drawing on a canvas until it is brought back */
#define COPYING 4u      /* frames until a copy is taken: the GPU is at most two behind, or it is not used */
#define SCREEN_CMDS 8192u
#define SPARE_MAX (256u * 256u) /* pixels: larger canvases are not worth another texture */
#define SPARES 48u      /* so many in one go */
#define NONE 0xFFFFFFFFu
#define NO_UNIT GWR_GPU_UNITS

enum { UNUSED, SCREEN, CANVAS, IMAGE, PAGE, SPARE /* was a canvas; for the next one of its size */ };
enum { SAME, CPU_NEWER, GPU_NEWER }; /* where the newest pixels of the screen or a canvas are */
typedef struct {
    const uint8_t *key; /* the pixels */
    uint32_t extra;     /* image: tells apart palettes and frames */
    uint32_t next;      /* in the list of its head */
    uint32_t used, drawn; /* the frame it was last used in, and a canvas was last drawn on */
    uint32_t shown;     /* == go: the screen draws from it, in what is kept back */
    uint32_t bytes;
    uint16_t w, h;
    uint16_t cols;      /* image: frames next to each other */
    uint8_t kind, where;
    uint32_t len;       /* image, canvas: bytes from key on that it was made from */
} texture;
typedef struct {
    const uint8_t *bits; /* NULL: free */
    uint32_t len;
    uint16_t x, y;
    uint8_t page, r, k;
} glyph;
typedef struct {
    uint32_t t[GLYPH_PAGES > BLOCK_PAGES ? GLYPH_PAGES : BLOCK_PAGES]; /* textures, 0: not made yet */
    uint32_t pages, page, x, y, row;
} atlas;

struct gwr_gpu {
    gwr_sink sink; /* has to be first */
    gwr_gpu_frame *f;
    int (*run)(void *user);
    void *user;
    uint64_t room, held;
    uint32_t frame;
    int failed;
    texture tex[GWR_GPU_TEXTURES];
    uint32_t heads[HEADS];
    glyph glyphs[GLYPHS];
    uint32_t glyph_count;
    atlas glyph_atlas, block_atlas;
    const uint32_t *words, *words_end; /* the list that is playing: pixels in it are only valid now */
    /* the open draw instruction */
    uint32_t first, count, multiply, units[GWR_GPU_UNITS], unit_count;
    uint32_t target;
    /* What is drawn on the screen is kept back until everything else is done. at: the target of the other instructions. */
    uint32_t at, go, spares, screen_count, screen_cmds[SCREEN_CMDS];
    uint32_t copying, copy_frame; /* 0, or the canvas that is on its way back, and since when */
};

uint32_t gwr_gpu_size(void) { return (uint32_t)((sizeof(gwr_gpu) + 7u) & ~7u); }

/* ---- Instructions ---- */

static void close_draw(gwr_gpu *g)
{
    gwr_gpu_frame *f = g->f;
    if (g->count != 0) { /* there is always room for this one: see need */
        uint32_t *n = g->target == 0 ? &g->screen_count : &f->cmd_count;
        uint32_t *w = (g->target == 0 ? g->screen_cmds : f->cmds) + *n;
        if (g->target != 0 && g->target != g->at) {
            *w++ = GWR_GPU_TARGET;
            *w++ = g->at = g->target;
            *n += 2u;
        }
        w[0] = GWR_GPU_DRAW;
        w[1] = g->first;
        w[2] = g->count;
        w[3] = g->multiply;
        for (uint32_t i = 0; i < GWR_GPU_UNITS; i++) {
            w[4u + i] = i < g->unit_count ? g->units[i] : 0u;
        }
        *n += 4u + GWR_GPU_UNITS;
    }
    g->first = f->quad_count;
    g->count = 0;
    g->unit_count = 0;
}

/* Now the screen: what comes after this may change what it draws from. */
static void draw_screen(gwr_gpu *g)
{
    gwr_gpu_frame *f = g->f;
    close_draw(g);
    if (g->screen_count != 0) {
        if (g->at != 0) {
            f->cmds[f->cmd_count++] = GWR_GPU_TARGET;
            f->cmds[f->cmd_count++] = g->at = 0;
        }
        memcpy(f->cmds + f->cmd_count, g->screen_cmds, (size_t)g->screen_count * 4u);
        f->cmd_count += g->screen_count;
        g->screen_count = 0;
    }
    g->go++;
    g->spares = 0;
}

static void changes(gwr_gpu *g, uint32_t t)
{
    if (t == 0 || g->tex[t].shown == g->go) {
        draw_screen(g);
    }
}

static void restart(gwr_gpu *g)
{
    g->f->cmd_count = g->f->quad_count = g->f->data_count = g->f->light_count = 0;
    g->first = g->count = g->unit_count = 0;
    g->at = g->screen_count = g->spares = 0;
    g->go++;
}

static int run_part(gwr_gpu *g)
{
    draw_screen(g);
    if (g->f->cmd_count != 0 && !g->failed && g->run(g->user) != 0) {
        g->failed = 1;
    }
    restart(g);
    return g->failed ? -1 : 0;
}

/* Make room for that much more, next to the draw instruction that is still open; by running what there is so far if it
 * has to be. */
static void need(gwr_gpu *g, uint32_t cmds, uint32_t quads, uint32_t bytes)
{
    const gwr_gpu_frame *f = g->f;
    if (g->screen_count + 2u * (4u + GWR_GPU_UNITS) > SCREEN_CMDS ||
        f->cmd_count + g->screen_count + cmds + 2u * (8u + GWR_GPU_UNITS) > GWR_GPU_CMDS || f->quad_count + quads > GWR_GPU_QUADS ||
        bytes > GWR_GPU_DATA - f->data_count) {
        (void)run_part(g);
    }
}

static void cmd(gwr_gpu *g, uint32_t n, const uint32_t *w)
{
    need(g, n, 0, 0);
    memcpy(g->f->cmds + g->f->cmd_count, w, (size_t)n * 4u);
    g->f->cmd_count += n;
}
#define CMD(g, ...) do { const uint32_t w_[] = {__VA_ARGS__}; cmd(g, (uint32_t)(sizeof(w_) / 4u), w_); } while (0)

/* ---- Textures ---- */

static uint32_t head_of(const void *key) { return (uint32_t)(((uintptr_t)key >> 4) * 0x9E3779B1u >> 16) & (HEADS - 1u); }

static uint32_t find(gwr_gpu *g, const void *key, uint32_t extra)
{
    for (uint32_t t = g->heads[head_of(key)]; t != NONE; t = g->tex[t].next) {
        if (g->tex[t].key == key && g->tex[t].extra == extra) {
            g->tex[t].used = g->frame;
            return t;
        }
    }
    return NONE;
}

static void unlink_texture(gwr_gpu *g, uint32_t t)
{
    if (g->tex[t].kind == SCREEN || g->tex[t].kind == PAGE || g->tex[t].kind == SPARE) {
        return;
    }
    uint32_t *at = &g->heads[head_of(g->tex[t].key)];
    while (*at != t && *at != NONE) {
        at = &g->tex[*at].next;
    }
    if (*at == t) {
        *at = g->tex[t].next;
    }
}

static void link_texture(gwr_gpu *g, uint32_t t)
{
    uint32_t *head = &g->heads[head_of(g->tex[t].key)];
    g->tex[t].next = *head;
    *head = t;
}

static void drop(gwr_gpu *g, uint32_t t)
{
    for (uint32_t i = 0; i < g->unit_count; i++) {
        if (g->units[i] == t) {
            close_draw(g);
            break;
        }
    }
    if (g->target == t) {
        close_draw(g);
        g->target = 0;
    }
    changes(g, t);
    if (g->at == t) {
        CMD(g, GWR_GPU_TARGET, 0);
        g->at = 0;
    }
    if (g->copying == t) {
        g->copying = 0;
    }
    CMD(g, GWR_GPU_FREE, t);
    unlink_texture(g, t);
    g->held -= g->tex[t].bytes;
    memset(&g->tex[t], 0, sizeof(g->tex[t]));
}

/* The image or spare texture not used for the longest time; NONE if all have been used in this frame. */
static uint32_t oldest(const gwr_gpu *g)
{
    uint32_t best = NONE, age = 0;
    for (uint32_t t = 1; t < GWR_GPU_TEXTURES; t++) {
        if ((g->tex[t].kind == IMAGE || g->tex[t].kind == SPARE) && g->frame - g->tex[t].used > age) {
            age = g->frame - g->tex[t].used;
            best = t;
        }
    }
    return best;
}

static uint32_t make(gwr_gpu *g, uint32_t kind, const void *key, uint32_t extra, uint32_t w, uint32_t h, uint32_t format)
{
    uint32_t bytes = w * h * (format == GWR_GPU_COLOR ? 4u : 1u), t = 1, old;
    if (w == 0 || h == 0 || w > GWR_GPU_SIDE || h > GWR_GPU_SIDE) {
        g->failed = 1;
        return NONE;
    }
    while (g->held + bytes > g->room && (old = oldest(g)) != NONE) {
        drop(g, old);
    }
    while (t < GWR_GPU_TEXTURES && g->tex[t].kind != UNUSED) {
        t++;
    }
    if (t == GWR_GPU_TEXTURES) {
        t = oldest(g);
        if (t == NONE) {
            g->failed = 1;
            return NONE;
        }
        drop(g, t);
    }
    texture *x = &g->tex[t];
    x->key = (const uint8_t *)key;
    x->extra = extra;
    x->used = g->frame;
    x->bytes = bytes;
    x->w = (uint16_t)w;
    x->h = (uint16_t)h;
    x->cols = 1;
    x->kind = (uint8_t)kind;
    x->next = NONE;
    if (kind != PAGE && kind != SPARE) {
        link_texture(g, t);
    }
    g->held += bytes;
    CMD(g, GWR_GPU_TEXTURE, t, format, w, h);
    return t;
}

/* Space for the pixels of an upload, which the caller fills in; NULL if it does not fit even into an empty part. */
static void *upload(gwr_gpu *g, uint32_t t, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t size)
{
    uint64_t bytes = ((uint64_t)w * h * size + 3u) & ~(uint64_t)3u;
    if (bytes > GWR_GPU_DATA) {
        g->failed = 1;
        return NULL;
    }
    need(g, 7, 0, (uint32_t)bytes);
    uint32_t at = g->f->data_count;
    CMD(g, GWR_GPU_UPLOAD, t, x, y, w, h, at);
    g->f->data_count = at + (uint32_t)bytes;
    return (uint8_t *)g->f->data + at;
}

/* Send 0x00RRGGBB pixels as they are, in parts if they are many. */
static void send_pixels(gwr_gpu *g, uint32_t t, const uint32_t *pixels, uint32_t w, uint32_t h)
{
    uint32_t rows = GWR_GPU_DATA / 4u / w;
    for (uint32_t y = 0; y < h; y += rows) {
        uint32_t n = h - y < rows ? h - y : rows;
        void *to = upload(g, t, 0, y, w, n, 4);
        if (to != NULL) {
            memcpy(to, pixels + (size_t)y * w, (size_t)w * n * 4u);
        }
    }
}

static uint32_t unit(gwr_gpu *g, uint32_t t)
{
    for (uint32_t i = 0; i < g->unit_count; i++) {
        if (g->units[i] == t) {
            return i;
        }
    }
    if (g->unit_count == GWR_GPU_UNITS) {
        close_draw(g);
    }
    if (g->target == 0) {
        g->tex[t].shown = g->go;
    }
    g->units[g->unit_count] = t;
    return g->unit_count++;
}

/* Take the room in the atlas for w x h pixels; *t is the texture. When all pages are full it starts again (*again). */
static int place(gwr_gpu *g, atlas *a, uint32_t format, uint32_t w, uint32_t h, uint32_t *t, uint32_t *x, uint32_t *y, int *again)
{
    if (w > ATLAS || h > ATLAS) {
        return -1;
    }
    if (a->x + w > ATLAS) {
        a->x = 0;
        a->y += a->row;
        a->row = 0;
    }
    if (a->y + h > ATLAS) {
        a->x = a->y = a->row = 0;
        if (++a->page == a->pages) {
            a->page = 0;
            *again = 1;
        }
        close_draw(g); /* it draws from what was there before */
        if (a->t[a->page] != 0) {
            changes(g, a->t[a->page]);
        }
    }
    if (a->t[a->page] == 0) {
        uint32_t made = make(g, PAGE, NULL, 0, ATLAS, ATLAS, format);
        if (made == NONE) {
            return -1;
        }
        a->t[a->page] = made;
    }
    *t = a->t[a->page];
    *x = a->x;
    *y = a->y;
    a->x += w;
    a->row = h > a->row ? h : a->row;
    return 0;
}

/* The canvas (or the screen: 0) with these pixels, with its newest contents unless they are about to be overwritten. */
static uint32_t canvas_texture(gwr_gpu *g, const void *pixels, uint32_t w, uint32_t h, int overwrite)
{
    uint32_t t = pixels == g->tex[0].key ? 0u : find(g, pixels, 0);
    if (t != NONE && t != 0 && (g->tex[t].kind != CANVAS || g->tex[t].w != w || g->tex[t].h != h)) {
        drop(g, t);
        t = NONE;
    }
    if (t == NONE) {
        t = make(g, CANVAS, pixels, 0, w, h, GWR_GPU_COLOR);
        if (t == NONE) {
            return NONE;
        }
        g->tex[t].where = CPU_NEWER;
        g->tex[t].len = w * h * 4u;
    }
    if (g->tex[t].where == CPU_NEWER) {
        if (!overwrite) {
            for (uint32_t i = 0; i < g->unit_count; i++) {
                if (g->units[i] == t) {
                    close_draw(g);
                }
            }
            changes(g, t);
            send_pixels(g, t, (const uint32_t *)pixels, w, h);
        }
        g->tex[t].where = SAME;
    }
    return t;
}

/* The canvas t is about to be drawn on: returns the texture to do that in. */
static uint32_t draw_on(gwr_gpu *g, uint32_t t, int whole)
{
    texture *x = &g->tex[t];
    uint32_t n = 1;
    if (t != 0 && x->shown == g->go) {
        if ((uint32_t)x->w * x->h > SPARE_MAX || g->spares == SPARES) {
            draw_screen(g);
        } else {
            while (n < GWR_GPU_TEXTURES && !(g->tex[n].kind == SPARE && g->tex[n].w == x->w && g->tex[n].h == x->h && g->tex[n].shown != g->go)) {
                n++;
            }
            if (n == GWR_GPU_TEXTURES) {
                n = make(g, SPARE, NULL, 0, x->w, x->h, GWR_GPU_COLOR);
                if (n == NONE) {
                    return NONE;
                }
            }
            if (x->shown != g->go) { /* making it has already drawn the screen */
                return draw_on(g, t, whole);
            }
            close_draw(g);
            unlink_texture(g, t);
            g->tex[n] = *x;
            g->tex[n].shown = g->go - 1u;
            link_texture(g, n);
            x->kind = SPARE;
            x->key = NULL;
            g->spares++;
            if (!whole) { /* what is not drawn over stays */
                gwr_gpu_quad *q;
                g->target = n;
                need(g, 0, 1, 0);
                q = &g->f->quads[g->f->quad_count];
                memset(q, 0, sizeof(*q));
                q->rect[2] = q->c[2] = (float)x->w;
                q->rect[3] = q->c[3] = (float)x->h;
                q->a[0] = q->a[3] = 1.0f;
                q->weight = 256.0f;
                q->kind = GWR_QUAD_NEAREST;
                q->flags = GWR_QUAD_OPAQUE;
                g->first = g->f->quad_count++;
                g->count = 1;
                g->multiply = 0;
                q->unit = (uint8_t)unit(g, t);
            }
            t = n;
        }
    }
    if (g->copying == t) {
        g->copying = 0; /* that copy is old now */
    }
    g->tex[t].where = GPU_NEWER;
    g->tex[t].drawn = g->frame;
    return t;
}

/* ---- Images ---- */

static uint32_t hash_words(const uint32_t *w, uint32_t n)
{
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0; i < n; i++) {
        h = (h ^ w[i]) * 0x01000193u;
        h ^= h >> 15;
    }
    return h;
}

static void convert(uint32_t *to, uint32_t stride, const gwr_image *img, const uint8_t *px, const uint32_t *palette, uint32_t limit)
{
    for (uint32_t y = 0; y < img->height; y++, to += stride) {
        uint32_t w = img->width;
        if (img->first_char != 0) {
            for (uint32_t x = 0; x < w; x++) {
                uint32_t p = px[x];
                to[x] = p - 1u < limit ? palette[p] | 0xFF000000u : 0u;
            }
            px += w;
        } else if (img->colors == 2u) {
            for (uint32_t x = 0; x < w; x++) {
                uint32_t v = (uint32_t)px[2u * x] | (uint32_t)px[2u * x + 1u] << 8, r = v >> 11, a = (v >> 5) & 63u, b = v & 31u;
                to[x] = 0xFF000000u | (r << 3 | r >> 2) << 16 | (a << 2 | a >> 4) << 8 | (b << 3 | b >> 2);
            }
            px += (size_t)w * 2u;
        } else {
            memcpy(to, px, (size_t)w * 4u);
            px += (size_t)w * 4u;
        }
    }
}

/* The texture with this frame; *x, *y is where the frame starts in it. */
static uint32_t image_texture(gwr_gpu *g, const gwr_prim *p, const gwr_image *img, const uint8_t *px, uint32_t *x, uint32_t *y)
{
    uint32_t w = img->width, h = img->height, t;
    int raw = img->first_char == 0 && img->colors == 4u;
    *x = *y = 0;
    if ((const void *)px >= (const void *)g->words && (const void *)px < (const void *)g->words_end) {
        /* pixels computed by the game */
        int again = 0;
        if (place(g, &g->block_atlas, GWR_GPU_COLOR, w, h, &t, x, y, &again) == 0) {
            uint32_t *to = (uint32_t *)upload(g, t, *x, *y, w, h, 4);
            if (to != NULL) {
                memcpy(to, px, (size_t)w * h * 4u);
            }
        } else { /* too large for that: a texture that nothing finds again */
            t = make(g, IMAGE, NULL, g->frame, w, h, GWR_GPU_COLOR);
            if (t != NONE) {
                send_pixels(g, t, (const uint32_t *)(const void *)px, w, h);
            }
        }
        return t;
    }
    if (raw) {
        return canvas_texture(g, px, w, h, 0);
    }
    uint32_t bpp = img->first_char != 0 ? 1u : img->colors == 2u ? 2u : 4u;
    uint32_t extra = img->first_char != 0 ? hash_words(p->u.image.palette, p->u.image.limit < 256u ? p->u.image.limit + 1u : 256u) | 1u : 2u;
    uint32_t frames = img->frames, frame = p->u.image.frame, cols = 1;
    const uint8_t *key = img->pixels;
    while (h * ((frames + cols - 1u) / cols) > w * cols && w * (cols + 1u) <= GWR_GPU_SIDE) {
        cols++;
    }
    uint32_t rows = (frames + cols - 1u) / cols;
    if (frames > 1u && (rows * h > GWR_GPU_SIDE || (uint64_t)w * cols * h * rows * 4u > SHEET_MAX)) {
        key = px; /* each frame by itself */
        frames = cols = rows = 1;
        frame = 0;
        extra ^= 0x55555550u;
    }
    extra ^= (w << 16 | h) * 0x9E3779B1u;
    t = find(g, key, extra);
    if (t == NONE) {
        t = make(g, IMAGE, key, extra, w * cols, h * rows, GWR_GPU_COLOR);
        if (t == NONE) {
            return NONE;
        }
        g->tex[t].cols = (uint16_t)cols;
        g->tex[t].len = w * h * frames * bpp;
        if (frames == 1u && bpp == 4u) {
            send_pixels(g, t, (const uint32_t *)(const void *)key, w, h);
        } else {
            for (uint32_t i = 0; i < frames; i++) {
                uint32_t *to = (uint32_t *)upload(g, t, i % cols * w, i / cols * h, w, h, 4);
                if (to != NULL) {
                    convert(to, w, img, key + (size_t)i * w * h * bpp, p->u.image.palette, p->u.image.limit);
                }
            }
        }
    }
    *x = frame % g->tex[t].cols * w;
    *y = frame / g->tex[t].cols * h;
    return t;
}

/* ---- Glyphs ---- */

static uint32_t glyph_slot(const gwr_gpu *g, const uint8_t *bits, uint32_t k, uint32_t r)
{
    uint32_t i = (uint32_t)((uintptr_t)bits * 0x9E3779B1u >> 12) + r * 31u + k * 7u;
    for (;; i++) {
        const glyph *e = &g->glyphs[i & (GLYPHS - 1u)];
        if (e->bits == NULL || (e->bits == bits && e->k == k && e->r == r)) {
            return i & (GLYPHS - 1u);
        }
    }
}

static void forget_glyphs(gwr_gpu *g)
{
    memset(g->glyphs, 0, sizeof(g->glyphs));
    g->glyph_count = 0;
}

/* The outline: each pixel takes the largest coverage within r, dx^2 + dy^2 <= r^2 + r (tfont_glyph in gw_render.c). */
static void widen(uint8_t *to, int32_t W, int32_t H, const uint8_t *bits, int32_t w, int32_t h, int32_t k, int32_t r)
{
    memset(to, 0, (size_t)W * (size_t)H);
    for (int32_t dy = -r; dy <= r; dy++) {
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r + r) {
            dx++;
        }
        for (int32_t y = 0; y < h * k; y++) {
            const uint8_t *row = bits + y / k * w;
            uint8_t *out = to + (size_t)(y + r + dy) * (size_t)W + (r - dx);
            for (int32_t x = 0; x < w * k; x++) {
                uint8_t v = row[x / k];
                for (int32_t i = 0; v != 0 && i <= 2 * dx; i++) {
                    out[x + i] = v > out[x + i] ? v : out[x + i];
                }
            }
        }
    }
}

static const glyph *find_glyph(gwr_gpu *g, const gwr_prim *p)
{
    uint32_t r = (uint32_t)p->u.glyph.r, k = r != 0 ? (uint32_t)p->u.glyph.k : 1u;
    uint32_t i = glyph_slot(g, p->u.glyph.bits, k, r);
    if (g->glyphs[i].bits != NULL) {
        return &g->glyphs[i];
    }
    uint32_t w = (uint32_t)p->u.glyph.w * k + 2u * r, h = (uint32_t)p->u.glyph.h * k + 2u * r, t, x, y;
    int again = 0;
    if (g->glyph_count >= GLYPHS / 4u * 3u) {
        draw_screen(g);
        g->glyph_atlas.page = g->glyph_atlas.x = g->glyph_atlas.y = g->glyph_atlas.row = 0;
        forget_glyphs(g);
    }
    if (place(g, &g->glyph_atlas, GWR_GPU_COVERAGE, w, h, &t, &x, &y, &again) != 0) {
        g->failed = 1;
        return NULL;
    }
    if (again) {
        forget_glyphs(g);
    }
    uint8_t *to = (uint8_t *)upload(g, t, x, y, w, h, 1);
    if (to == NULL) {
        return NULL;
    }
    if (r == 0) {
        memcpy(to, p->u.glyph.bits, (size_t)w * h);
    } else {
        widen(to, (int32_t)w, (int32_t)h, p->u.glyph.bits, p->u.glyph.w, p->u.glyph.h, (int32_t)k, (int32_t)r);
    }
    glyph *e = &g->glyphs[glyph_slot(g, p->u.glyph.bits, k, r)];
    e->bits = p->u.glyph.bits;
    e->len = (uint32_t)(p->u.glyph.w * p->u.glyph.h);
    e->x = (uint16_t)x;
    e->y = (uint16_t)y;
    e->page = (uint8_t)g->glyph_atlas.page;
    e->r = (uint8_t)r;
    e->k = (uint8_t)k;
    g->glyph_count++;
    return e;
}

/* ---- The sink ---- */

static void set4(float to[4], float a, float b, float c, float d)
{
    to[0] = a;
    to[1] = b;
    to[2] = c;
    to[3] = d;
}

/* The number of these lights in the frame, which has room for one more. Often the ones before were the same. */
static uint32_t light_set(gwr_gpu_frame *f, const gwr_lit *lit)
{
    const uint32_t n = f->light_count;
    if (n != 0 && memcmp(f->lights[n - 1u], lit->light, sizeof(lit->light)) == 0) {
        return n - 1u;
    }
    memcpy(f->lights[n], lit->light, sizeof(lit->light));
    f->light_count++;
    return n;
}

static void put(gwr_sink *s, const gwr_canvas *c, const gwr_prim *p)
{
    gwr_gpu *g = (gwr_gpu *)(void *)s;
    if (g->failed) {
        return;
    }
    if (p->kind == GWR_PRIM_BLUR) {
        uint32_t t = canvas_texture(g, p->u.blur.pixels, (uint32_t)p->u.blur.width, (uint32_t)p->u.blur.height, 0);
        t = t != NONE ? draw_on(g, t, 0) : NONE;
        if (t != NONE) {
            close_draw(g);
            CMD(g, GWR_GPU_BLUR, t, (uint32_t)p->u.blur.r);
        }
        return;
    }
    int whole = p->kind == GWR_PRIM_FILL && p->weight == 256u && (p->blend == GW_BLEND_NONE || p->blend == GW_BLEND_ALPHA) &&
                p->x0 == 0 && p->y0 == 0 && p->x1 == c->width && p->y1 == c->height;
    uint32_t to = canvas_texture(g, c->pixels, (uint32_t)c->width, (uint32_t)c->height, whole);
    to = to != NONE ? draw_on(g, to, whole) : NONE;
    if (to == NONE) {
        return;
    }
    if (to != g->target) {
        close_draw(g);
        g->target = to;
    }

    gwr_gpu_quad q;
    memset(&q, 0, sizeof(q));
    set4(q.rect, (float)p->x0, (float)p->y0, (float)p->x1, (float)p->y1);
    q.weight = (float)p->weight;
    q.color0 = p->color;
    q.flags = p->blend == GW_BLEND_ADD ? GWR_QUAD_ADD : 0u;
    uint32_t t = NONE, normal = NONE;
    switch (p->kind) {
    case GWR_PRIM_FILL: q.kind = GWR_QUAD_FILL; break;
    case GWR_PRIM_SHAPE:
        q.kind = GWR_QUAD_SHAPE;
        set4(q.a, p->u.shape.ax, p->u.shape.ay, p->u.shape.bx, p->u.shape.by);
        set4(q.b, p->u.shape.cx, p->u.shape.cy, p->u.shape.r, p->u.shape.stroke);
        set4(q.c, p->u.shape.gx, p->u.shape.gy, p->u.shape.gdx, p->u.shape.gdy);
        q.feather = p->u.shape.feather;
        q.color0 = p->u.shape.color0 | (uint32_t)p->u.shape.opacity0 << 24;
        q.color1 = p->u.shape.color1 | (uint32_t)p->u.shape.opacity1 << 24;
        q.shape = p->u.shape.kind;
        q.edge_curve = p->u.shape.edge_curve;
        q.paint = p->u.shape.paint;
        q.paint_curve = p->u.shape.paint_curve;
        break;
    case GWR_PRIM_IMAGE: {
        uint32_t x, y, f = p->u.image.flags;
        t = image_texture(g, p, p->u.image.img, p->u.image.pixels, &x, &y);
        if (t == NONE || t == to) {
            return;
        }
        if (p->u.image.lit != NULL) {
            const gwr_image *map = p->u.image.lit->normal;
            uint32_t nx, ny;
            normal = image_texture(g, p, map, p->u.image.lit->pixels, &nx, &ny);
            if (normal == NONE || normal == to) {
                return;
            }
            q.flags |= GWR_QUAD_LIT | (map->colors != GWR_RGBA ? GWR_QUAD_MATTE : 0u);
            q.color1 = (nx + (uint32_t)p->u.image.sx) | (ny + (uint32_t)p->u.image.sy) << 16;
            q.paint = (uint8_t)p->u.image.lit->count;
        }
        q.step = p->u.image.logical ? (float)c->sden / (float)c->snum : 0.0f;
        q.kind = f & GW_DRAW_SMOOTH ? GWR_QUAD_SMOOTH : GWR_QUAD_NEAREST;
        q.flags |= (f & GW_FLIP_X ? GWR_QUAD_FLIP_X : 0u) | (f & GW_FLIP_Y ? GWR_QUAD_FLIP_Y : 0u) | (f & GW_DRAW_TINT ? GWR_QUAD_TINT : 0u) |
                   (f & GW_DRAW_KEYED && p->u.image.img->colors != GWR_RGBA ? GWR_QUAD_KEYED : 0u) |
                   (p->u.image.img->first_char == 0 && p->u.image.img->colors == 4u ? GWR_QUAD_OPAQUE : 0u);
        set4(q.a, p->u.image.m00, p->u.image.m01, p->u.image.m10, p->u.image.m11);
        set4(q.b, p->u.image.x, p->u.image.y, p->u.image.ox, p->u.image.oy);
        set4(q.c, (float)(p->u.image.sx + (int32_t)x), (float)(p->u.image.sy + (int32_t)y), (float)p->u.image.sw, (float)p->u.image.sh);
        break;
    }
    case GWR_PRIM_GLYPH: {
        const glyph *e = find_glyph(g, p);
        if (e == NULL) {
            return;
        }
        int32_t r = p->u.glyph.r, k = p->u.glyph.k;
        float m = r != 0 ? 1.0f : 1.0f / (float)k;
        t = g->glyph_atlas.t[e->page];
        q.kind = GWR_QUAD_GLYPH;
        set4(q.a, m, 0, 0, m);
        set4(q.b, (float)(p->u.glyph.x - r), (float)(p->u.glyph.y - r), 0, 0);
        set4(q.c, (float)e->x, (float)e->y, (float)(r != 0 ? p->u.glyph.w * k + 2 * r : p->u.glyph.w),
             (float)(r != 0 ? p->u.glyph.h * k + 2 * r : p->u.glyph.h));
        break;
    }
    case GWR_PRIM_BLOCK: {
        uint32_t x, y, w = (uint32_t)p->u.block.w, h = (uint32_t)p->u.block.h;
        int again = 0;
        if (place(g, &g->block_atlas, GWR_GPU_COLOR, w, h, &t, &x, &y, &again) != 0) {
            g->failed = 1;
            return;
        }
        uint32_t *px = (uint32_t *)upload(g, t, x, y, w, h, 4);
        if (px == NULL) {
            return;
        }
        for (uint32_t j = 0; j < h; j++) {
            const uint32_t *from = p->u.block.pixels + (size_t)j * (size_t)p->u.block.stride;
            for (uint32_t i = 0; i < w; i++) {
                *px++ = from[i] == GWR_STAGE_EMPTY ? 0u : from[i] | 0xFF000000u;
            }
        }
        q.kind = GWR_QUAD_NEAREST;
        q.step = (float)c->sden / (float)c->snum;
        set4(q.a, 1, 0, 0, 1);
        set4(q.b, (float)p->u.block.x, (float)p->u.block.y, 0, 0);
        set4(q.c, (float)x, (float)y, (float)w, (float)h);
        break;
    }
    default: return;
    }

    uint32_t multiply = p->blend == GW_BLEND_MULTIPLY;
    if (g->count != 0 && multiply != g->multiply) {
        close_draw(g);
    }
    need(g, 0, 1, 0); /* the textures exist by now: running what there is so far changes nothing for this one */
    if (normal != NONE) {
        if (g->f->light_count == GWR_GPU_LIGHTS) {
            (void)run_part(g);
        }
        if (g->unit_count + 2u > GWR_GPU_UNITS) {
            close_draw(g); /* both have to be in the same one */
        }
        q.lights = (float)light_set(g->f, p->u.image.lit);
        q.edge_curve = (uint8_t)unit(g, normal);
    }
    q.unit = t == NONE ? 0u : (uint8_t)unit(g, t);
    if (g->count == 0) {
        g->first = g->f->quad_count;
    }
    g->multiply = multiply;
    g->f->quads[g->f->quad_count++] = q;
    g->count++;
}

/* ---- What the runtime calls ---- */

void gwr_gpu_lost(gwr_gpu *g)
{
    const uint8_t *key = g->tex[0].key;
    memset(g->tex, 0, sizeof(g->tex));
    memset(&g->glyph_atlas, 0, sizeof(atlas));
    memset(&g->block_atlas, 0, sizeof(atlas));
    g->glyph_atlas.pages = GLYPH_PAGES;
    g->block_atlas.pages = BLOCK_PAGES;
    for (uint32_t i = 0; i < HEADS; i++) {
        g->heads[i] = NONE;
    }
    forget_glyphs(g);
    g->tex[0].kind = SCREEN;
    g->tex[0].key = key;
    g->tex[0].where = CPU_NEWER;
    g->held = 0;
    g->target = 0;
    g->copying = 0;
    g->failed = 0;
    restart(g);
    g->f->cmds[0] = GWR_GPU_RESET;
    g->f->cmd_count = 1;
}

void gwr_gpu_init(gwr_gpu *g, gwr_gpu_frame *frame, uint64_t room, int (*run)(void *user), void *user)
{
    memset(g, 0, sizeof(*g));
    g->sink.put = put;
    g->f = frame;
    g->room = room;
    g->run = run;
    g->user = user;
    gwr_gpu_lost(g);
}

void gwr_gpu_begin(gwr_gpu *g)
{
    atlas *a = &g->block_atlas;
    g->frame++;
    g->target = 0;
    restart(g);
    if (a->x != 0 || a->y != 0) { /* nothing finds a block again */
        a->x = a->y = a->row = 0;
        a->page = (a->page + 1u) % a->pages;
    }
}

int gwr_gpu_run(gwr_gpu *g) { return run_part(g); }

static int set_screen(gwr_gpu *g, const gwr_canvas *c)
{
    if (g->failed || c->width <= 0 || c->height <= 0 || (uint32_t)c->width > GWR_GPU_SIDE || (uint32_t)c->height > GWR_GPU_SIDE) {
        return -1;
    }
    if (g->tex[0].w != c->width || g->tex[0].h != c->height) {
        g->tex[0].w = (uint16_t)c->width;
        g->tex[0].h = (uint16_t)c->height;
        g->tex[0].where = CPU_NEWER;
    }
    g->tex[0].key = (const uint8_t *)c->pixels;
    g->f->width = (uint32_t)c->width;
    g->f->height = (uint32_t)c->height;
    return 0;
}

int gwr_gpu_screen(gwr_gpu *g, const gwr_canvas *c)
{
    if (set_screen(g, c) != 0) {
        return -1;
    }
    (void)canvas_texture(g, c->pixels, (uint32_t)c->width, (uint32_t)c->height, 0);
    return g->failed ? -1 : 0;
}

int gwr_gpu_play(gwr_gpu *g, const gwr_canvas *screen, const gwr_res *res, uint32_t res_count, uint32_t *stage,
                 uint32_t stage_len, const uint32_t *words, uint32_t used)
{
    gwr_canvas c = *screen;
    gwr_player p;
    if (set_screen(g, &c) != 0) {
        return -1;
    }
    g->words = words;
    g->words_end = words + used;
    c.sink = &g->sink;
    gwr_player_init(&p, &c, res, res_count, stage, stage_len, 0, 1);
    int bad = 0;
    for (uint32_t at = 0; at < used && !bad;) {
        uint32_t end = gwr_list_pass(words, used, at);
        bad = end == 0 || gwr_list_play(&p, words, at, end) != 0;
        at = end;
    }
    draw_screen(g);
    g->words = g->words_end = NULL;
    return bad || g->failed ? -1 : 0;
}

static int fetch_one(gwr_gpu *g, uint32_t t)
{
    g->copying = g->copying == t ? 0u : g->copying;
    texture *x = &g->tex[t];
    uint32_t rows = GWR_GPU_DATA / 4u / x->w, *to = (uint32_t *)(void *)(uintptr_t)x->key;
    int bad = g->f->data_count != 0 || g->screen_count != 0 ? run_part(g) : 0; /* data is about to be written by the other side */
    for (uint32_t y = 0; y < x->h && bad == 0; y += rows) {
        uint32_t n = x->h - y < rows ? x->h - y : rows, count = n * x->w;
        CMD(g, GWR_GPU_READ, t, y, n, 0);
        bad = run_part(g);
        for (uint32_t i = 0; i < count && bad == 0; i++) {
            *to++ = g->f->data[i] & 0xFFFFFFu;
        }
    }
    x->where = bad == 0 ? SAME : CPU_NEWER;
    return bad;
}

int gwr_gpu_fetch(gwr_gpu *g)
{
    if (g->failed) { /* what could not be carried out is thrown away; what was drawn before may still be there */
        g->failed = 0;
        g->target = 0;
        g->copying = 0;
        restart(g);
    }
    int bad = run_part(g);
    for (uint32_t t = 0; t < GWR_GPU_TEXTURES; t++) {
        if ((g->tex[t].kind == SCREEN || g->tex[t].kind == CANVAS) && g->tex[t].where == GPU_NEWER) {
            bad = fetch_one(g, t) != 0 ? -1 : bad;
        }
    }
    return bad;
}

/* The copy that was begun some frames ago. */
static void take_copy(gwr_gpu *g)
{
    texture *x = &g->tex[g->copying];
    uint32_t count = (uint32_t)x->w * x->h, *to = (uint32_t *)(void *)(uintptr_t)x->key;
    int bad = g->f->data_count != 0 ? run_part(g) : 0;
    if (bad == 0) {
        CMD(g, GWR_GPU_COPIED, count * 4u);
        bad = run_part(g);
    }
    for (uint32_t i = 0; i < count && bad == 0; i++) {
        to[i] = g->f->data[i] & 0xFFFFFFu;
    }
    x->where = bad == 0 ? SAME : x->where;
    g->copying = 0;
}

void gwr_gpu_settle(gwr_gpu *g)
{
    if (g->copying != 0) {
        if (g->frame - g->copy_frame >= COPYING) {
            take_copy(g);
        }
        return;
    }
    for (uint32_t t = 1; t < GWR_GPU_TEXTURES && !g->failed; t++) {
        if (g->tex[t].kind == CANVAS && g->tex[t].where == GPU_NEWER && g->frame - g->tex[t].drawn > SETTLED) {
            if ((uint32_t)g->tex[t].w * g->tex[t].h > GWR_GPU_DATA / 4u) {
                (void)fetch_one(g, t);
            } else {
                CMD(g, GWR_GPU_COPY, t);
                g->copying = t;
                g->copy_frame = g->frame;
            }
            return;
        }
    }
}

uint32_t gwr_gpu_compare(gwr_gpu *g, uint32_t most)
{
    const texture *x = &g->tex[0];
    const uint32_t *want = (const uint32_t *)(const void *)x->key;
    uint32_t rows = GWR_GPU_DATA / 4u / x->w, off = 0;
    if (run_part(g) != 0) {
        return UINT32_MAX;
    }
    for (uint32_t y = 0; y < x->h; y += rows) {
        uint32_t n = x->h - y < rows ? x->h - y : rows, count = n * x->w;
        CMD(g, GWR_GPU_READ, 0, y, n, 0);
        if (run_part(g) != 0) {
            return UINT32_MAX;
        }
        for (uint32_t i = 0; i < count; i++, want++) {
            uint32_t bad = 0;
            for (uint32_t s = 0; s < 24u; s += 8u) {
                uint32_t a = g->f->data[i] >> s & 255u, b = *want >> s & 255u;
                bad |= (a > b ? a - b : b - a) > most;
            }
            off += bad;
        }
    }
    return off;
}

void gwr_gpu_touched(gwr_gpu *g, const void *pixels)
{
    for (uint32_t t = 0; t < GWR_GPU_TEXTURES; t++) {
        texture *x = &g->tex[t];
        if ((x->kind == SCREEN || x->kind == CANVAS) && (pixels == NULL || pixels == x->key)) {
            x->where = CPU_NEWER;
            g->copying = g->copying == t ? 0u : g->copying;
        }
    }
}

void gwr_gpu_forget(gwr_gpu *g, const void *from, uint64_t len)
{
    const uint8_t *a = (const uint8_t *)from, *b = a + len;
    for (uint32_t t = 1; t < GWR_GPU_TEXTURES; t++) {
        const texture *x = &g->tex[t];
        if ((x->kind == IMAGE || x->kind == CANVAS) && x->key != NULL && x->key < b && x->key + x->len > a) {
            drop(g, t);
        }
    }
    for (uint32_t i = 0; i < GLYPHS; i++) {
        if (g->glyphs[i].bits != NULL && g->glyphs[i].bits < b && g->glyphs[i].bits + g->glyphs[i].len > a) {
            draw_screen(g); /* rare enough to draw them all again */
            g->glyph_atlas.page = g->glyph_atlas.x = g->glyph_atlas.y = g->glyph_atlas.row = 0;
            forget_glyphs(g);
            break;
        }
    }
}

#endif
