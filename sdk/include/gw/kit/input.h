/* 工具库·输入：在 gw_held / gw_pressed 之上的连发、按住时长、按键缓冲和方向。
 * 状态由 SDK 每帧在 game_update 之前更新一次，游戏直接调用即可；逻辑只按帧计数，回放时结果相同。
 * 单元测试里没有帧循环：先用 gw_input_feed 喂按键。 */
#ifndef GW_KIT_INPUT_H
#define GW_KIT_INPUT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* button（单个 GW_BUTTON_*）已经连续按住的帧数：刚按下的那一帧是 1，没按是 0。 */
uint32_t gw_held_frames(uint32_t button);
/* 连发：刚按下的那一帧算一次，按住满 delay 帧后每 every 帧再算一次（every 为 0 时不再连发）。
 * 返回这一帧“算一次”的按键掩码。菜单光标：gw_repeat(20, 6) & GW_BUTTON_DOWN。 */
uint32_t gw_repeat(uint32_t delay, uint32_t every);
/* 按键缓冲：button 在最近 window 帧内按下过（含这一帧）而且还没被取走，就返回 1 并取走，否则返回 0。
 * 落地前几帧按的跳跃：if (on_ground && gw_buffered(GW_BUTTON_A, 6)) jump(); */
int gw_buffered(uint32_t button, uint32_t window);
/* 方向键的方向：-1、0、1（右和下是 1）；相反的两个键同时按算 0。 */
int32_t gw_axis_x(void);
int32_t gw_axis_y(void);

/* 用 held 当作这一帧按住的键，把上面的状态推进一帧。SDK 每帧自动调用（held 取 gw_held()）；
 * 游戏只在单元测试里、或者要把别的来源（录像、AI 的虚拟按键）当输入时自己调用。 */
void gw_input_feed(uint32_t held);
/* 清掉全部状态（换界面时用，免得上一个界面按住的键在新界面里连发）。 */
void gw_input_reset(void);

GW_EXTERN_C_END

#endif
