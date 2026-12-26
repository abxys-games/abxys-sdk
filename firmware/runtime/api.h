/* gw_api 唯一的实现，设备和 Host Runtime（simulator/host.c 是它的移植层）共用，所以两边行为相同。
 * 图形用 sdk/src/core 的渲染器画在屏幕的后缓冲上；资源按偏移从游戏包读取，图像和音效第一次用到时
 * 缓存在游戏的堆里（按 HEAP_COST 记账）；音乐从游戏包流式读取；存档在 /saves/<游戏 id>/。
 * 第 f 帧发出的音频命令排到第 f × 22050 / fps 个采样（从游戏开始算），不掉帧时设备与桌面逐采样相同。 */
#ifndef GWGO_API_H
#define GWGO_API_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw_render.h"
#include "runtime/loader.h"

#define API_MAX_ASSETS 1024u /* 资源目录放在系统内存里，条目数的上限 */

/* 为已加载的游戏 g（来自 path）准备函数表：打开游戏包、读资源目录、建堆、选存档目录、开始音频。
 * 游戏没有资源段（g->assets_size 为 0）时不打开 path。canvas 是要画上去的画布（screen_init 返回的），会被重置为默认调色板和整屏裁剪区。返回 NULL 表示失败，
 * 原因写在 g->reason。 */
const gw_api *api_start(loaded_game *g, const char *path, gwr_canvas *canvas, uint32_t seed);
/* 物理按键映射成逻辑按键（GW_BUTTON_*）。 */
uint32_t api_buttons(void);
/* 运行一帧：按 buttons（逻辑按键）更新输入，UPDATE，RENDER，帧数加一，补读音乐。返回游戏是否请求了退出。 */
int api_frame(uint32_t buttons);
/* 对局（docs/netplay.md）：api_start 之后、发 INIT 之前调用，这一局按对局运行：对局中的存档读到空、写入不落盘，
 * 纪录不收，START 不交给游戏。返回之后要用的函数表（和 api_start 返回的不同）。 */
const gw_api *api_match_start(const gw_match *m);
/* 运行一帧，按席位给按键（m.seats 个，单机时只看 in[0]）：某个真人席位的值带 API_SEAT_LEFT 时，它从这一帧起离开，
 * 系统先发 GW_EVENT_SEAT_LEFT 再运行这一帧。返回值同 api_frame。 */
#define API_SEAT_LEFT 0x8000u
int api_frame_seats(const uint16_t *in);
/* 同 api_frame_seats，flags 是下面几项的组合（联网对局用，docs/netplay.md 的“本地先算”和“追帧”）：
 * API_FRAME_NO_RENDER 只 UPDATE、不 RENDER（一个显示帧里跑几帧、只画最后的状态，之后调 api_render）；
 * API_FRAME_QUIET 是回退重算的帧，已经播过一遍：声音和震动的命令不发，声音的账照记。 */
#define API_FRAME_NO_RENDER 1u
#define API_FRAME_QUIET     2u
int api_frame_seats_ex(const uint16_t *in, uint32_t flags);
/* 给最近算完的那一帧 RENDER（帧号和 run_frame 里的相同）。 */
void api_render(void);
/* 回退重算的快照：两帧之间游戏的全部状态（游戏区的整块内存加系统里参与逻辑的部分）。大小在 api_start 之后定下，
 * 0 表示这个平台不支持（游戏和系统静态链接的桌面）。load 回到存下时的状态，之后的帧不发声音的命令也能接着算。 */
uint32_t api_snapshot_size(void);
void api_snapshot_save(void *buf);
void api_snapshot_load(const void *buf);
/* 快照里的状态哈希链（count、chain）和游戏报的结果：报过时写进 res 并返回 1。 */
int api_snapshot_match(const void *buf, uint32_t *count, uint32_t *chain, gw_match_result *res);
/* 系统里参与逻辑的部分（随机数、声音位置的推算等）的版本：改了这些就加一，联网对局只把版本相同的掌机凑到一起
 * （docs/netplay.md 的“结果要一致”；桌面 gw 的 tools/cli/online.go 的 onlineLogic 相同）。 */
