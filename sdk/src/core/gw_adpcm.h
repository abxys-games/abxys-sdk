/* IMA ADPCM 解码。编码器在 tools/assets/adpcm.go，两边的步长表和更新规则必须一致。 */
#ifndef GW_ADPCM_H
#define GW_ADPCM_H

#include <stdint.h>

typedef struct gw_adpcm_state {
    int32_t predictor; /* 上一个采样，-32768..32767 */
    int32_t index;     /* 步长索引，0..88 */
} gw_adpcm_state;

/* 解码一个 4 位码，返回新采样并更新状态。 */
int16_t gw_adpcm_decode(gw_adpcm_state *s, uint8_t nibble);

#endif
