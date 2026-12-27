/* Implementation of gw_math.h. It only uses integers and basic IEEE 754 operations and does not call the system
 * math library; the tables are constants computed offline, so results on the desktop and the device are
 * identical bit for bit. */
#include "gw/gw_math.h"

/* A quarter period of sin: sin_table[i] = round(sin(i*pi/512) * 65536), i = 0..256. */
static const int32_t sin_table[257] = {
    0, 402, 804, 1206, 1608, 2010, 2412, 2814, 3216, 3617,
    4019, 4420, 4821, 5222, 5623, 6023, 6424, 6824, 7224, 7623,
    8022, 8421, 8820, 9218, 9616, 10014, 10411, 10808, 11204, 11600,
    11996, 12391, 12785, 13180, 13573, 13966, 14359, 14751, 15143, 15534,
    15924, 16314, 16703, 17091, 17479, 17867, 18253, 18639, 19024, 19409,
    19792, 20175, 20557, 20939, 21320, 21699, 22078, 22457, 22834, 23210,
    23586, 23961, 24335, 24708, 25080, 25451, 25821, 26190, 26558, 26925,
    27291, 27656, 28020, 28383, 28745, 29106, 29466, 29824, 30182, 30538,
    30893, 31248, 31600, 31952, 32303, 32652, 33000, 33347, 33692, 34037,
    34380, 34721, 35062, 35401, 35738, 36075, 36410, 36744, 37076, 37407,
    37736, 38064, 38391, 38716, 39040, 39362, 39683, 40002, 40320, 40636,
    40951, 41264, 41576, 41886, 42194, 42501, 42806, 43110, 43412, 43713,
    44011, 44308, 44604, 44898, 45190, 45480, 45769, 46056, 46341, 46624,
    46906, 47186, 47464, 47741, 48015, 48288, 48559, 48828, 49095, 49361,
    49624, 49886, 50146, 50404, 50660, 50914, 51166, 51417, 51665, 51911,
    52156, 52398, 52639, 52878, 53114, 53349, 53581, 53812, 54040, 54267,
    54491, 54714, 54934, 55152, 55368, 55582, 55794, 56004, 56212, 56418,
    56621, 56823, 57022, 57219, 57414, 57607, 57798, 57986, 58172, 58356,
    58538, 58718, 58896, 59071, 59244, 59415, 59583, 59750, 59914, 60075,
    60235, 60392, 60547, 60700, 60851, 60999, 61145, 61288, 61429, 61568,
    61705, 61839, 61971, 62101, 62228, 62353, 62476, 62596, 62714, 62830,
    62943, 63054, 63162, 63268, 63372, 63473, 63572, 63668, 63763, 63854,
    63944, 64031, 64115, 64197, 64277, 64354, 64429, 64501, 64571, 64639,
    64704, 64766, 64827, 64884, 64940, 64993, 65043, 65091, 65137, 65180,
    65220, 65259, 65294, 65328, 65358, 65387, 65413, 65436, 65457, 65476,
    65492, 65505, 65516, 65525, 65531, 65535, 65536,
};

