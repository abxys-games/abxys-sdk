/* Kit: lighting (see gw/kit/light.h). Two methods:
 *   Effects level 2 or higher with a mask canvas: the mask is filled with the ambient light, lights are added to it
 *   ring by ring, and finally the whole mask is multiplied onto the picture (soft edges; the darkened scene is
 *   visible in dark places).
 *   Otherwise: lights are remembered, and finally everything outside all light circles is painted with the ambient
 *   color row by row (hard edges; the ring at the edge of a light is painted every other row; nothing is visible in
 *   dark places).
 *   Reason: on the G&W, multiplying the full screen takes about 60% of the draw budget, while painting directly takes
 *   only about 20% and does not need 150 KB of heap. */
#include "gw/gw.h"

#define MAX_LIGHTS 16

static struct {
    int32_t x, y, r;
} lights[MAX_LIGHTS];
static uint32_t light_count;
static gw_color ambient_color;

static int soft(gw_handle mask)
{
    return mask != 0 && gw_effects() >= GW_EFFECTS_ENHANCED;
}

void gw_light_begin(gw_handle mask, gw_color ambient)
{
    light_count = 0;
    ambient_color = ambient;
    if (!soft(mask)) {
        return;
    }
    gw_set_target(mask);
    gw_set_origin(0, 0);
    gw_blend_none();
    gw_clear(ambient);
    gw_set_target(0);
}

void gw_light_add(gw_handle mask, int32_t x, int32_t y, int32_t radius, gw_color color)
{
    if (radius <= 0) {
        return;
    }
    if (!soft(mask)) {
        if (light_count < MAX_LIGHTS) {
            lights[light_count].x = x;
            lights[light_count].y = y;
            lights[light_count].r = radius;
            light_count++;
        }
        return;
    }
    /* Add light ring by ring from the outside in: further in, more rings overlap, so it is brighter */
    gw_set_target(mask);
    gw_set_origin(0, 0);
    gw_blend_add(64);
    for (int32_t i = 0; i < 4; i++) {
        gw_fill_circle(x, y, radius - radius * i / 4, color);
    }
    gw_blend_none();
    gw_set_target(0);
}

/* The spans of row y reached by lights; scale is the fraction of the radius (256 is the full radius). Returns the
 * number of spans, sorted by their left ends. */
static uint32_t lit_spans(int32_t y, int32_t scale, int32_t *x0, int32_t *x1)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < light_count; i++) {
        int32_t r = lights[i].r * scale / 256, dy = y - lights[i].y;
        if (dy * dy > r * r) {
            continue;
        }
        int32_t half = (int32_t)gw_isqrt((uint32_t)(r * r - dy * dy));
        int32_t a = lights[i].x - half, b = lights[i].x + half + 1, k = (int32_t)n++;
        while (k > 0 && x0[k - 1] > a) {
            x0[k] = x0[k - 1];
            x1[k] = x1[k - 1];
            k--;
        }
        x0[k] = a;
        x1[k] = b;
    }
    return n;
}

/* Paints the parts of this row that no light reaches with the ambient color. */
static void fill_outside(int32_t y, const int32_t *x0, const int32_t *x1, uint32_t n)
{
    int32_t x = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (x0[i] > x) {
            gw_fill_rect(x, y, x0[i] - x, 1, ambient_color);
        }
        x = x1[i] > x ? x1[i] : x;
    }
    if (x < gw_width()) {
        gw_fill_rect(x, y, gw_width() - x, 1, ambient_color);
    }
}

void gw_light_apply(gw_handle mask)
{
    gw_set_origin(0, 0);
    if (soft(mask)) {
        gw_blend_multiply(255);
        gw_draw_canvas(mask, 0, 0);
        gw_blend_none();
        return;
    }
    gw_blend_none();
    int32_t x0[MAX_LIGHTS], x1[MAX_LIGHTS];
    for (int32_t y = 0; y < gw_height(); y++) {
        /* Even rows use the full radius and odd rows 3/4 of it: the ring at the edge of a light
         * darkens every other row */
        uint32_t n = lit_spans(y, (y & 1) ? 192 : 256, x0, x1);
        fill_outside(y, x0, x1, n);
    }
}
