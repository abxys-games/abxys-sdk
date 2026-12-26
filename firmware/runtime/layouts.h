/* 各款设备的机身和按键的样子（gw_api.h 的 gw_layout，sys->layout 返回）。只被 api.c 包含。
 * 单位 0.1 毫米，原点在机身外框的左上角；机身大小用厂商给的尺寸，屏幕按对角线和比例算，
 * 键的位置和大小从正面照片上量（误差约 2 毫米）。新设备在 layout_for 里按设备描述的 id 加一项。 */
#ifndef GWGO_RUNTIME_LAYOUTS_H
#define GWGO_RUNTIME_LAYOUTS_H

#include <string.h>

#include "gw/gw_api.h"

#define DPAD_ALL (GW_BUTTON_UP | GW_BUTTON_DOWN | GW_BUTTON_LEFT | GW_BUTTON_RIGHT)

/* Anbernic RG34XX：144.6×81.8 毫米，3.4 英寸 3:2 的屏居中。顶边从左到右是 L、L2、（复位、MENU）、R2、R；
 * L2、R2 在背面一侧，从正面看和 L、R 一样是伸出顶边的一截。肩键印的是 "L"、"R"。 */
static const gw_key rg34xx_keys[] = {
    {GW_BUTTON_L1, "L", GW_KEY_SHOULDER, 164, -20, 225, 40},
    {GW_BUTTON_L2, "L2", GW_KEY_SHOULDER, 380, -20, 140, 40},
    {GW_BUTTON_R2, "R2", GW_KEY_SHOULDER, 1066, -20, 140, 40},
    {GW_BUTTON_R1, "R", GW_KEY_SHOULDER, 1282, -20, 225, 40},
    {DPAD_ALL, "D-PAD", GW_KEY_DPAD, 182, 318, 190, 190},
    {GW_BUTTON_START, "START", GW_KEY_ROUND, 219, 549, 44, 44},
    {GW_BUTTON_SELECT, "SELECT", GW_KEY_ROUND, 219, 629, 44, 44},
    {GW_BUTTON_Y, "Y", GW_KEY_ROUND, 1198, 258, 94, 94},
    {GW_BUTTON_X, "X", GW_KEY_ROUND, 1315, 213, 94, 94},
    {GW_BUTTON_B, "B", GW_KEY_ROUND, 1219, 383, 94, 94},
    {GW_BUTTON_A, "A", GW_KEY_ROUND, 1341, 336, 94, 94},
};
static const gw_layout rg34xx_layout = {1446, 818, 120, 364, 150, 719, 479,
                                        sizeof rg34xx_keys / sizeof rg34xx_keys[0], rg34xx_keys};

/* Game & Watch：塞尔达传说：112×67 毫米，2.36 英寸 4:3 的屏。右上角的 GAME、TIME、PAUSE/SET 归系统，不列。 */
static const gw_key gnw_zelda_keys[] = {
    {DPAD_ALL, "D-PAD", GW_KEY_DPAD, 154, 456, 190, 190},
    {GW_BUTTON_SELECT, "SELECT", GW_KEY_PILL, 900, 389, 68, 36},
    {GW_BUTTON_START, "START", GW_KEY_PILL, 1010, 389, 68, 36},
    {GW_BUTTON_B, "B", GW_KEY_ROUND, 918, 490, 80, 80},
    {GW_BUTTON_A, "A", GW_KEY_ROUND, 1029, 490, 80, 80},
};
static const gw_layout gnw_zelda_layout = {1120, 670, 40, 316, 120, 480, 360,
                                           sizeof gnw_zelda_keys / sizeof gnw_zelda_keys[0], gnw_zelda_keys};

/* 打开系统菜单的键印的名字（gw_api.h 的 sys->menu_key）。libretro 核心里系统菜单是手柄的 L3（platforms/libretro/core.c）。 */
static const char *menu_key_for(const char *id)
{
    if (id != 0 && strcmp(id, "gnw-zelda") == 0) {
        return "GAME";
    }
    if (id != 0 && strcmp(id, "libretro") == 0) {
        return "L3";
    }
    return "MENU";
}

/* 设备描述的 id 对应的样子；不认识的（libretro 核心）返回 NULL。 */
static const gw_layout *layout_for(const char *id)
{
    if (id == 0) {
        return 0;
    }
    if (strcmp(id, "rg34xx") == 0) {
        return &rg34xx_layout;
    }
    if (strcmp(id, "gnw-zelda") == 0) {
        return &gnw_zelda_layout;
    }
    return 0;
}

#endif
