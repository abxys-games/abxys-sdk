/* 断电安全的存档：每个存档槽有 A、B 两份，每份是“文件头 + 数据”，文件头带序号和 CRC。
 * 写入时覆盖较旧（或损坏）的那一份，读取时选序号最大且校验通过的那一份，
 * 所以写到一半断电，最多丢掉这一次写入，上一次的存档仍然完好。
 * Host Runtime 和固件共用，存储后端由调用者提供。 */
#ifndef GW_SAVE_H
#define GW_SAVE_H

#include <stdint.h>

#define GW_SAVE_MAGIC 0x56535747u /* "GWSV" */
#define GW_SAVE_MAX   (64u * 1024u)

typedef struct gw_save_header {
    uint32_t magic;
    uint32_t seq;   /* 每写一次加一 */
    uint32_t len;   /* 数据字节数 */
    uint32_t crc;   /* 数据的 CRC-32 */
} gw_save_header;

/* 存储后端。copy 是 0（A）或 1（B）。
 * read：从 off 读 len 字节，返回读到的字节数；这一份不存在时返回负数。
 * write：从 off 写 len 字节，off 为 0 时可以先清空这一份（桌面这样做），也可以原地覆盖（设备）；
 * 返回写入的字节数，出错返回负数。 */
typedef struct gw_save_io {
    void *ctx;
    int32_t (*read)(void *ctx, uint32_t copy, uint32_t off, void *buf, uint32_t len);
    int32_t (*write)(void *ctx, uint32_t copy, uint32_t off, const void *buf, uint32_t len);
} gw_save_io;

/* 读出最新的有效存档，最多 len 字节；返回存档的字节数（可能大于 len），没有有效存档时返回 -1。 */
int32_t gw_save_load(const gw_save_io *io, void *buf, uint32_t len);
/* 写入新存档，返回 len；len 超过 GW_SAVE_MAX 或写入失败时返回 -1。 */
int32_t gw_save_store(const gw_save_io *io, const void *buf, uint32_t len);

#endif
