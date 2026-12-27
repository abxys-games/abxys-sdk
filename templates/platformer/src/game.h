/* Functions and constants inside the game. Functions that unit tests (tests/<name>_test.c) call are declared here and
 * cannot be static. */
#ifndef GAME_H
#define GAME_H

#include <gw/gw.h>

#define TOP 16    /* the top 16 pixels are the status bar, the map starts here */
#define LEVEL_W 320 /* width of the level (20 cells of 16 pixels in assets/level.txt): walls on both sides */
#define HERO_W 12 /* the collision box is a bit smaller than the 16x16 picture, which looks more natural */
#define HERO_H 16

/* Starts over: sets up the map, the coins and the hero from the level. */
void new_game(void);
/* Whether the hero's collision box with its top left corner at pixel (px, py) touches a solid tile or the left or right edge. */
int hits(int32_t px, int32_t py);

#endif
