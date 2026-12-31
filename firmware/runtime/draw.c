/* Drawing of a frame through a list of commands (draw.h). */
#include "runtime/draw.h"

#if HAL_SCALED_SCREEN

#include <string.h>

#include "gw_gpu.h"
#include "runtime/api.h"
#include "services/log.h"
#include "services/screen.h"

#define LIST_WORDS (1024u * 1024u) /* a frame of a large game is a few 10 KB; blocks of pixels and tile maps are copied */
#define CANVAS_REFS 16u
#define REFS (1u + 2u * API_MAX_ASSETS + CANVAS_REFS)
#define STAGE_LEN (GW_NATIVE_WIDTH_16_9 * GW_NATIVE_HEIGHT) /* as in services/screen.c */

HAL_BULK_BSS static uint32_t words[LIST_WORDS];
HAL_BULK_BSS static gwr_res res[REFS];
HAL_BULK_BSS static uint32_t stages[DRAW_BANDS_MAX][STAGE_LEN]; /* pages never used take no memory */
static uint32_t stages_ready;                                   /* how many of them have been made empty */
static gwr_list list = {words, LIST_WORDS, 0};
static gwr_canvas *canvas;  /* NULL while drawing directly */
static gwr_canvas screen;   /* the canvas with the screen as its target */
static gwr_canvas start;    /* the screen, with the drawing state from before the first command of the list */
static uint32_t bands, target;

/* What each pass costs, to draw a small one without waking the other threads: noted wherever a pass can start. */
#define NOTES 256u
#define SMALL_PASS 60000u /* in units of draw cost: about 0.3 ms on the RG34XX, 0.07 ms on a four times faster one */
static struct {
    uint32_t word, cost;
} notes[NOTES];
static uint32_t note_count;
static void note(void)
{
    if (note_count < NOTES) {
        notes[note_count].word = list.used;
        notes[note_count++].cost = canvas->cost;
    }
}
/* The cost of the commands in [from, to); large when it is not known. */
static uint32_t pass_cost(uint32_t from, uint32_t to)
{
    uint32_t a = 0, b = 0, found = 0;
    for (uint32_t i = 0; i < note_count; i++) {
        if (notes[i].word == from) {
            a = notes[i].cost;
            found |= 1u;
        }
        if (notes[i].word == to) {
            b = notes[i].cost;
            found |= 2u;
        }
    }
    return found == 3u && b >= a ? b - a : UINT32_MAX;
}

/* ---- The GPU (gw_gpu.h) ----
 * It has its own copy of the screen, the canvases, the images and the glyphs, and draws a whole frame or nothing: a frame
 * it cannot draw is drawn here. Whether it keeps up is only known from the outside: a GPU that is still busy with the
 * frame before too often is slower than the threads, and this launch goes on without it. */
#define GPU_ROOM (384ull * 1024 * 1024) /* textures; more than the HD memory of a game */
#define GPU_ROWS 400                    /* smaller pictures are cheap to draw and only cost the transfer */
#define GPU_FAILURES 3u
#define GPU_WINDOW 120u /* of so many frames ... */
#define GPU_LATE 30u    /* ... so many late ones are too many */
/* Drivers have bugs: these frames are drawn by the CPU too, and if the two differ, this launch goes on without the GPU.
 * Early, and once more when the game has got somewhere; not regularly, because such a frame takes long. */
#define GPU_CHECK_FIRST 30u
#define GPU_CHECK_AGAIN 900u
#define GPU_OFF_BY 16u   /* what the GPU rounds differently is less than this, except along a few edges */
#define GPU_OFF_PART 200u /* so 1 in this many pixels may be off by more */
HAL_BULK_BSS static uint64_t gpu_state[GWR_GPU_STATE / 8u];
static gwr_gpu *gpu; /* NULL: not used so far */
static uint32_t gpu_life, gpu_failures, gpu_frames, gpu_late, gpu_micros, gpu_drawn;
static int gpu_off, on_gpu, checking; /* on_gpu, checking: this frame */

