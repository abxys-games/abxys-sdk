/* Unit tests: check the rules by calling functions of the game directly. gw test runs every GW_TEST in tests/<name>_test.c. */
#include <gw/gw_test.h>

#include "game.h"

GW_TEST(turns_with_the_dpad)
{
    GW_EXPECT_EQ(turn(DIR_RIGHT, GW_BUTTON_UP), DIR_UP);
    GW_EXPECT_EQ(turn(DIR_UP, GW_BUTTON_LEFT), DIR_LEFT);
}

GW_TEST(cannot_reverse)
{
    GW_EXPECT_EQ(turn(DIR_RIGHT, GW_BUTTON_LEFT), -1);
    GW_EXPECT_EQ(turn(DIR_DOWN, GW_BUTTON_UP), -1);
}

GW_TEST(no_dpad_no_turn)
{
    GW_EXPECT_EQ(turn(DIR_LEFT, GW_BUTTON_A), -1);
}
