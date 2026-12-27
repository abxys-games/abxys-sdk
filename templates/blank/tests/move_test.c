/* Unit tests: check the rules by calling functions of the game directly. gw test runs every GW_TEST in tests/<name>_test.c. */
#include <gw/gw_test.h>

#include "game.h"

GW_TEST(moves_two_pixels_per_frame)
{
    int32_t x = 100, y = 100;
    move_player(&x, &y, GW_BUTTON_RIGHT | GW_BUTTON_UP);
    GW_EXPECT_EQ(x, 102);
    GW_EXPECT_EQ(y, 98);
}

GW_TEST(stays_in_the_field)
{
    int32_t x = 0, y = FIELD_H - PLAYER_SIZE;
    move_player(&x, &y, GW_BUTTON_LEFT | GW_BUTTON_DOWN);
    GW_EXPECT_EQ(x, 0);
    GW_EXPECT_EQ(y, FIELD_H - PLAYER_SIZE);
}
