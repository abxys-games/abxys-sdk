/* 音乐流：混音器在音频中断里按块读 ADPCM 数据，中断里不能访问 TF 卡，所以由主循环从游戏包预读后面的块放进队列
 * （16 块，约 0.37 秒），中断只从队列里取。平时在等屏幕刷新的空档里补读（stream_idle，交给 hal_display_idle），
 * 不占游戏的帧：G&W 上读一块要 4ms 左右，算进帧里就容易超时；空档不够时每帧的 stream_service 兜底。队列空了就输出一块静音，
 * 主循环下一次补读时跳到中断正在要的位置。每次 stream_open 换一个编号，旧音乐的读取不会动新队列。 */
#ifndef GWGO_STREAM_H
#define GWGO_STREAM_H

#include <stdint.h>

#include "gw_mixer.h"
#include "hal/hal.h"

/* 打开 f 里 offset 处的声音（gwa_sound 文件头的位置），从第 start 个采样所在的块起预读，填好给混音器用的 sound；
 * *start 改成实际起播的采样位置（块的开头；超出声音长度时是 0）。循环时播完回到声音里标的循环点。
 * 打开时只预读头 2 块（约 45 毫秒），其余的由空档和之后每帧的 stream_service 补上。原因：换音乐的那一帧少读存储卡。
 * 返回 0 表示成功，数据不合法时返回 -1。 */
int stream_open(hal_file *f, uint32_t offset, int loop, uint32_t *start, gwm_sound *sound);
/* 只读文件头，填好 sound 的长度和循环点、把 *start 改成 stream_open 会给的起播位置，不动正在播的流。
 * 联网对局回退重算的帧（docs/netplay.md 的“本地先算”）用它记音乐的账。返回值同 stream_open。 */
int stream_probe(hal_file *f, uint32_t offset, uint32_t *start, gwm_sound *sound);
/* 主循环每帧调用的兜底：队列剩一半以下时补 1 块，快空时补 4 块；队列多时不读卡。 */
void stream_service(void);
/* 等屏幕刷新的空档里调用：补读 1 块，返回 1 表示还可以再补。 */
int stream_idle(void);
/* 不再预读（游戏退出时调用）。 */
void stream_close(void);
/* 中断取数据时队列为空的次数。 */
uint32_t stream_underruns(void);

#endif
