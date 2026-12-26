/* 游戏内部的函数和常量。单元测试（tests/<名字>_test.c）要调用的函数在这里声明，不能是 static。 */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

enum { DIR_RIGHT, DIR_DOWN, DIR_LEFT, DIR_UP };

/* 蛇正朝 current 走、按住 held 时要转向的方向；不转向（没按方向键或想掉头）时返回 -1。 */
int turn(int current, uint32_t held);

#endif
