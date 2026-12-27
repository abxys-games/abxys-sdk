/* Kit: effects (see gw/kit/fx.h). */
#include "gw/gw.h"

/* ---- Presets ---- */

/* Order of the fields: count, life (shortest, longest), speed (lowest, highest), direction, spread, gravity, drag,
 * size (start, end), glow, color (start, end), random color, spawn range, reserved. */
const gw_emitter gw_fx_sparks    = {10, 12, 24, GW_FX(1), GW_FX(3), 3072, 1600, GW_FX(0.15), 8, 2, 1, 1, GW_RGB(255, 255, 160), GW_RGB(255, 120, 0), 0, 2, 0};
const gw_emitter gw_fx_explosion = {24, 20, 40, GW_FX(0.5), GW_FX(3.5), 0, 4096, GW_FX(0.05), 16, 4, 1, 1, GW_RGB(255, 230, 120), GW_RGB(120, 20, 0), 0, 4, 0};
const gw_emitter gw_fx_dust      = {6, 10, 18, GW_FX(0.3), GW_FX(1), 3072, 2400, 0, 24, 2, 3, 0, GW_RGB(200, 190, 170), GW_RGB(110, 100, 90), 0, 3, 0};
const gw_emitter gw_fx_smoke     = {8, 30, 50, GW_FX(0.2), GW_FX(0.6), 3072, 900, GW_FX(-0.01), 6, 2, 6, 0, GW_RGB(150, 150, 150), GW_RGB(60, 60, 70), 0, 3, 0};
const gw_emitter gw_fx_confetti  = {20, 40, 70, GW_FX(1.5), GW_FX(3.5), 3072, 1400, GW_FX(0.12), 10, 2, 2, 0, GW_RGB(255, 60, 60), GW_RGB(60, 120, 255), 1, 2, 0};

/* ---- Particles ---- */

void gw_particles_init(gw_particles *p, gw_particle *storage, uint32_t capacity, uint32_t seed)
{
    p->items = storage;
    p->capacity = (uint16_t)(capacity > 0xFFFFu ? 0xFFFFu : capacity);
    p->count = 0;
    gw_rng_seed(&p->rng, seed);
}

void gw_particles_clear(gw_particles *p)
{
    p->count = 0;
}

/* Interpolates two colors by t (0..256), one 8-bit component at a time. */
static gw_color mix_color(gw_color a, gw_color b, int32_t t)
{
    gw_color out = 0;
    for (uint32_t shift = 0; shift < 24u; shift += 8u) {
        int32_t x = (int32_t)((a >> shift) & 255u), y = (int32_t)((b >> shift) & 255u);
        out |= (gw_color)(x + ((y - x) * t >> 8)) << shift;
    }
    return out;
}

void gw_particles_emit(gw_particles *p, const gw_emitter *e, int32_t x, int32_t y)
{
    uint32_t n = e->count;
    if (gw_effects() >= GW_EFFECTS_ENHANCED) {
        n *= 2;
    }
    int glow = e->glow && gw_effects() >= GW_EFFECTS_ENHANCED;
    for (uint32_t i = 0; i < n && p->count < p->capacity; i++) {
        gw_particle *q = &p->items[p->count++];
        int32_t a = e->angle + gw_rng_range(&p->rng, -e->spread / 2, e->spread / 2);
        gw_fixed speed = gw_rng_range(&p->rng, e->speed_min, e->speed_max);
        int32_t ox = e->radius ? gw_rng_range(&p->rng, -e->radius, e->radius) : 0;
        int32_t oy = e->radius ? gw_rng_range(&p->rng, -e->radius, e->radius) : 0;
        q->x = gw_fx_from_int(x + ox);
        q->y = gw_fx_from_int(y + oy);
        q->vx = gw_fx_mul(gw_cos(a), speed);
        q->vy = gw_fx_mul(gw_sin(a), speed);
        q->gravity = e->gravity;
        q->age = 0;
        q->life = (uint16_t)gw_rng_range(&p->rng, e->life_min, e->life_max > e->life_min ? e->life_max : e->life_min);
        if (q->life == 0) {
            q->life = 1;
        }
        if (e->random_color) {
            q->color0 = q->color1 = mix_color(e->color_start, e->color_end, gw_rng_range(&p->rng, 0, 256));
        } else {
            q->color0 = e->color_start;
            q->color1 = e->color_end;
        }
        q->size0 = e->size_start;
        q->size1 = e->size_end;
        q->drag = e->drag;
        q->glow = (uint8_t)glow;
    }
}

