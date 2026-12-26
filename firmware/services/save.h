/* 存档服务：每款游戏的每个槽在 TF 卡上有两份文件 /saves/<游戏 id>/slot-N.a 和 slot-N.b，
 * 文件名与桌面（build/saves/slot-N.a、.b）相同；A/B 逻辑在 sdk/src/core/gw_save.c。
 * 两份文件按需加长后原地覆盖，不截短，写入时不改文件分配表；每次写完立即同步到卡上。 */
#ifndef GWGO_SAVE_H
#define GWGO_SAVE_H

#include <stdint.h>

/* 设定当前游戏，之后的读写都在 /saves/<game_id>/ 下。返回 0 表示成功。 */
int save_select(const char *game_id);
/* 这次运行的是玩家自己拷进卡的、没签名的包：存档和这款游戏的设置另放一份，目录名是 '~' 加 id。
 * 原因：没签名的包可以写任何 id，冒用别的游戏的也碰不到那款游戏的存档。 */
void save_own_copy(void);
const char *save_id(const char *game_id); /* 存档和设置用的名字：id，或者 '~' 加 id */
/* 改用任意目录（重放录制时用单独的目录，不碰玩家的存档）。返回 0 表示成功。 */
int save_select_dir(const char *path);
/* 删除当前目录里某个槽的两份文件。 */
void save_erase(uint32_t slot);
/* 与 gw_api 的 storage 子表相同：返回存档字节数（可能大于 len），没有有效存档时返回 -1。 */
int32_t save_load(uint32_t slot, void *buf, uint32_t len);
/* 写入成功返回 len，失败返回 -1。 */
int32_t save_store(uint32_t slot, const void *buf, uint32_t len);

/* 任意一组 A/B 文件（prefix 后接 ".a"、".b"），系统设置也用它。返回值同上。 */
int32_t save_load_files(const char *prefix, void *buf, uint32_t len);
int32_t save_store_files(const char *prefix, const void *buf, uint32_t len);

#endif
