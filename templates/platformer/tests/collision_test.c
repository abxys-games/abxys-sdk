/* Unit tests: check the rules by calling functions of the game directly. gw test runs every GW_TEST in tests/<name>_test.c. */
#include <gw/gw_test.h>

#include "game.h"

GW_TEST(level_edges_are_walls)
{
    new_game();
    GW_EXPECT(hits(-1, TOP));
    GW_EXPECT(hits(LEVEL_W - HERO_W + 1, TOP));
}

GW_TEST(ground_is_solid)
{
    new_game();
    /* The bottom row of the map is ground: standing on it does not touch, 1 pixel lower does. */
    int32_t ground = GW_SCREEN_HEIGHT - 16;
    GW_EXPECT(!hits(16, ground - HERO_H));
    GW_EXPECT(hits(16, ground - HERO_H + 1));
}