void gw_particles_step(gw_particles *p)
{
    for (uint32_t i = 0; i < p->count;) {
        gw_particle *q = &p->items[i];
        if (++q->age >= q->life) {
            *q = p->items[--p->count]; /* fill the gap with the last one; the order does not matter */
            continue;
        }
        q->vy += q->gravity;
        q->vx = (gw_fixed)(((int64_t)q->vx * (256 - q->drag)) >> 8);
        q->vy = (gw_fixed)(((int64_t)q->vy * (256 - q->drag)) >> 8);
        q->x += q->vx;
        q->y += q->vy;
        i++;
    }
}

void gw_particles_draw(const gw_particles *p)
{
    for (int pass = 0; pass < 2; pass++) { /* first the particles that do not glow, then the glowing ones
                                            * with additive blending */
        if (pass == 1) {
            gw_blend_add(220);
        }
        for (uint32_t i = 0; i < p->count; i++) {
            const gw_particle *q = &p->items[i];
            if ((q->glow != 0) != pass) {
                continue;
            }
            int32_t t = (int32_t)(q->age * 256u / q->life);
            int32_t size = q->size0 + (((int32_t)q->size1 - q->size0) * t >> 8);
            if (size < 1) {
                size = 1;
            }
            gw_color c = mix_color(q->color0, q->color1, t);
            gw_fill_rect(gw_fx_floor(q->x) - size / 2, gw_fx_floor(q->y) - size / 2, size, size, c);
        }
    }
    gw_blend_none();
}

/* ---- Screen shake and flash ---- */

void gw_shake_start(gw_shake *s, uint32_t strength, uint32_t frames, uint32_t seed)
{
    s->strength = (uint8_t)(strength > 64 ? 64 : strength);
    s->frames = s->left = (uint16_t)(frames > 0xFFFFu ? 0xFFFFu : frames);
    s->dx = s->dy = 0;
    gw_rng_seed(&s->rng, seed);
}

void gw_shake_step(gw_shake *s)
{
    if (s->left == 0) {
        s->dx = s->dy = 0;
        return;
    }
    int32_t amp = (int32_t)((uint32_t)s->strength * s->left / s->frames);
    s->dx = (int8_t)gw_rng_range(&s->rng, -amp, amp);
    s->dy = (int8_t)gw_rng_range(&s->rng, -amp, amp);
    s->left--;
}

void gw_flash_start(gw_flash *f, gw_color color, uint32_t alpha, uint32_t frames)
{
    f->color = color;
    f->alpha = (uint8_t)(alpha > 255 ? 255 : alpha);
    f->frames = f->left = (uint16_t)(frames > 0xFFFFu ? 0xFFFFu : frames);
}

void gw_flash_step(gw_flash *f)
{
    if (f->left > 0) {
        f->left--;
    }
}

void gw_flash_draw(const gw_flash *f)
{
    if (f->left == 0) {
        return;
    }
    gw_set_origin(0, 0);
    gw_blend_alpha((uint32_t)f->alpha * f->left / f->frames);
    gw_fill_rect(0, 0, gw_width(), gw_height(), f->color);
    gw_blend_none();
}

/* ---- Transitions ---- */

void gw_transition_start(gw_transition *t, uint32_t kind, uint32_t frames, gw_color color)
{
    t->kind = (uint8_t)kind;
    t->phase = 1;
    t->frames = (uint16_t)(frames == 0 ? 1u : frames > 0xFFFFu ? 0xFFFFu : frames);
    t->t = 0;
    t->color = color;
}

int gw_transition_step(gw_transition *t)
{
    if (t->phase == 0) {
        return 0;
    }
    if (++t->t < t->frames) {
        return 0;
    }
    t->t = 0;
    if (t->phase == 1) {
        t->phase = 2;
        return 1;
    }
    t->phase = 0;
    return 0;
}

/* How much is covered, 0..256: from 0 to 256 while covering, from 256 back to 0 while uncovering */
static int32_t covered(const gw_transition *t)
{
    int32_t c = (int32_t)(t->t * 256u / t->frames);
    if (t->phase == 2) {
        return 256 - c;
    }
    return t->t == 0 && t->frames > 1 ? 0 : c;
}

/* The radius of the circle in the iris transition */
static int32_t iris_radius(int32_t w, int32_t h, int32_t c)
{
    int32_t full = gw_isqrt((uint32_t)(w * w + h * h)) / 2 + 1;
    return full - full * c / 256;
}

void gw_transition_clip(const gw_transition *t)
{
    if (t->phase == 0) {
        return;
    }
    const int32_t w = gw_width(), h = gw_height(), c = covered(t);
    if (c >= 256) {
        gw_set_clip(0, 0, 0, 0);
    } else if (t->kind == GW_TRANS_WIPE) {
        int32_t x = w * c / 256;
        gw_set_clip(x, 0, w - x, h);
    } else if (t->kind == GW_TRANS_IRIS) {
        int32_t r = iris_radius(w, h, c);
        gw_set_clip(w / 2 - r, h / 2 - r, 2 * r, 2 * r + 1);
    }
}

