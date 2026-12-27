/* Kit, user interface: panels, progress bars and menus. */
#ifndef GW_KIT_UI_H
#define GW_KIT_UI_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* Panel: filled with fill, then with a border 1 pixel wide in border. Both are drawn with the current blend mode: call
 * gw_blend_alpha(160) first for a translucent panel. */
void gw_panel(int32_t x, int32_t y, int32_t w, int32_t h, gw_color fill, gw_color border);
/* Progress bar: first the full length in back, then a length of value / max in fill (value is limited to 0..max; if max
 * is not greater than 0 it is drawn empty). For health bars, charging, loading. */
void gw_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t value, int32_t max, gw_color fill, gw_color back);

/* A vertical menu. Fill in items, count and the position first; for the other fields, 0 selects a default. Every frame,
 * call gw_menu_update and then gw_menu_draw.
 *     static const char *const items[] = {"RESUME", "RESTART", "QUIT"};
 *     static gw_menu menu = {.items = items, .count = 3, .x = 160, .y = 100, .align = GW_ALIGN_CENTER};
 *     int32_t pick = gw_menu_update(&menu);   // in game_update
 *     if (pick == 2) quit();
 *     gw_menu_draw(&menu);                    // in game_render */
typedef struct gw_menu {
    const char *const *items;
    uint32_t count;
    uint32_t cursor;      /* The item the cursor is on */
    int32_t x, y;         /* Position of the first item: the meaning of x depends on align, y is the top of the first
                           * line */
    uint32_t align;       /* GW_ALIGN_* (see text.h) */
    gw_handle font;       /* 0 is the system font */
    int32_t line_height;  /* Distance between lines; 0 means the height of the font plus 4 */
    int32_t cursor_width; /* Width of the cursor bar; 0 means the width of the longest item plus 16 */
    gw_color color;       /* Items that are not selected; 0 means light gray */
    gw_color selected;    /* The selected item; 0 means white */
    gw_color cursor_fill; /* Color of the cursor bar; 0 means navy */
    uint8_t no_wrap;      /* Nonzero: the cursor does not wrap around at the ends */
    uint8_t moved;        /* Written by gw_menu_update: the cursor moved in this frame (play the sound for moving) */
} gw_menu;

#define GW_MENU_NONE   (-1) /* Nothing was chosen in this frame */
#define GW_MENU_CANCEL (-2) /* B was pressed */

/* Reads the buttons: up and down move the cursor (repeating while held), A or START returns the index of the selected
 * item, B returns GW_MENU_CANCEL, otherwise GW_MENU_NONE. */
int32_t gw_menu_update(gw_menu *menu);
/* Draw the menu: the cursor bar and the text of the items. */
void gw_menu_draw(const gw_menu *menu);

GW_EXTERN_C_END

#endif
