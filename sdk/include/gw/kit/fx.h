/* Kit, effects: particles, screen shake, screen flash, transitions, popups, typewriter text.
 * Effects only draw and never change the state of the game: their random numbers come from sequences of their own (they
 * do not touch gw_random), and turning them on or off or changing their strength does not affect the state hash.
 * When the effect level (gw_effects()) is at least GW_EFFECTS_ENHANCED they do more by themselves: twice as many
 * particles, which glow, and popups fade out instead of blinking. */
#ifndef GW_KIT_FX_H
#define GW_KIT_FX_H

#include "../gw_api.h"
#include "../gw_math.h"

GW_EXTERN_C_BEGIN

/* ---- Particles ---- */

typedef struct gw_particle {
    gw_fixed x, y, vx, vy;       /* Position and velocity (pixels, 16.16) */
    gw_fixed gravity;            /* Added to vy every frame */
    uint16_t age, life;          /* Frames lived so far, and frames to live in total */
    gw_color color0, color1;     /* Colors at birth and at the end, interpolated by age in between */
    uint8_t size0, size1;        /* Sizes at birth and at the end (pixels, the side of a square) */
    uint8_t drag;                /* Every frame the velocity is multiplied by (256 - drag) / 256 */
    uint8_t glow;                /* Nonzero: drawn by brightening */
} gw_particle;

/* Parameters of one emission. For presets see gw_fx_* below; you can also fill in your own. */
typedef struct gw_emitter {
    uint16_t count;              /* How many to emit (doubled at effect level 2 and above) */
    uint16_t life_min, life_max; /* How many frames they live */
    gw_fixed speed_min, speed_max;
    int32_t angle, spread;       /* Direction (a full turn is 4096, 0 is right, 1024 is down) and spread angle (the full
                                  * width; 4096 is all around) */
    gw_fixed gravity;
    uint8_t drag;
    uint8_t size_start, size_end;
    uint8_t glow;                /* Nonzero: drawn by brightening at effect level 2 and above (sparks, explosions) */
    gw_color color_start, color_end;
    uint8_t random_color;        /* Nonzero: each particle takes one random color between color_start and color_end,
                                  * which does not change with age (confetti) */
    uint8_t radius;              /* Particles are born at random positions within this distance of the emission point */
    uint16_t reserved;
} gw_emitter;

extern const gw_emitter gw_fx_sparks;    /* Sparks: a small handful of bright yellow dots splashing upwards */
extern const gw_emitter gw_fx_explosion; /* Explosion: orange-red fragments bursting in all directions and slowly
                                          * darkening */
extern const gw_emitter gw_fx_dust;      /* Dust: a small puff of dust at the feet when landing or stopping suddenly */
extern const gw_emitter gw_fx_smoke;     /* Smoke: slowly rises, grows and darkens */
extern const gw_emitter gw_fx_confetti;  /* Confetti: many colors thrown upwards, then falling */

/* A group of particles. The game provides the storage (a static array); when it is full, new particles that do not fit
 * are not emitted. */
typedef struct gw_particles {
    gw_particle *items;
    uint16_t capacity, count;
    gw_rng rng;
} gw_particles;

void gw_particles_init(gw_particles *p, gw_particle *storage, uint32_t capacity, uint32_t seed);
/* Emit one batch described by e at (x, y) (pixels). */
void gw_particles_emit(gw_particles *p, const gw_emitter *e, int32_t x, int32_t y);
/* Once per frame: move, age, and remove those whose time is up. */
void gw_particles_step(gw_particles *p);
/* Draw them (affected by the drawing origin; at the end the blend mode is set back to overwriting). */
void gw_particles_draw(const gw_particles *p);
void gw_particles_clear(gw_particles *p);

/* ---- Screen shake and screen flash ---- */

typedef struct gw_shake {
    uint16_t frames, left;
    uint8_t strength;
    int8_t dx, dy;
    uint8_t reserved;
    gw_rng rng;
} gw_shake;