void gw_transition_draw(const gw_transition *t)
{
    if (t->phase == 0) {
        return;
    }
    const int32_t w = gw_width(), h = gw_height(), c = covered(t);
    gw_set_origin(0, 0);
    gw_reset_clip();
    switch (t->kind) {
    case GW_TRANS_WIPE:
        gw_fill_rect(0, 0, w * c / 256, h, t->color);
        break;
    case GW_TRANS_IRIS: {
        /* Fill everything outside the circle: a left and a right part in every row */
        int32_t r = iris_radius(w, h, c);
        for (int32_t y = 0; y < h; y++) {
            int32_t dy = y - h / 2, half = dy * dy <= r * r ? (int32_t)gw_isqrt((uint32_t)(r * r - dy * dy)) : -1;
            if (half < 0) {
                gw_fill_rect(0, y, w, 1, t->color);
            } else {
                gw_fill_rect(0, y, w / 2 - half, 1, t->color);
                gw_fill_rect(w / 2 + half, y, w - (w / 2 + half), 1, t->color);
            }
        }
        break;
    }
    default:
        if (c >= 256) {
            gw_fill_rect(0, 0, w, h, t->color);
        } else if (c > 0) {
            gw_blend_alpha((uint32_t)c);
            gw_fill_rect(0, 0, w, h, t->color);
            gw_blend_none();
        }
        break;
    }
}

/* ---- Floating text ---- */

void gw_popup_add(gw_popups *p, int32_t x, int32_t y, const char *text, gw_color color)
{
    gw_popup *slot = &p->items[0];
    for (uint32_t i = 0; i < GW_POPUPS; i++) {
        gw_popup *q = &p->items[i];
        if (q->life == 0 || q->age >= q->life) {
            slot = q;
            break;
        }
        if (q->age > slot->age) {
            slot = q; /* all in use: replace the oldest */
        }
    }
    slot->x = x;
    slot->y = y;
    slot->age = 0;
    slot->life = 40;
    slot->color = color;
    uint32_t n = 0;
    for (; text != NULL && text[n] != '\0' && n < sizeof(slot->text) - 1u; n++) {
        slot->text[n] = text[n];
    }
    slot->text[n] = '\0';
}

void gw_popups_step(gw_popups *p)
{
    for (uint32_t i = 0; i < GW_POPUPS; i++) {
        if (p->items[i].age < p->items[i].life) {
            p->items[i].age++;
        }
    }
}

void gw_popups_draw(const gw_popups *p, gw_handle font)
{
    int enhanced = gw_effects() >= GW_EFFECTS_ENHANCED;
    for (uint32_t i = 0; i < GW_POPUPS; i++) {
        const gw_popup *q = &p->items[i];
        if (q->age >= q->life) {
            continue;
        }
        int32_t rise = gw_tween(0, 24, q->age, q->life, GW_EASE_OUT);
        uint32_t left = (uint32_t)(q->life - q->age);
        if (left <= 12) {
            if (enhanced) {
                gw_blend_alpha(left * 255u / 12u);
            } else if (left & 2u) {
                continue; /* blinking */
            }
        }
        gw_text_aligned(font, q->x, q->y - rise, GW_ALIGN_CENTER, q->text, q->color);
        gw_blend_none();
    }
}

/* ---- Typewriter text ---- */

void gw_typewriter_start(gw_typewriter *w, const char *text, uint32_t frames_per_char)
{
    w->text = text != NULL ? text : "";
    w->shown = 0;
    w->every = (uint16_t)(frames_per_char == 0 ? 1u : frames_per_char);
    w->t = 0;
}

int gw_typewriter_done(const gw_typewriter *w)
{
    return w->text[w->shown] == '\0';
}

void gw_typewriter_skip(gw_typewriter *w)
{
    while (w->text[w->shown] != '\0') {
        w->shown++;
    }
}

int gw_typewriter_step(gw_typewriter *w)
{
    if (gw_typewriter_done(w) || ++w->t < w->every) {
        return 0;
    }
    w->t = 0;
    /* Show one more character: skip all of its UTF-8 bytes */
    char c = w->text[w->shown++];
    while (((uint8_t)w->text[w->shown] & 0xC0u) == 0x80u) {
        w->shown++;
    }
    return c != ' ' && c != '\n';
}

int32_t gw_typewriter_draw(const gw_typewriter *w, gw_handle font, int32_t x, int32_t y, int32_t width, gw_color color)
{
    char buf[256];
    uint32_t n = w->shown < sizeof(buf) - 1u ? w->shown : (uint32_t)sizeof(buf) - 1u;
    for (uint32_t i = 0; i < n; i++) {
        buf[i] = w->text[i];
    }
    buf[n] = '\0';
    return gw_text_box(font, x, y, width, GW_ALIGN_LEFT, buf, color);
}