/* TEMP(gpu-why): what is reported with the play, until it is known why a KPA draws with the CPU. */
static struct {
    const char *off; /* why it was given up */
    uint32_t off_at, drawn, late, bad_lists, bad_frames, micros_most, no_gpu, covered, lost, checks, off_by[2];
    uint64_t micros;
} why;
__attribute__((weak)) const char *hal_gpu_note(void) { return ""; } /* what the other process has to say about it */
__attribute__((weak)) void hal_gpu_tell(const char *line) { (void)line; }
static void why_off(const char *reason)
{
    if (gpu_off && why.off == NULL) {
        why.off = reason;
        why.off_at = gpu_drawn;
    }
}
void draw_gpu_why(int tell)
{
    char line[288] = "";
    const char *note = hal_gpu_note();
    if (tell && note[0] != 0) {
        const uint32_t n = log_format(line, sizeof(line), "%s at=%u n=%u late=%u us=%u/%u diff=%d/%d bad=%u/%u none=%u covered=%u lost=%u",
                   why.off != NULL ? why.off : on_gpu ? "on" : why.drawn != 0 ? "paused" : "never", (unsigned)why.off_at,
                   (unsigned)gpu_drawn, (unsigned)why.late, (unsigned)(why.drawn != 0 ? why.micros / why.drawn : 0u),
                   (unsigned)why.micros_most, why.checks > 0 ? (int)why.off_by[0] : -1, why.checks > 1 ? (int)why.off_by[1] : -1,
                   (unsigned)why.bad_lists, (unsigned)why.bad_frames, (unsigned)why.no_gpu, (unsigned)why.covered, (unsigned)why.lost);
        log_printf("game: gpu %s\n", line);
        if (n < sizeof(line)) {
            log_format(line + n, sizeof(line) - n, "; %s", note);
        }
    }
    hal_gpu_tell(line);
}

static int gpu_run(void *user)
{
    (void)user;
    return hal_gpu_run();
}

static void gpu_failed(const char *what)
{
    gpu_failures++;
    gpu_off = gpu_failures >= GPU_FAILURES;
    log_printf("game: the GPU %s%s\n", what, gpu_off ? ", drawing goes on without it" : "");
}

/* Find out what became of the frame that was handed over last. Before anything else is done with gpu. */
static void gpu_sync(void)
{
    uint32_t life;
    const hal_gpu_result r = hal_gpu_done();
    (void)hal_gpu(&life);
    if (life != gpu_life) { /* what was only there is gone; gwr_gpu_settle keeps that small */
        gpu_life = life;
        gwr_gpu_lost(gpu);
        why.lost++;
        return;
    }
    if (r.state == 0) {
        return;
    }
    gwr_gpu_begin(gpu);
    if (r.state < 0) {
        gpu_failed("could not draw a frame");
        why.bad_frames++;
        why_off("frame");
        (void)gwr_gpu_fetch(gpu);
        gwr_gpu_lost(gpu);
        return;
    }
    gpu_micros = r.micros;
    gpu_late += r.late != 0;
    why.drawn++;
    why.late += r.late != 0;
    why.micros += r.micros;
    why.micros_most = r.micros > why.micros_most ? r.micros : why.micros_most;
    if (++gpu_frames == GPU_WINDOW) {
        if (gpu_late >= GPU_LATE && !gpu_off) {
            gpu_off = 1;
            why_off("late");
            log_printf("game: the GPU is too slow (%u of %u frames late), drawing goes on without it\n", (unsigned)gpu_late, GPU_WINDOW);
        }
        gpu_frames = gpu_late = 0;
    }
}

void draw_here(void)
{
    screen_on_gpu(0);
    if (gpu != NULL) {
        gpu_sync();
        (void)gwr_gpu_fetch(gpu);
        gwr_gpu_touched(gpu, NULL);
    }
}

/* The picture is needed here, but only to be read. */
static void bring(void)
{
    gpu_sync();
    (void)gwr_gpu_fetch(gpu);
}

void draw_forget(const void *p, uint32_t bytes)
{
    if (gpu != NULL) {
        gpu_sync();
        gwr_gpu_forget(gpu, p, bytes);
    }
}

