/* Functions and constants inside the game. Functions that unit tests (tests/<name>_test.c) call are declared here and
 * cannot be static. */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

enum { DIR_RIGHT, DIR_DOWN, DIR_LEFT, DIR_UP };

/* The direction to turn to when the snake is moving in direction current and held is held; -1 for no turn (no direction
 * is held, or it would reverse). */
int turn(int current, uint32_t held);

#endif
