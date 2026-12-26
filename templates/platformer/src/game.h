/* 游戏内部的函数和常量。单元测试（tests/<名字>_test.c）要调用的函数在这里声明，不能是 static。 */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

#define TOP 16    /* 上面 16 像素是状态栏，地图从这里开始 */
#define LEVEL_W 320 /* 关卡的宽度（assets/level.txt 是 20 格，每格 16 像素）：左右两边是墙 */
#define HERO_W 12 /* 碰撞框比 16×16 的图小一点，看起来更自然 */
#define HERO_H 16

/* 重新开始：按关卡布置地图、金币和主角。 */
void new_game(void);
/* 左上角在 (px, py) 像素的主角碰撞框是否碰到实心的瓦片或画面左右边缘。 */
int hits(int32_t px, int32_t py);

#endif
