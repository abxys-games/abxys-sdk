/* 工具库·光照（见 gw/kit/light.h）。两种做法：
 *   效果等级 2 以上、有遮罩画布：遮罩填环境光，灯光一圈圈加亮，最后整块乘到画面上（软边，暗处看得见变暗的场景）；
 *   否则：记下灯光，最后逐行把所有灯光圈外面涂成环境色（硬边，灯光边缘那一圈隔行涂，暗处看不见）。
 *   原因：整屏相乘在 G&W 上要用掉约 60% 的绘制预算，直接涂色只要约 20%，也不用占 150KB 的堆。 */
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
    /* 由外往里一圈圈加亮：越靠里叠的圈越多，所以越亮 */
    gw_set_target(mask);
    gw_set_origin(0, 0);
    gw_blend_add(64);
    for (int32_t i = 0; i < 4; i++) {
        gw_fill_circle(x, y, radius - radius * i / 4, color);
    }
    gw_blend_none();
    gw_set_target(0);
}

/* 第 y 行上被灯光照到的区间，scale 是半径的比例（256 是整个半径）；返回区间数，按左端排好。 */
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

/* 把这一行里没有被照到的部分涂成环境色。 */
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
        /* 偶数行按整个半径算，奇数行按 3/4 的半径：灯光边缘那一圈隔行变暗 */
        uint32_t n = lit_spans(y, (y & 1) ? 192 : 256, x0, x1);
        fill_outside(y, x0, x1, n);
    }
}