/* atan on [0, 1]: atan_table[i] = round(atan(i/256) * 4096/(2*pi) * 64), in 1/64 of an angle unit. */
static const uint16_t atan_table[257] = {
    0, 163, 326, 489, 652, 815, 978, 1141, 1303, 1466, 1629, 1792,
    1954, 2117, 2279, 2442, 2604, 2767, 2929, 3091, 3253, 3415, 3577, 3738,
    3900, 4061, 4223, 4384, 4545, 4706, 4867, 5028, 5188, 5349, 5509, 5669,
    5829, 5989, 6148, 6308, 6467, 6626, 6784, 6943, 7101, 7260, 7418, 7575,
    7733, 7890, 8047, 8204, 8361, 8517, 8673, 8829, 8985, 9140, 9296, 9450,
    9605, 9759, 9914, 10067, 10221, 10374, 10527, 10680, 10832, 10984, 11136, 11287,
    11439, 11590, 11740, 11890, 12040, 12190, 12339, 12488, 12637, 12785, 12933, 13081,
    13228, 13375, 13522, 13668, 13814, 13959, 14105, 14249, 14394, 14538, 14682, 14825,
    14968, 15111, 15253, 15395, 15537, 15678, 15819, 15960, 16100, 16239, 16379, 16518,
    16656, 16794, 16932, 17069, 17206, 17343, 17479, 17615, 17750, 17885, 18020, 18154,
    18288, 18421, 18554, 18687, 18819, 18951, 19083, 19213, 19344, 19474, 19604, 19733,
    19862, 19991, 20119, 20247, 20374, 20501, 20627, 20753, 20879, 21004, 21129, 21254,
    21378, 21501, 21624, 21747, 21870, 21992, 22113, 22234, 22355, 22475, 22595, 22714,
    22834, 22952, 23070, 23188, 23306, 23423, 23539, 23655, 23771, 23886, 24001, 24116,
    24230, 24344, 24457, 24570, 24682, 24795, 24906, 25017, 25128, 25239, 25349, 25459,
    25568, 25677, 25785, 25893, 26001, 26108, 26215, 26321, 26427, 26533, 26638, 26743,
    26848, 26952, 27056, 27159, 27262, 27364, 27467, 27568, 27670, 27771, 27871, 27972,
    28072, 28171, 28270, 28369, 28467, 28565, 28663, 28760, 28857, 28953, 29050, 29145,
    29241, 29336, 29430, 29525, 29619, 29712, 29805, 29898, 29991, 30083, 30175, 30266,
    30357, 30448, 30538, 30628, 30718, 30807, 30896, 30985, 31073, 31161, 31248, 31336,
    31423, 31509, 31595, 31681, 31767, 31852, 31937, 32022, 32106, 32190, 32273, 32357,
    32439, 32522, 32604, 32686, 32768,
};

/* ---- Integer trigonometry ---- */

gw_fixed gw_sin(int32_t angle)
{
    uint32_t a = (uint32_t)angle & (GW_ANGLE_FULL - 1);
    uint32_t quadrant = a >> 10;
    uint32_t r = a & (GW_ANGLE_QUARTER - 1);
    if (quadrant & 1u) {
        r = GW_ANGLE_QUARTER - r;
    }
    uint32_t i = r >> 2, frac = r & 3u;
    int32_t v = sin_table[i];
    if (frac != 0) {
        v += (sin_table[i + 1] - v) * (int32_t)frac / 4;
    }
    return quadrant >= 2 ? -v : v;
}

gw_fixed gw_cos(int32_t angle)
{
    return gw_sin((int32_t)((uint32_t)angle + GW_ANGLE_QUARTER));
}

/* atan(num/den) for 0 <= num <= den, in 1/64 of an angle unit. */
static uint32_t atan_ratio(uint32_t num, uint32_t den)
{
    uint32_t t = (uint32_t)(((uint64_t)num << 16) / den); /* 0..65536 */
    uint32_t i = t >> 8, frac = t & 0xFFu;
    uint32_t v = atan_table[i];
    if (frac != 0) {
        v += ((atan_table[i + 1] - v) * frac) >> 8;
    }
    return v;
}

int32_t gw_atan2(int32_t y, int32_t x)
{
    if (x == 0 && y == 0) {
        return 0;
    }
    uint32_t ax = x < 0 ? 0u - (uint32_t)x : (uint32_t)x;
    uint32_t ay = y < 0 ? 0u - (uint32_t)y : (uint32_t)y;
    uint32_t a = ay <= ax ? atan_ratio(ay, ax) : GW_ANGLE_QUARTER * 64u - atan_ratio(ax, ay);
    if (x < 0) {
        a = GW_ANGLE_HALF * 64u - a;
    }
    if (y < 0) {
        a = GW_ANGLE_FULL * 64u - a;
    }
    return (int32_t)(((a + 32u) >> 6) & (GW_ANGLE_FULL - 1));
}

/* ---- Square root ---- */