/* Shake for this many frames; the amplitude goes down linearly from strength pixels to 0. */
void gw_shake_start(gw_shake *s, uint32_t strength, uint32_t frames, uint32_t seed);
void gw_shake_step(gw_shake *s);
/* The offset in this frame, to add to the drawing origin: gw_set_origin(-camera_x + s.dx, -camera_y + s.dy). */
static inline int32_t gw_shake_x(const gw_shake *s) { return s->dx; }
static inline int32_t gw_shake_y(const gw_shake *s) { return s->dy; }

typedef struct gw_flash {
    uint16_t frames, left;
    gw_color color;
    uint8_t alpha;
    uint8_t reserved;
} gw_flash;

/* Flash the whole screen once: starts at opacity alpha (0-255) and fades to 0 in this many frames. White flash on a
 * hit, explosions. */
void gw_flash_start(gw_flash *f, gw_color color, uint32_t alpha, uint32_t frames);
void gw_flash_step(gw_flash *f);
/* Draw it on top of everything (sets the drawing origin back to (0, 0) and the blend mode back to overwriting). */
void gw_flash_draw(const gw_flash *f);

/* ---- Transitions: cover the screen, change the scene in the frame where it is fully covered, then uncover it ---- */

#define GW_TRANS_FADE 0u /* Fade out, then fade in */
#define GW_TRANS_WIPE 1u /* Wipe from left to right */
#define GW_TRANS_IRIS 2u /* A circle that closes, then opens */

typedef struct gw_transition {
    uint8_t kind, phase;         /* phase: 0 no transition, 1 covering, 2 uncovering */
    uint16_t frames, t;          /* Number of frames for covering and for uncovering (each), and the current frame of
                                  * this phase */
    gw_color color;
} gw_transition;

void gw_transition_start(gw_transition *t, uint32_t kind, uint32_t frames, gw_color color);
/* Once per frame. In the frame where it returns 1 the screen is fully covered: change the scene there. */
int gw_transition_step(gw_transition *t);
static inline int gw_transition_active(const gw_transition *t) { return t->phase != 0; }
/* Call it before drawing the scene: the places the transition will cover are not drawn, so the draw cost during a
 * transition is not a whole screen more than usual. gw_scenes_render already calls it. */
void gw_transition_clip(const gw_transition *t);
/* Draw it on top of everything (sets the drawing origin back to (0, 0), the blend mode back to overwriting and the clip
 * rectangle back to the whole screen). */
void gw_transition_draw(const gw_transition *t);

/* ---- Popups: scores and damage numbers that rise from where they appear and then vanish ---- */

#define GW_POPUPS 8

typedef struct gw_popup {
    int32_t x, y;
    uint16_t age, life;
    gw_color color;
    char text[14];
} gw_popup;

typedef struct gw_popups {
    gw_popup items[GW_POPUPS];
} gw_popups;

/* Show a line of text (at most 13 bytes) at (x, y); it rises 24 pixels in 40 frames, then vanishes. When all are in
 * use, the oldest one is replaced. */
void gw_popup_add(gw_popups *p, int32_t x, int32_t y, const char *text, gw_color color);
void gw_popups_step(gw_popups *p);
/* Draw them centered on x; they fade out in the last 12 frames (at effect level 1 they blink instead). */
void gw_popups_draw(const gw_popups *p, gw_handle font);

/* ---- Typewriter text: the text of a dialog box appears one character at a time ---- */

typedef struct gw_typewriter {
    const char *text;
    uint32_t shown;              /* Number of bytes shown so far (always at a character boundary) */
    uint16_t every, t;           /* One character every this many frames */
} gw_typewriter;

void gw_typewriter_start(gw_typewriter *w, const char *text, uint32_t frames_per_char);
/* Once per frame. Returns 1 if a visible character (not a space or a line break) appeared in this frame: play the
 * typing sound there. */
int gw_typewriter_step(gw_typewriter *w);
/* Show everything at once (when the player skips with A). */
void gw_typewriter_skip(gw_typewriter *w);
int gw_typewriter_done(const gw_typewriter *w);
/* Draw the part shown so far in a column of the given width (wrapped automatically, by the same rules as gw_text_box);
 * returns the height it took. Draws at most the first 255 bytes of the text. */
int32_t gw_typewriter_draw(const gw_typewriter *w, gw_handle font, int32_t x, int32_t y, int32_t width, gw_color color);

GW_EXTERN_C_END

#endif
