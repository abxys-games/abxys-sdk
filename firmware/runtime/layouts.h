/* What the body and keys of each device look like (gw_layout in gw_api.h, returned by sys->layout). Only included by
 * api.c.
 * The unit is 0.1 mm and the origin is the top-left corner of the outline of the body. The body size is the
 * manufacturer's; the screen is computed from its diagonal and aspect ratio; key positions and sizes are measured from
 * front photos (error about 2 mm). For a new device, add an entry in layout_for by the id in its device description. */
#ifndef GWGO_RUNTIME_LAYOUTS_H
#define GWGO_RUNTIME_LAYOUTS_H

#include <string.h>

#include "gw/gw_api.h"

#define DPAD_ALL (GW_BUTTON_UP | GW_BUTTON_DOWN | GW_BUTTON_LEFT | GW_BUTTON_RIGHT)

/* Anbernic RG34XX: 144.6x81.8 mm, a 3.4-inch 3:2 screen in the center. The top edge has, from left to right, L, L2,
 * (reset, MENU), R2, R. L2 and R2 are on the back side; seen from the front they stick out of the top edge like L and
 * R. The shoulder keys are printed "L" and "R". */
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

/* Game & Watch: The Legend of Zelda: 112x67 mm, a 2.36-inch 4:3 screen. GAME, TIME and PAUSE/SET at the top right
 * belong to the system and are not listed. */
static const gw_key gnw_zelda_keys[] = {
    {DPAD_ALL, "D-PAD", GW_KEY_DPAD, 154, 456, 190, 190},
    {GW_BUTTON_SELECT, "SELECT", GW_KEY_PILL, 900, 389, 68, 36},
    {GW_BUTTON_START, "START", GW_KEY_PILL, 1010, 389, 68, 36},
    {GW_BUTTON_B, "B", GW_KEY_ROUND, 918, 490, 80, 80},
    {GW_BUTTON_A, "A", GW_KEY_ROUND, 1029, 490, 80, 80},
};
static const gw_layout gnw_zelda_layout = {1120, 670, 40, 316, 120, 480, 360,
                                           sizeof gnw_zelda_keys / sizeof gnw_zelda_keys[0], gnw_zelda_keys};

/* The name printed on the key that opens the system menu (sys->menu_key in gw_api.h). In the libretro core the system
 * menu is L3 on the gamepad (platforms/libretro/core.c). */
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

/* The layout for the id in the device description; NULL for ids it does not know (the libretro core). */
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
