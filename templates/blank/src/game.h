/* 游戏内部的函数和常量。单元测试（tests/<名字>_test.c）要调用的函数在这里声明，不能是 static。 */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

#define PLAYER_SIZE 16
/* 场地：小人在 240×240 的场地里走，场地画在画面中间。画面的宽度随屏幕变（240 到 427），场地不变：
 * 宽度只能影响画什么，不能影响玩法。 */
#define FIELD_W 240
#define FIELD_H 240

/* 按按键（GW_BUTTON_* 位掩码）把小人移动一步，不走出场地。 */
void move_player(int32_t *px, int32_t *py, uint32_t held);

#endif
