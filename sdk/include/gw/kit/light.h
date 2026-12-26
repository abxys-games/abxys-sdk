/* 工具库·光照：暗处涂上环境光的颜色，灯光照到的地方露出场景。按效果等级用两种做法：
 *   效果等级 2 以上：用一块离屏画布当遮罩，灯光在遮罩上分 4 圈加亮，最后把遮罩乘到画面上（GW_BLEND_MULTIPLY）：
 *                    软边，暗处看得见变暗的场景；
 *   效果等级 1（G&W）或者没给遮罩（mask 为 0）：逐行把灯光圈外面涂成环境色：硬边（边缘那一圈隔行涂），暗处看不见。
 *                    原因：整屏相乘在 G&W 上要用掉约 60% 的绘制预算，直接涂色只要约 20%，也不用占堆。
 *     static gw_handle mask;  // game_init 里：mask = gw_effects() >= GW_EFFECTS_ENHANCED ? gw_canvas(gw_width(), gw_height()) : 0;
 *     gw_light_begin(mask, GW_RGB(40, 40, 70));                 // 环境光：越暗越黑
 *     gw_light_add(mask, hero_x - cam_x, hero_y - cam_y, 60, GW_RGB(255, 230, 180));   // 最多 16 盏
 *     gw_light_apply(mask);                                     // 画完场景之后、画界面之前
 * 灯光的坐标是屏幕坐标（减去镜头）；灯光的颜色只在遮罩的做法里起作用。 */
#ifndef GW_KIT_LIGHT_H
#define GW_KIT_LIGHT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* 把遮罩填成环境光的颜色。 */
void gw_light_begin(gw_handle mask, gw_color ambient);
/* 在遮罩的 (x, y) 加一盏半径 radius 的灯：中心最亮（color），往外渐暗；几盏灯叠在一起更亮。 */
void gw_light_add(gw_handle mask, int32_t x, int32_t y, int32_t radius, gw_color color);
/* 把暗处画到屏幕上；之后混合方式回到直接覆盖、绘制原点是 (0, 0)。 */
void gw_light_apply(gw_handle mask);

GW_EXTERN_C_END

#endif
