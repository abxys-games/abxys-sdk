/* Functions and constants inside the game. Functions that unit tests (tests/<name>_test.c) call are declared here and
 * cannot be static. */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

#define PLAYER_SIZE 16
/* The field: the character walks in a 240x240 field drawn in the middle of the screen. The width of the picture varies
 * with the screen (240 to 427), the field does not: the width may only change what is drawn, never the gameplay. */
#define FIELD_W 240
#define FIELD_H 240

/* Moves the character one step according to the buttons (a mask of GW_BUTTON_*), without leaving the field. */
void move_player(int32_t *px, int32_t *py, uint32_t held);

#endif