#define API_LOGIC_VERSION 1u
/* 开始菜单的“在线对战”（ABI 2.15）：游戏请求了就返回联网段里的模式下标，否则 -1。 */
int32_t api_online_request(void);
/* 现在能不能在线（GW_ONLINE_*）：弱定义，返回 GW_ONLINE_NONE；商店模块编进来时链接它的版本。 */
uint32_t api_online_status(void);
/* 游戏报过结果（gw_match_api 的 end）时写进 out 并返回 1。 */
int api_match_result(gw_match_result *out);
/* 游戏交出的状态的哈希链（每 30 帧一次，见 gw_match_api 的 check）和算了几次。各端相同才算一致。 */
uint32_t api_match_check(uint32_t *count);
/* 向游戏发送一个事件（INIT、EXIT_REQUESTED 等），返回游戏的返回值。 */
int32_t api_event(gw_event ev, uint32_t arg);
/* 换画面模式（gw_api.h 的“画面模式”）：在两帧之间调用（开局时、系统菜单关闭后），返回实际的模式；
 * 屏幕的逻辑大小（gw_width、gw_height）跟着变。 */
uint32_t api_screen_mode(uint32_t mode);
/* 系统音量改了之后调用：主音量 = 游戏音量 × 系统音量 / 255。 */
void api_system_volume_changed(void);
/* 停止游戏的声音和震动、关闭游戏包。 */
void api_stop(void);
/* 马上停掉游戏的震动（打开系统菜单、休眠前）。游戏之后再调 gw_rumble 照常震。 */
void api_rumble_stop(void);
uint32_t api_frames(void);
/* 刚过去这一帧的绘制量（和 GW_INFO_DRAW_LAST 一样），记慢帧时用。 */
uint32_t api_draw_last(void);
/* 刚过去这一帧各部分的微秒数：游戏的更新、绘制，补读音乐流（读卡）。 */
typedef struct api_frame_times {
    uint32_t update, render, music;
} api_frame_times;
void api_last_frame_times(api_frame_times *out);
/* 游戏导出状态的哈希：按 key 的字节序排列，依次把 key、一个 0 字节、4 字节小端长度和数据算进 CRC-32。
 * gw replay 在桌面上用同样的算法。 */
uint32_t api_state_hash(void);
/* 游戏导出的第 i 项状态（按导出的先后）；i 超出范围时返回 0。 */
int api_state(uint32_t i, const char **key, const uint8_t **data, uint32_t *len);
/* 放不下而被丢掉的导出有几次，*first 是第一个被丢掉的键（上限：256 个键、合计 16KB）。 */
int api_state_dropped(const char **first);
/* 游戏运行以来各项资源用到的最高值：每帧的绘制量（和它出现在第几帧）、堆、栈（栈只有设备上有，桌面上是 0）。 */
typedef struct api_peak_info {
    uint32_t draw, draw_frame, draw_budget;
    uint32_t heap, heap_size;
    uint32_t stack, stack_limit;
} api_peak_info;
void api_peaks(api_peak_info *out);
#if HAL_DRAW_PARTS
/* 绘制量最高的那一帧里，每种画法、每个素材各花了多少（没排序，calls 为 0 的是空的）。只有桌面有。 */
#define API_DRAW_PARTS 48u
typedef struct api_draw_part {
    const char *what, *asset; /* 画法；素材名，没有时是空串 */
    uint32_t calls, cost;
    int blended; /* 混合着画的（半透明、加亮、相乘） */
} api_draw_part;
const api_draw_part *api_draw_parts(void);
#endif
/* 游戏最近播放过的第 i 个声音：资源名和声道（8 是音乐）；i 超出范围时返回 0。api_sounds_clear 清空这份记录。
 * 测试用它检查某一段时间里有没有播某个声音。 */
int api_sound(uint32_t i, const char **name, uint32_t *voice);
void api_sounds_clear(void);
/* 游戏从启动到现在有没有查询过因设备而异的事（sys 子表的 buttons_available 和 info）。 */
int api_device_queried(void);
/* 游戏问过系统语言（GW_INFO_LANGUAGE）：gw test 要在其他语言下核对导出的状态。 */
int api_language_queried(void);
/* 开始、停止录宣传视频（GW_INFO_RECORDING）。只有 Host Runtime 的无头录制调用。 */
void api_set_recording(int on);
/* 把游戏导出的状态写进日志：每项一行 "state <key> <十六进制数据>"（数据可以是 0 字节），最后一行 "end of state"。 */
void api_dump_state(void);

#endif
