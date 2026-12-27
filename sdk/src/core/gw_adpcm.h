/* IMA ADPCM decoding. The encoder is in tools/assets/adpcm.go; the step table and update rules must be
 * the same on both sides. */
#ifndef GW_ADPCM_H
#define GW_ADPCM_H

#include <stdint.h>

typedef struct gw_adpcm_state {
    int32_t predictor; /* the previous sample, -32768..32767 */
    int32_t index;     /* step index, 0..88 */
} gw_adpcm_state;

/* Decodes one 4-bit code, returns the new sample and updates the state. */
int16_t gw_adpcm_decode(gw_adpcm_state *s, uint8_t nibble);

#endif