void draw_stop(void)
{
    draw_here();
    if (gpu != NULL) {
        gwr_gpu_lost(gpu);
        (void)gwr_gpu_run(gpu);
        gpu = NULL;
    }
}

void draw_reset(void)
{
    screen_on_gpu(0);
    if (gpu != NULL) {
        gpu_sync();
        gwr_gpu_lost(gpu);
    }
    gpu_failures = gpu_frames = gpu_late = gpu_micros = gpu_drawn = 0;
    memset(&why, 0, sizeof(why));
    gpu_off = 0;
}

static int gpu_begin(const gwr_canvas *c, int allowed)
{
    uint32_t life = 0;
    struct gwr_gpu_frame *f = hal_gpu(&life);
    gpu_micros = 0;
    if (gpu != NULL) {
        gpu_sync();
    }
    if (!allowed || f == NULL || life == 0 || gpu_off || c->bpp != 4u || c->height < GPU_ROWS || screen_covered()) {
        why.no_gpu += f == NULL || life == 0;
        why.covered += screen_covered() != 0;
        draw_here();
        if (gpu_off) {
            draw_stop();
        }
        return 0;
    }
    if (gpu == NULL) {
        if (gwr_gpu_size() > sizeof(gpu_state)) {
            return 0;
        }
        gpu = (gwr_gpu *)(void *)gpu_state;
        gwr_gpu_init(gpu, f, GPU_ROOM, gpu_run, NULL);
        gpu_life = life;
        log_printf("game: drawn by the GPU\n");
    }
    gwr_gpu_settle(gpu);
    gpu_drawn++;
    checking = (gpu_drawn == GPU_CHECK_FIRST || gpu_drawn == GPU_CHECK_AGAIN) && gwr_gpu_fetch(gpu) == 0; /* both start from the same canvases */
    return 1;
}

/* What is in the list, or at the end of the frame, with nothing in it, that the GPU has the screen. */
static int gpu_play(void)
{
    if ((list.used != 0 ? gwr_gpu_play(gpu, &start, res, REFS, stages[0], STAGE_LEN, words, list.used) : gwr_gpu_screen(gpu, &screen)) == 0) {
        return 0;
    }
    gpu_failed("could not draw a list");
    why.bad_lists++;
    why_off("list");
    (void)gwr_gpu_fetch(gpu);
    gwr_gpu_lost(gpu);
    on_gpu = 0;
    return -1;
}

/* The CPU has drawn the whole frame as well. */
static void gpu_check(void)
{
    const uint32_t off = gwr_gpu_compare(gpu, GPU_OFF_BY);
    checking = 0;
    if (why.checks < 2u) {
        why.off_by[why.checks++] = off;
    }
    if (off > (uint32_t)(screen.width * screen.height) / GPU_OFF_PART) {
        log_printf("game: the GPU draws something else (%d pixels), drawing goes on without it\n", (int)off);
        gpu_off = 1;
        why_off("diff");
        on_gpu = 0;
        gwr_gpu_touched(gpu, NULL); /* what is here is right */
    }
}

uint32_t draw_gpu_micros(void) { return gpu_micros; }

void draw_begin(gwr_canvas *c, uint32_t n, int allowed)
{
    checking = 0;
    on_gpu = gpu_begin(c, allowed);
    n = on_gpu && n == 0 ? 1u : n;
    if (n == 0 || c->bpp != 4u) {
        bands = 0;
        return;
    }
    bands = n < DRAW_BANDS_MAX ? n : DRAW_BANDS_MAX;
    for (; stages_ready < bands; stages_ready++) {
        memset(stages[stages_ready], 0xFF, sizeof(stages[0])); /* GWR_STAGE_EMPTY */
    }
    canvas = c;
    screen = *c;
    target = 0;
    list.used = 0;
    c->dry = 1;
}

