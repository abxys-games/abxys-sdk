/* Kit: animation and easing (see gw/kit/anim.h). */
#include "gw/gw.h"

uint32_t gw_anim_frame(uint32_t first, uint32_t count, uint32_t ticks, uint32_t t, int loop)
{
    if (count == 0 || ticks == 0) {
        return first;
    }
    uint32_t i = t / ticks;
    if (loop) {
        i %= count;
    } else if (i >= count) {
        i = count - 1u;
    }
    return first + i;
}

void gw_anim_play(gw_anim *a, uint32_t first, uint32_t count, uint32_t ticks, int loop)
{
    if (a->playing && a->first == first && a->count == count && a->ticks == ticks && a->loop == (loop != 0)) {
        return;
    }
    a->first = (uint16_t)first;
    a->count = (uint16_t)count;
    a->ticks = (uint16_t)ticks;
    a->loop = loop != 0;
    a->playing = 1;
    a->t = 0;
}

void gw_anim_step(gw_anim *a)
{
    if (a->playing && a->t < UINT32_MAX) {
        a->t++;
    }
}

uint32_t gw_anim_now(const gw_anim *a)
{
    return gw_anim_frame(a->first, a->count, a->ticks, a->t, a->loop);
}

int gw_anim_done(const gw_anim *a)
{
    return a->playing && !a->loop && (uint64_t)a->t >= (uint64_t)a->count * a->ticks;
}

/* 2^(-x), x is a non-negative 16.16 number: the integer part is a shift; the fractional part uses a table of
 * 2^(-j/16) with linear interpolation. */
static gw_fixed pow2_neg(gw_fixed x)
{
    static const uint16_t table[17] = {65535, 62757, 60097, 57549, 55109, 52773, 50535, 48393, 46341,
                                       44376, 42495, 40693, 38968, 37316, 35734, 34219, 32768};
    uint32_t whole = (uint32_t)x >> 16, frac = (uint32_t)x & 0xFFFFu;
    if (whole >= 16) {
        return 0;
    }
    uint32_t j = frac >> 12, f = frac & 0xFFFu;
    uint32_t v = table[j] - (((uint32_t)(table[j] - table[j + 1]) * f) >> 12);
    return (gw_fixed)(v >> whole);
}

static gw_fixed bounce(gw_fixed t)
{
    /* The standard four parabolas: n1 = 7.5625; the segments are divided at 1/2.75, 2/2.75 and 2.5/2.75. */
    const gw_fixed n1 = GW_FX(7.5625);
    if (t < GW_FX(1 / 2.75)) {
        return gw_fx_mul(n1, gw_fx_mul(t, t));
    }
    if (t < GW_FX(2 / 2.75)) {
        t -= GW_FX(1.5 / 2.75);
        return gw_fx_mul(n1, gw_fx_mul(t, t)) + GW_FX(0.75);
    }
    if (t < GW_FX(2.5 / 2.75)) {
        t -= GW_FX(2.25 / 2.75);
        return gw_fx_mul(n1, gw_fx_mul(t, t)) + GW_FX(0.9375);
    }
    t -= GW_FX(2.625 / 2.75);
    return gw_fx_mul(n1, gw_fx_mul(t, t)) + GW_FX(0.984375);
}

gw_fixed gw_ease(uint32_t kind, gw_fixed t)
{
    if (t <= 0) {
        return 0;
    }
    if (t >= GW_FX_ONE) {
        return GW_FX_ONE;
    }
    gw_fixed u = GW_FX_ONE - t;
    switch (kind) {
    case GW_EASE_IN:
        return gw_fx_mul(t, t);
    case GW_EASE_OUT:
        return GW_FX_ONE - gw_fx_mul(u, u);
    case GW_EASE_IN_OUT:
        return t < GW_FX_HALF ? 2 * gw_fx_mul(t, t) : GW_FX_ONE - 2 * gw_fx_mul(u, u);
    case GW_EASE_OUT_CUBIC:
        return GW_FX_ONE - gw_fx_mul(u, gw_fx_mul(u, u));
    case GW_EASE_OUT_BACK: {
        /* 1 + c3*(t - 1)^3 + c1*(t - 1)^2, c1 = 1.70158, c3 = c1 + 1 */
        gw_fixed u2 = gw_fx_mul(u, u);
        return GW_FX_ONE - gw_fx_mul(GW_FX(2.70158), gw_fx_mul(u2, u)) + gw_fx_mul(GW_FX(1.70158), u2);
    }
    case GW_EASE_OUT_BOUNCE:
        return bounce(t);
    case GW_EASE_OUT_ELASTIC:
        /* 2^(-10t) * sin((10t - 0.75) * 2*pi/3) + 1; with 4096 angle units per turn, the angle is
         * (10t - 0.75) * 4096/3 */
        return gw_fx_mul(pow2_neg(10 * t), gw_sin((int32_t)(((int64_t)(10 * t - GW_FX(0.75)) * 4096 / 3) >> 16))) + GW_FX_ONE;
    default:
        return t;
    }
}

int32_t gw_lerp(int32_t a, int32_t b, gw_fixed t)
{
    return (int32_t)(a + ((((int64_t)b - a) * t) >> 16));
}

int32_t gw_tween(int32_t from, int32_t to, uint32_t t, uint32_t duration, uint32_t kind)
{
    if (duration == 0 || t >= duration) {
        return to;
    }
    return gw_lerp(from, to, gw_ease(kind, (gw_fixed)(((uint64_t)t << 16) / duration)));
}

int32_t gw_approach(int32_t value, int32_t target, int32_t step)
{
    if (step < 0) {
        step = -step;
    }
    if (value < target) {
        return (int64_t)value + step >= target ? target : value + step;
    }
    return (int64_t)value - step <= target ? target : value - step;
}
