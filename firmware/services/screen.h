/* 屏幕：两块帧缓冲轮流显示。系统界面和游戏都画在画布上，screen_present 在垂直消隐时显示它；
 * 画布的内容逐帧延续，是单缓冲的语义。
 * 画布是游戏的逻辑分辨率和像素格式：经典档和系统是 320×240、RGB565；现代档高 240、宽度由设备给出、32 位
 * （见 docs/sdk-and-abi.md 的“档位”）。屏幕和画布一样大、格式相同时，画布就是后缓冲（显示后把内容复制到新的后缓冲）；
 * 否则画布单独一块，显示时整数放大后居中、换成屏幕的格式，四周留黑边。
 * 系统界面（启动器、设置、系统菜单）用界面的画布：屏幕的宽和高都不小于逻辑分辨率的 2 倍时密度是 2，
 * 界面的画布是屏幕的原生分辨率；否则密度是 1，界面的画布就是上面那块画布。界面层（apps/ui.h）按密度换算坐标。 */
#ifndef GWGO_SCREEN_H
#define GWGO_SCREEN_H

#include <stdint.h>

#include "gw_render.h"

/* 经典档和系统的画布的逻辑分辨率；现代档的高度相同，宽度在下面的范围里。 */
#define SCREEN_W 320
#define SCREEN_H 240
#define SCREEN_MODERN_MIN_W 240
#define SCREEN_MODERN_MAX_W 427

/* 点亮屏幕（只在第一次调用时初始化 LCD，背光按系统设置），返回经典档和系统的画布。屏幕比画面小的设备不支持。 */
gwr_canvas *screen_init(void);
/* 游戏的画布：按档位（GW_TIER_*）换成对应的画布，之后显示的就是它。设备不能运行这个档位时返回 0。
 * ratios 是现代档游戏做了哪几档原生（gwp.h 的 GWP_SCREENS_4_3 等）：在里面选这块屏用哪一档（docs/sdk-and-abi.md 的
 * “原生按屏幕比例排版”），选不上时这个游戏没有原生模式。 */
gwr_canvas *screen_game(uint32_t tier, uint32_t ratios);
/* 界面的密度（1 或 2，只由设备的屏幕大小决定）和画布（screen_init 之后可用）。 */
uint32_t screen_density(void);
/* 这台设备上经典档游戏能不能加放大滤镜（docs/launcher.md 的“放大滤镜”）：屏幕是 32 位，至少放大 2 倍。
 * 能加时 screen_present 按 settings_filter 给经典档的画面加上，现代档的画面和界面不加。 */
int screen_filters(void);
gwr_canvas *screen_ui(void);
/* 显示界面的画布（内容逐帧延续）。 */
void screen_present_ui(void);
/* 当前的画布。 */
gwr_canvas *screen_canvas(void);
/* 现代档游戏的画面模式（gw_api.h 的“画面模式”，screen_game 换成现代档之后用）：
 * 密度是高清模式的倍数向上取整（倍数可以是小数，见 screen_game_scale），不能高清时是 1；
 * 这台设备能用的最高一层（游戏能用原生时是原生，否则高清或像素）；换模式（不支持时退回能用的最高一层），
 * 屏幕的画布就地换成新的大小和倍数，原来的画面缩放后保留，裁剪区复位，返回实际的模式；现在的模式；
 * 倍数大于 1 的画布共用的暂存区（逻辑像素不超过 853×480）。 */
uint32_t screen_game_density(void);
/* 高于像素的那一层画面的精确倍数 num / den（可以是小数，例如 9/2）：游戏能用原生时是原生画布放大到屏幕的倍数，
 * 否则是高清的；不是现代档的画面时是 1/1。整局不变（素材按它预先做好）。 */
void screen_game_scale(uint32_t *num, uint32_t *den);
uint32_t screen_best_mode(void);
uint32_t screen_set_mode(uint32_t mode);
uint32_t screen_mode_now(void);
uint32_t *screen_stage(void);
/* 显示画布：等垂直消隐时切换，然后两块缓冲互换。 */
void screen_present(void);
/* 正在显示的帧缓冲（休眠唤醒后重新显示它）。 */
const void *screen_shown(void);
/* 等一次垂直消隐（画面不变）。 */
void screen_wait_frame(void);
/* 叠加层（系统菜单）：先调用 screen_overlay_begin，让界面的画布上是游戏的最后一帧；在它上面画完后
 * screen_show_overlay 显示出来，但不交换，前缓冲仍是游戏的最后一帧。 */
void screen_overlay_begin(void);
void screen_show_overlay(void);
/* 关闭叠加层：画布恢复成前缓冲的内容（游戏的最后一帧），并重新显示前缓冲。 */
void screen_close_overlay(void);
/* 叠在最上面的提示（音量提示）：之后每次显示前在后缓冲上调用 draw 画它（坐标是屏幕的原生像素，画布不留痕迹），
 * 0 表示不画。只在密度 2、后缓冲每次整块重写的设备上画（RG34XX）。 */
void screen_set_osd(void (*draw)(gwr_canvas *c));
/* 盖在游戏画面上的一层（纪录的结算条和成就牌子，apps/records_ui.c）：之后每次显示游戏的一帧之前调用 draw（坐标是
 * 屏幕的原生像素，裁剪区是游戏的画面，放大时不碰黑边），0 表示不画。各种密度都画。draw 在读、改哪些行之前先调用
 * screen_layer_rows（物理像素的 [y0, y1)，几次的行不能重叠）：只有报过的行里是游戏的画面，也只有它们会显示出来，
 * 游戏的画布上不留痕迹；返回 -1 时这一帧不要画。 */
void screen_set_layer(void (*draw)(gwr_canvas *c));
int screen_layer_rows(int32_t y0, int32_t y1);
/* 用最近一次显示的内容（界面、游戏或叠加层）再显示一次：提示出现、变化或收起，而界面没有重画时用。 */
void screen_redisplay(void);
/* 整屏提示：标题（白色）加一段说明（黄色，太长时自动换行），然后显示。 */
void screen_message(const char *title, const char *text);

#endif