gwr_list *draw_list(void)
{
    if (canvas == NULL) {
        return NULL;
    }
    if (list.used == 0) {
        start = *canvas;
        start.pixels = screen.pixels;
        start.width = screen.width;
        start.height = screen.height;
        note_count = 0;
        note();
        if (target == 0) {
            return &list;
        }
        /* In the middle of drawing on a canvas: the list begins with going there, and with its clip rectangle. */
        gwr_set_scale(&start, screen.snum, screen.sden, screen.lw, screen.lh, screen.stage);
        (void)gwr_list_target(&list, target);
        (void)gwr_list_clip(&list, (gw_rect){(int16_t)canvas->lclip_x0, (int16_t)canvas->lclip_y0,
                                             (int16_t)(canvas->lclip_x1 - canvas->lclip_x0), (int16_t)(canvas->lclip_y1 - canvas->lclip_y0)});
    }
    return &list;
}

static gwr_player players[DRAW_BANDS_MAX];
static uint32_t pass_from, pass_to;
static int played[DRAW_BANDS_MAX];
static void play(uint32_t b) { played[b] = gwr_list_play(&players[b], words, pass_from, pass_to); }

void draw_flush(void)
{
    if (canvas == NULL || list.used == 0) {
        return;
    }
    if (on_gpu && gpu_play() == 0 && !checking) {
        list.used = 0;
        return;
    }
    note();
    for (uint32_t b = 0; b < bands; b++) {
        gwr_player_init(&players[b], &start, res, REFS, stages[b], STAGE_LEN, b, bands);
    }
    for (uint32_t at = 0; at < list.used;) {
        uint32_t end = gwr_list_pass(words, list.used, at);
        pass_from = at;
        pass_to = end;
        if (pass_cost(at, end) < SMALL_PASS) {
            for (uint32_t b = 0; b < bands; b++) {
                play(b);
            }
        } else if (end != 0) {
            hal_draw_run(play, bands);
        }
        for (uint32_t b = 0; b < bands; b++) {
            end = played[b] != 0 ? 0u : end;
        }
        if (end == 0) { /* cannot happen with what is recorded here */
            log_printf("game: drawing stopped at a command that is not valid\n");
            break;
        }
        at = end;
    }
    list.used = 0;
}

void draw_end(void)
{
    if (canvas != NULL) {
        draw_flush();
        canvas->dry = 0;
        canvas = NULL;
        if (on_gpu && gpu_play() == 0 && checking) {
            gpu_check();
        }
        if (on_gpu) {
            screen_on_gpu(bring);
        }
    }
}

uint32_t draw_path(void) { return on_gpu ? DRAW_GPU : bands; }

uint32_t draw_image(uint32_t ref, const gwr_image *img, uint32_t num, uint32_t den)
{
    if (img == NULL || canvas == NULL) {
        return 0;
    }
    gwr_res *r = &res[ref];
    r->kind = GWR_RES_IMAGE;
    r->snum = (uint16_t)num;
    r->sden = (uint16_t)den;
    r->img = *img;
    return ref;
}
uint32_t draw_font(uint32_t ref, const gwr_font *f)
{
    res[ref].kind = GWR_RES_FONT;
    res[ref].u.font = *f;
    return ref;
}
uint32_t draw_tfont(uint32_t ref, const gwr_tfont *f)
{
    res[ref].kind = GWR_RES_TFONT;
    res[ref].u.tfont = *f;
    return ref;
}
uint32_t draw_canvas(uint32_t slot, void *pixels, int32_t lw, int32_t lh, uint32_t num, uint32_t den)
{
    uint32_t ref = 1u + 2u * API_MAX_ASSETS + slot;
    gwr_res *r = &res[ref];
    r->kind = GWR_RES_CANVAS;
    r->snum = (uint16_t)num;
    r->sden = (uint16_t)den;
    r->lw = lw;
    r->lh = lh;
    gwr_image_pixels(&r->img, pixels, (uint32_t)(((uint64_t)lw * num * 2u + den) / (2u * den)),
                     (uint32_t)(((uint64_t)lh * num * 2u + den) / (2u * den)), 4u);
    return ref;
}

void draw_target(uint32_t ref)
{
    gwr_list *l = draw_list();
    if (l != NULL) {
        note();
    }
    if (l != NULL && gwr_list_target(l, ref) != 0) {
        draw_flush(); /* the next command starts a list that goes to the new target by itself */
    }
    target = ref;
}

#endif
