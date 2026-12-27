/* CRC-32, used to check save data, game packages and firmware images. */
#ifndef GW_CRC32_H
#define GW_CRC32_H

#include <stdint.h>

/* Continues the CRC-32 of data from crc (pass 0 the first time); can be called piece by piece. */
uint32_t gw_crc32_update(uint32_t crc, const void *data, uint32_t len);

#endif
