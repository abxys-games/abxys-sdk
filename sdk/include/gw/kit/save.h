/* 工具库·带版本号的存档：存档的结构体以 gw_save_tag 开头，读的时候核对版本，旧版本的存档交给游戏的升级函数改成新的。
 *     typedef struct save { gw_save_tag tag; int32_t best; uint8_t sound; } save;   // 版本 2 加了 sound
 *     static int upgrade(void *data, uint32_t size, uint32_t from) { if (from == 1) ((save *)data)->sound = 1; return 0; }
 *     static save s;
 *     if (gw_save_read(0, &s, sizeof(s), 2, upgrade) <= 0) { 用默认值 }
 *     gw_save_write(0, &s, sizeof(s), 2);
 * 断电保护和校验由系统负责（gw_save），这里只管版本。 */
#ifndef GW_KIT_SAVE_H
#define GW_KIT_SAVE_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

#define GW_SAVE_TAG_MAGIC 0x56535747u /* "GWSV" */

typedef struct gw_save_tag {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t size;               /* 写入时结构体的大小 */
} gw_save_tag;

/* gw_save_read 的结果 */
#define GW_SAVE_NONE     0  /* 没有存档：data 不变 */
#define GW_SAVE_LOADED   1  /* 读到了当前版本的存档 */
#define GW_SAVE_UPGRADED 2  /* 读到了旧版本的存档，已经升级 */
#define GW_SAVE_BAD      (-1) /* 不是这个格式、版本比游戏新、或者升级失败：data 的内容不能用 */

/* 升级函数：data 里是旧版本的内容（from_size 字节，后面补 0），把它改成当前版本；成功返回 0。 */
typedef int (*gw_save_upgrade)(void *data, uint32_t size, uint32_t from_version);

/* data 是以 gw_save_tag 开头的结构体（size 字节），version 是游戏现在的存档版本（从 1 起）。
 * 旧版本的存档调用 upgrade（为 NULL 时旧存档算 GW_SAVE_BAD）。 */
int32_t gw_save_read(uint32_t slot, void *data, uint32_t size, uint32_t version, gw_save_upgrade upgrade);
/* 填好开头的 gw_save_tag 后存下来；返回写入的字节数，失败返回负数。 */
int32_t gw_save_write(uint32_t slot, void *data, uint32_t size, uint32_t version);

GW_EXTERN_C_END

#endif
