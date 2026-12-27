/* Deterministic math: 16.16 fixed-point numbers, angles and trigonometry, square roots, random numbers.
 * Results are bit-identical on the desktop and on the device. Games should use these functions and not the system math
 * library (gw validate checks this).
 * The rules are in docs/sdk-and-abi.md. */
#ifndef GW_MATH_H
#define GW_MATH_H

#include "gw_api.h"

GW_EXTERN_C_BEGIN

/* ---- 16.16 fixed-point numbers ---- */

#define GW_FX_ONE  65536
#define GW_FX_HALF 32768
/* Compile-time constant, e.g. GW_FX(1.5). Only for constants; at run time use gw_fx_from_int. */
#define GW_FX(x) ((gw_fixed)((x) * 65536.0))

static inline gw_fixed gw_fx_from_int(int32_t v) { return (gw_fixed)((uint32_t)v << 16); }
/* Rounds toward negative infinity. */
static inline int32_t gw_fx_floor(gw_fixed v) { return v >> 16; }
/* Rounds to the nearest integer; halves round up. */
static inline int32_t gw_fx_round(gw_fixed v) { return (v + GW_FX_HALF) >> 16; }
static inline gw_fixed gw_fx_mul(gw_fixed a, gw_fixed b) { return (gw_fixed)(((int64_t)a * b) >> 16); }
/* Returns 0 if b is 0. */
static inline gw_fixed gw_fx_div(gw_fixed a, gw_fixed b)
{
    return b == 0 ? 0 : (gw_fixed)(((int64_t)a * GW_FX_ONE) / b);
}
static inline gw_fixed gw_fx_abs(gw_fixed v) { return v < 0 ? -v : v; }

/* ---- Integer angles: a full turn is 4096 units, 0 points to +x, increasing counterclockwise (the mathematical
 * direction) ---- */

#define GW_ANGLE_FULL    4096
#define GW_ANGLE_HALF    2048
#define GW_ANGLE_QUARTER 1024

/* Return a 16.16 fixed-point number with an error of less than 2^-14. The angle can be any integer and is taken modulo
 * a full turn. */
gw_fixed gw_sin(int32_t angle);
gw_fixed gw_cos(int32_t angle);
/* Direction angle of the point (x, y), from 0 to 4095; x and y are any integers in the same unit (fixed-point numbers
 * work too). (0, 0) returns 0. */
int32_t gw_atan2(int32_t y, int32_t x);

/* ---- Square roots ---- */

/* Integer square root, rounded down. */
uint32_t gw_isqrt(uint32_t v);
/* Fixed-point square root; returns 0 for negative numbers. */
gw_fixed gw_fx_sqrt(gw_fixed v);

/* ---- Floating-point versions (radians): use only basic arithmetic, bit-identical on the desktop and on the device
 * ---- */

#define GW_PI 3.14159265358979f

float gw_sinf(float x);
float gw_cosf(float x);
float gw_atan2f(float y, float x);
/* The IEEE 754 square root is exactly rounded by definition, so both sides give the same result. Returns 0 for negative
 * numbers. */
float gw_sqrtf(float x);

/* ---- Random numbers: xoshiro128**, the same seed gives the same sequence on every platform ---- */

typedef struct gw_rng {
    uint32_t s[4];
} gw_rng;

void gw_rng_seed(gw_rng *rng, uint32_t seed);
uint32_t gw_rng_next(gw_rng *rng);
/* Evenly distributed integer from 0 to n-1; returns 0 if n is 0. */
uint32_t gw_rng_below(gw_rng *rng, uint32_t n);
/* Integer from lo to hi, both included; returns lo if hi < lo. */
int32_t gw_rng_range(gw_rng *rng, int32_t lo, int32_t hi);

GW_EXTERN_C_END

#endif
