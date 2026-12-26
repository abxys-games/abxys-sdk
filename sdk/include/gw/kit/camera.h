/* 工具库·镜头和视差：镜头跟着主角走（死区、平滑、不出世界的边），画世界前把它设成绘制原点。
 *     static gw_camera cam;           // game_init 里：gw_camera_init(&cam, gw_width(), gw_height(), world_w, world_h)
 * 镜头的大小就是画面的大小：现代档的宽度由设备给出，屏幕越宽看到的世界越多，镜头跟随的规则不变。
 *     gw_camera_follow(&cam, hero_x, hero_y);   // game_update 里，主角的中心（像素）
 *     gw_camera_apply(&cam, 0, 0);              // game_render 里画世界前；画界面前 gw_set_origin(0, 0)
 * 视差：远处的背景跟着镜头移动得慢一些，gw_parallax 算出它的卷动量，交给 gw_tile_layer 的 scroll_x/scroll_y。 */
#ifndef GW_KIT_CAMERA_H
#define GW_KIT_CAMERA_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

typedef struct gw_camera {
    gw_fixed x, y;               /* 视野左上角在世界里的位置（16.16） */
    int32_t view_w, view_h;      /* 视野大小（像素），一般是屏幕大小 */
    int32_t world_w, world_h;    /* 世界大小；镜头不出这个范围（世界比视野小时居中） */
    int32_t dead_w, dead_h;      /* 死区：目标在视野中间这么大的框里移动时镜头不动；默认 view 的 1/4 和 1/3 */
    gw_fixed smooth;             /* 每帧向目标位置靠近剩下距离的这么多（16.16，0 或 GW_FX_ONE 是立刻到位）；默认 0.25 */
} gw_camera;

void gw_camera_init(gw_camera *c, int32_t view_w, int32_t view_h, int32_t world_w, int32_t world_h);
/* 让 (tx, ty)（像素）留在死区里；每帧调一次。 */
void gw_camera_follow(gw_camera *c, int32_t tx, int32_t ty);
/* 立刻把 (tx, ty) 放到视野中间（进关卡、复活时）。 */
void gw_camera_center(gw_camera *c, int32_t tx, int32_t ty);
static inline int32_t gw_camera_x(const gw_camera *c) { return c->x >> 16; }
static inline int32_t gw_camera_y(const gw_camera *c) { return c->y >> 16; }
/* 设绘制原点：之后按世界坐标画；dx、dy 是另加的偏移（震屏）。 */
void gw_camera_apply(const gw_camera *c, int32_t dx, int32_t dy);
/* 视差层的卷动量：镜头位置乘 factor（16.16，GW_FX(0.5) 是一半的速度，0 是不动）。 */
void gw_parallax(const gw_camera *c, gw_fixed factor_x, gw_fixed factor_y, int32_t *scroll_x, int32_t *scroll_y);

GW_EXTERN_C_END

#endif
