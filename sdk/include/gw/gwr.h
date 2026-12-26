/* 输入录制 .gwr 的二进制格式（格式版本 3）：游戏、种子、开始时的存档、每帧的按键和系统发给游戏的事件；对局还有对局信息和每个席位的按键。
 * 设备每次运行游戏都录到 /system/replays/last.gwr；gw replay 在桌面重放，gw replay --emu 在 gwemu 里重放。
 * 所有整数都是小端，桌面和设备上的布局相同。说明见 docs/sdk-and-abi.md 的“确定性”。
 *
 * 文件内容依次是：
 *   gwr_header
 *   flags 有 GWR_FLAG_MATCH 时：gw_match（gw_api.h，sizeof(gw_match) 字节），这是一局对局（docs/netplay.md）
 *   save_bytes 字节的存档快照：若干个 gwr_save，每个后面紧跟 len 字节数据，再补 0 到 4 字节对齐（对局不读存档，是 0）
 *   每帧两个字节：这一帧的逻辑按键（GW_BUTTON_* 位掩码，uint16_t）；对局是每帧 gw_match.seats 个，按席位排，
 *   某个席位的值带 GWR_SEAT_LEFT 时它从这一帧起离开（之后每帧都带），重放时系统在这一帧之前发 GW_EVENT_SEAT_LEFT
 *   flags 有 GWR_FLAG_EVENTS 时：4 字节的事件个数，再接这么多个 gwr_event（按帧号排列）
 * 录制中途断电时 frames 是 GWR_FRAMES_UNKNOWN，帧数按文件长度算，没有事件表。 */
#ifndef GW_GWR_H
#define GW_GWR_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

#define GWR_MAGIC          0x50525747u /* "GWRP" */
#define GWR_FORMAT         3u
#define GWR_FRAMES_UNKNOWN 0xFFFFFFFFu
#define GWR_FLAG_SAVES_INCOMPLETE 1u   /* 有存档太大没录进快照，重放结果可能不同 */
#define GWR_FLAG_EVENTS           2u   /* 帧数据后面有事件表 */
#define GWR_FLAG_EVENTS_INCOMPLETE 4u  /* 事件太多，后面的没有录下，重放结果可能不同 */
#define GWR_FLAG_MATCH            8u   /* 对局：文件头后面跟 gw_match，每帧按席位录 */
#define GWR_MAX_EVENTS            64u  /* 设备一次最多录这么多个事件 */
#define GWR_SEAT_LEFT        0x8000u   /* 对局的按键里：这个席位已经离开 */

typedef struct gwr_header {
    uint32_t magic;          /* GWR_MAGIC */
    uint16_t format;         /* GWR_FORMAT */
    uint16_t header_size;    /* sizeof(gwr_header) */
    char     game_id[64];    /* 与游戏包的 id 相同，NUL 补齐 */
    uint16_t game_version[3];
    uint8_t  fps;
    uint8_t  flags;          /* GWR_FLAG_* */
    uint32_t seed;           /* gw->time->seed() */
    uint32_t save_bytes;     /* 存档快照的字节数 */
    uint32_t frames;         /* 帧数；未知时为 GWR_FRAMES_UNKNOWN */
    uint32_t day;            /* gw->records->today()：每日一局的日期，0 是不知道 */
} gwr_header;

/* 存档快照里的一个槽：游戏开始时这个槽里有效的数据。 */
typedef struct gwr_save {
    uint32_t slot;
    uint32_t len;
} gwr_save;

/* 一个事件：运行第 frame 帧（从 0 数）之前，系统向游戏发送了 event（目前只有 GW_EVENT_MENU_CLOSED）。 */
typedef struct gwr_event {
    uint32_t frame;
    uint32_t event;
} gwr_event;

GW_STATIC_ASSERT(sizeof(gwr_header) == 96, "gwr_header layout");
GW_STATIC_ASSERT(sizeof(gwr_event) == 8, "gwr_event layout");
GW_STATIC_ASSERT(offsetof(gwr_header, seed) == 80, "gwr_header.seed offset");
GW_STATIC_ASSERT(sizeof(gwr_save) == 8, "gwr_save layout");

GW_EXTERN_C_END

#endif