uint32_t gw_isqrt(uint32_t v)
{
    uint32_t res = 0, bit = 1u << 30;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

gw_fixed gw_fx_sqrt(gw_fixed v)
{
    if (v <= 0) {
        return 0;
    }
    uint64_t n = (uint64_t)(uint32_t)v << 16, res = 0, bit = (uint64_t)1 << 62;
    while (bit > n) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (gw_fixed)res;
}

/* ---- Floating-point versions ----
 * Every step is a basic IEEE 754 single-precision operation, and -ffp-contract=off keeps the compiler from fusing
 * multiply and add, so results on the desktop (SSE) and the device (FPv5) are the same. */

/* sin for |x| <= pi/2: Taylor series up to x^11, error below 1e-7. */
static float sin_poly(float x)
{
    float x2 = x * x;
    float p = -2.5052108e-8f;
    p = p * x2 + 2.7557319e-6f;
    p = p * x2 - 1.9841270e-4f;
    p = p * x2 + 8.3333333e-3f;
    p = p * x2 - 1.6666667e-1f;
    return x + x * x2 * p;
}

/* Reduces x to [-pi, pi]. Beyond +/-1e6 single precision can no longer represent a position within a
 * turn, so it returns 0. */
static float reduce(float x)
{
    if (!(x > -1.0e6f && x < 1.0e6f)) {
        return 0.0f;
    }
    float k = x * 0.15915494f; /* 1/(2*pi) */
    int32_t n = (int32_t)(k + (k >= 0.0f ? 0.5f : -0.5f));
    /* 2*pi is split into two parts, so the subtraction loses less precision. */
    return (x - (float)n * 6.28125f) - (float)n * 1.9353072e-3f;
}

float gw_sinf(float x)
{
    float r = reduce(x);
    if (r > 1.5707964f) {
        r = 3.1415927f - r;
    } else if (r < -1.5707964f) {
        r = -3.1415927f - r;
    }
    return sin_poly(r);
}

float gw_cosf(float x)
{
    float r = reduce(x);
    /* cos(r) = sin(pi/2 - |r|), with the argument in [-pi/2, pi/2]. */
    return sin_poly(1.5707964f - (r < 0.0f ? -r : r));
}

/* atan for |t| <= tan(pi/8): Taylor series up to t^15. */
static float atan_poly(float t)
{
    float t2 = t * t;
    float p = -1.0f / 15.0f;
    p = p * t2 + 1.0f / 13.0f;
    p = p * t2 - 1.0f / 11.0f;
    p = p * t2 + 1.0f / 9.0f;
    p = p * t2 - 1.0f / 7.0f;
    p = p * t2 + 1.0f / 5.0f;
    p = p * t2 - 1.0f / 3.0f;
    return t + t * t2 * p;
}

/* atan for 0 <= z <= 1. */
static float atan_unit(float z)
{
    if (z > 0.41421356f) {
        return 0.78539816f + atan_poly((z - 1.0f) / (z + 1.0f));
    }
    return atan_poly(z);
}

float gw_atan2f(float y, float x)
{
    float ax = x < 0.0f ? -x : x;
    float ay = y < 0.0f ? -y : y;
    if (ax == 0.0f && ay == 0.0f) {
        return 0.0f;
    }
    float a = ay <= ax ? atan_unit(ay / ax) : 1.5707964f - atan_unit(ax / ay);
    if (x < 0.0f) {
        a = 3.1415927f - a;
    }
    return y < 0.0f ? -a : a;
}

float gw_sqrtf(float x)
{
    if (!(x > 0.0f)) {
        return 0.0f;
    }
    return __builtin_sqrtf(x);
}

/* ---- Random numbers ---- */

static uint32_t rotl(uint32_t x, int k)
{
    return (x << k) | (x >> (32 - k));
}

/* Expands one seed into four state words with the mixing function of MurmurHash3. */
static uint32_t mix(uint32_t *z)
{
    uint32_t v = (*z += 0x9E3779B9u);
    v = (v ^ (v >> 16)) * 0x85EBCA6Bu;
    v = (v ^ (v >> 13)) * 0xC2B2AE35u;
    return v ^ (v >> 16);
}

void gw_rng_seed(gw_rng *rng, uint32_t seed)
{
    uint32_t z = seed;
    for (int i = 0; i < 4; i++) {
        rng->s[i] = mix(&z);
    }
    if ((rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]) == 0) {
        rng->s[0] = 1;
    }
}

uint32_t gw_rng_next(gw_rng *rng)
{
    uint32_t *s = rng->s;
    uint32_t result = rotl(s[1] * 5u, 7) * 9u;
    uint32_t t = s[1] << 9;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 11);
    return result;
}

uint32_t gw_rng_below(gw_rng *rng, uint32_t n)
{
    return (uint32_t)(((uint64_t)gw_rng_next(rng) * n) >> 32);
}

int32_t gw_rng_range(gw_rng *rng, int32_t lo, int32_t hi)
{
    if (hi < lo) {
        return lo;
    }
    uint32_t span = (uint32_t)hi - (uint32_t)lo + 1u;
    if (span == 0) { /* lo..hi covers the whole int32 range */
        return (int32_t)gw_rng_next(rng);
    }
    return (int32_t)((uint32_t)lo + gw_rng_below(rng, span));
}
