#include "gw_adpcm.h"

/* The standard IMA ADPCM step table and index adjustment table. */
static const int16_t step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
    449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
};

static const int8_t index_table[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

int16_t gw_adpcm_decode(gw_adpcm_state *s, uint8_t nibble)
{
    int32_t step = step_table[s->index];
    int32_t diff = step >> 3;
    if (nibble & 1u) {
        diff += step >> 2;
    }
    if (nibble & 2u) {
        diff += step >> 1;
    }
    if (nibble & 4u) {
        diff += step;
    }
    int32_t p = s->predictor + ((nibble & 8u) ? -diff : diff);
    if (p > 32767) {
        p = 32767;
    } else if (p < -32768) {
        p = -32768;
    }
    s->predictor = p;
    int32_t i = s->index + index_table[nibble & 7u];
    s->index = i < 0 ? 0 : i > 88 ? 88 : i;
    return (int16_t)p;
}
