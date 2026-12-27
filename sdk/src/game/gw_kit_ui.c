/* Kit: UI (see gw/kit/ui.h). */
#include "gw/gw.h"

void gw_panel(int32_t x, int32_t y, int32_t w, int32_t h, gw_color fill, gw_color border)
{
    gw_fill_rect(x, y, w, h, fill);
    gw_draw_rect(x, y, w, h, border);
}

void gw_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t value, int32_t max, gw_color fill, gw_color back)
{
    gw_fill_rect(x, y, w, h, back);
    if (max <= 0 || value <= 0 || w <= 0) {
        return;
    }
    if (value > max) {
        value = max;
    }
    gw_fill_rect(x, y, (int32_t)((int64_t)w * value / max), h, fill);
}

#define MENU_DELAY 20u
#define MENU_EVERY 6u

int32_t gw_menu_update(gw_menu *m)
{
    m->moved = 0;
    if (m->count == 0) {
        return GW_MENU_NONE;
    }
    if (m->cursor >= m->count) {
        m->cursor = m->count - 1u;
    }
    uint32_t keys = gw_repeat(MENU_DELAY, MENU_EVERY), before = m->cursor;
    if (keys & GW_BUTTON_UP) {
        m->cursor = m->cursor > 0 ? m->cursor - 1u : m->no_wrap ? 0u : m->count - 1u;
    } else if (keys & GW_BUTTON_DOWN) {
        m->cursor = m->cursor + 1u < m->count ? m->cursor + 1u : m->no_wrap ? m->cursor : 0u;
    }
    m->moved = m->cursor != before;
    uint32_t pressed = gw_pressed();
    if (pressed & (GW_BUTTON_A | GW_BUTTON_START)) {
        return (int32_t)m->cursor;
    }
    if (pressed & GW_BUTTON_B) {
        return GW_MENU_CANCEL;
    }
    return GW_MENU_NONE;
}

void gw_menu_draw(const gw_menu *m)
{
    int32_t height = gw_font_height(m->font);
    int32_t line = m->line_height != 0 ? m->line_height : height + 4;
    int32_t bar = m->cursor_width;
    if (bar == 0) {
        for (uint32_t i = 0; i < m->count; i++) {
            int32_t w = gw_text_width(m->font, m->items[i]);
            if (w > bar) {
                bar = w;
            }
        }
        bar += 16;
    }
    gw_color color = m->color != 0 ? m->color : GW_LIGHT_GRAY, selected = m->selected != 0 ? m->selected : GW_WHITE;
    gw_color fill = m->cursor_fill != 0 ? m->cursor_fill : GW_NAVY;
    for (uint32_t i = 0; i < m->count; i++) {
        int32_t y = m->y + (int32_t)i * line;
        if (i == m->cursor) {
            int32_t left = m->align == GW_ALIGN_CENTER ? m->x - bar / 2 : m->align == GW_ALIGN_RIGHT ? m->x - bar + 8 : m->x - 8;
            gw_fill_rect(left, y - (line - height) / 2, bar, line, fill);
        }
        gw_text_aligned(m->font, m->x, y, m->align, m->items[i], i == m->cursor ? selected : color);
    }
}
