/* 单元测试：直接调用游戏里的函数检查规则。gw test 会运行 tests/<名字>_test.c 里的每个 GW_TEST。 */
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
    /* 地图最下面一行是地面：站在它上面不碰，再往下 1 像素就碰到。 */
    int32_t ground = GW_SCREEN_HEIGHT - 16;
    GW_EXPECT(!hits(16, ground - HERO_H));
    GW_EXPECT(hits(16, ground - HERO_H + 1));
}
