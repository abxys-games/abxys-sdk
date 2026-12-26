/* CRC-32，用于存档、游戏包和固件镜像的校验。 */
#ifndef GW_CRC32_H
#define GW_CRC32_H

#include <stdint.h>

/* 从 crc（第一次传 0）继续累加 data 的 CRC-32，可以分段调用。 */
uint32_t gw_crc32_update(uint32_t crc, const void *data, uint32_t len);

#endif
