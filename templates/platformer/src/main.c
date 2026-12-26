/* Platformer：左右移动、A 跳跃，收集金币，走到终点旗过关；掉进坑里就结束。
 * 状态：标题（按 START 或 A 开始）→ 游戏 → 过关或失败（按 START 或 A 再来一局）。
 * 位置和速度用 16.16 定点数（gw_fixed），逻辑只按帧计数，桌面和设备上结果完全相同。
 * 关卡画在 assets/level.txt 里（文本地图）；碰撞、镜头和按键缓冲用 SDK 的工具库。
 * 画面用形状（gw_fill_shape）和平滑字画：像素一层按 1 倍画，高清一层按屏幕的物理像素画（现代风格，不用像素图）；
 * 原生模式下画布高 480，是逻辑高度 240 的 2 倍，坐标、大小都乘 k = 2，字换成按 480 行做的 *_NATIVE。
 * 画面的宽度随屏幕变（逻辑宽度 240 到 427）：比关卡窄时镜头跟着主角走，比关卡宽时关卡在中间；
 * 关卡和规则不变，宽度只影响画什么。 */
#include <gw/gw.h>
#include <stdio.h>

#include "assets.h" /* gw 根据 assets/ 生成：ASSET_名字 是资源的句柄 */
#include "game.h"

#define TILE 16
#define COLS ASSET_LEVEL_W /* 关卡的大小来自生成的 assets.h */
#define ROWS ASSET_LEVEL_H
_Static_assert(COLS * TILE == LEVEL_W, "LEVEL_W in game.h must match assets/level.txt");
#define WALK_SPEED GW_FX(2)    /* 每帧 2 像素 */
#define GRAVITY GW_FX(0.375)
#define JUMP_SPEED GW_FX(-6.5) /* 最高跳起约 56 像素，比 3 块砖稍高 */
#define MAX_FALL GW_FX(8)
#define JUMP_BUFFER 4          /* 落地前 4 帧内按的跳跃，落地时照样起跳 */

enum { STATE_TITLE, STATE_PLAY, STATE_WIN, STATE_OVER };

static uint16_t map[ROWS * COLS]; /* 关卡的格子：0 空、1 地面、2 砖块（gw_map_load 读进来） */
static uint8_t coin_at[ROWS * COLS];
/* 地图的碰撞信息：非 0 的瓦片都实心，画面左右两边是墙，上面和下面（坑）是空的。 */
static const gw_tilemap level = {0, COLS, ROWS, TILE, TILE, 0, TOP, 1, 0, GW_EDGE_LEFT | GW_EDGE_RIGHT, 0, map};
static gw_fixed hero_x, hero_y, vel_y; /* (x, y) 是碰撞框左上角 */
static int32_t on_ground, facing_left, walk_frames;
static int32_t state, score, coins_total, flag_col, flag_row;
static gw_camera cam; /* 只管画面：跟着主角，不影响玩法 */
static int32_t k = 1; /* 画的倍数：原生模式 2，其他 1（每帧在 game_render 开头定） */

int hits(int32_t px, int32_t py)
{
    return gw_box_hits(&level, px, py, HERO_W, HERO_H);
}

void new_game(void)
{
    static gw_map_object things[ASSET_LEVEL_OBJECTS];
    gw_map_load(ASSET_LEVEL, map, ROWS * COLS);
    int32_t n = gw_map_objects(ASSET_LEVEL, things, ASSET_LEVEL_OBJECTS);
    score = 0;
    coins_total = 0;
    for (int32_t i = 0; i < ROWS * COLS; i++) {
        coin_at[i] = 0;
    }
    for (int32_t i = 0; i < n; i++) {
        int32_t c = things[i].col, r = things[i].row;
        if (things[i].kind == 'o') {
            coin_at[r * COLS + c] = 1;
            coins_total++;
        } else if (things[i].kind == 'P') {
            hero_x = gw_fx_from_int(c * TILE + (TILE - HERO_W) / 2);
            hero_y = gw_fx_from_int(TOP + r * TILE);
        } else if (things[i].kind == 'F') {
            flag_col = c;
            flag_row = r;
        }
    }
    vel_y = 0;
    on_ground = 1;
    facing_left = 0;
    walk_frames = 0;
    /* 镜头按逻辑坐标算：原生画布的宽度除以 2 才是逻辑宽度（原生的三档都比关卡宽，关卡在中间）。 */
    gw_camera_init(&cam, (int32_t)gw_width() / (gw_screen_mode() == GW_SCREEN_NATIVE ? 2 : 1), ROWS * TILE, LEVEL_W, ROWS * TILE);
    gw_camera_center(&cam, gw_fx_floor(hero_x), 0);
}

void game_init(void)
{
    gw_preload_all(ASSET_COUNT); /* 现在就把字体和音效读进内存，免得第一次用到的那一帧去读存储卡 */
    new_game();
    state = STATE_TITLE;
}

/* 先横着走、再竖着走，被瓦片挡住时贴着它停下（gw_move_box）。 */
static void move_hero(gw_fixed vel_x)
{
    vel_y = gw_min(vel_y + GRAVITY, MAX_FALL);
    uint32_t hit = gw_move_box(&level, &hero_x, &hero_y, HERO_W, HERO_H, vel_x, vel_y);
    if (hit & (GW_HIT_UP | GW_HIT_DOWN)) {
        vel_y = 0; /* 落地或者头碰到砖块 */
    }
    on_ground = gw_box_on_ground(&level, hero_x, hero_y, HERO_W, HERO_H);
    if (on_ground && vel_y > 0) {
        vel_y = 0;
        hero_y = gw_fx_from_int(gw_fx_floor(hero_y));
    }
}

static void collect(void)
{
    int32_t px = gw_fx_floor(hero_x), py = gw_fx_floor(hero_y) - TOP;
    int32_t c0 = px / TILE, c1 = (px + HERO_W - 1) / TILE, r0 = py / TILE, r1 = (py + HERO_H - 1) / TILE;
    for (int32_t r = r0; r <= r1; r++) {
        for (int32_t c = c0; c <= c1; c++) {
            if (r < 0 || r >= ROWS || c < 0 || c >= COLS) {
                continue;
            }
            if (coin_at[r * COLS + c]) {
                coin_at[r * COLS + c] = 0;
                score++;
                gw_play_sfx(ASSET_PICKUP, 1, 255);
            }
            if (c == flag_col && r == flag_row) {
                state = STATE_WIN;
            }
        }
    }
}

void game_update(void)
{
    uint32_t pressed = gw_pressed(), held = gw_held();
    if (state != STATE_PLAY) {
        if (pressed & (GW_BUTTON_START | GW_BUTTON_A)) {
            new_game();
            state = STATE_PLAY;
        }
    } else {
        gw_fixed vel_x = 0;
        if (held & GW_BUTTON_LEFT) {
            vel_x = -WALK_SPEED;
            facing_left = 1;
        } else if (held & GW_BUTTON_RIGHT) {
            vel_x = WALK_SPEED;
            facing_left = 0;
        }
        if (on_ground && gw_buffered(GW_BUTTON_A, JUMP_BUFFER)) {
            vel_y = JUMP_SPEED;
            gw_play_sfx(ASSET_JUMP, 0, 255);
        }
        move_hero(vel_x);
        walk_frames = vel_x != 0 && on_ground ? walk_frames + 1 : 0;
        collect();
        gw_camera_follow(&cam, gw_fx_floor(hero_x) + HERO_W / 2, 0);
        if (gw_fx_floor(hero_y) > GW_SCREEN_HEIGHT) {
            state = STATE_OVER; /* 掉进坑里 */
        }
    }
    gw_export_int("state", state);
    gw_export_int("x", gw_fx_floor(hero_x));
    gw_export_int("y", gw_fx_floor(hero_y));
    gw_export_int("on_ground", on_ground);
    gw_export_int("score", score);
}

enum { TILE_GROUND = 1, TILE_BRICK = 2 };

static gw_fixed fx(int32_t v) { return gw_fx_from_int(v); }
/* 关卡里的长度（16.16）换成画面上的：乘这一帧的倍数。 */
static gw_fixed S(gw_fixed v) { return v * k; }

static void shape_rect(gw_fixed x, gw_fixed y, gw_fixed w, gw_fixed h, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_rect(S(x), S(y), S(w), S(h), S(r), c);
    gw_fill_shape(&s);
}

/* 一行平滑字，以 cx 为中心，y 是行顶，带一点阴影，在天空上也看得清。 */
static void text_center(gw_handle font, int32_t cx, int32_t y, const char *str, gw_color c)
{
    gw_text_draw d = gw_text_draw_new(fx(cx) - gw_text_width_ex(font, str) / 2, fx(y), c);
    d.flags = GW_TEXT_SHADOW;
    d.shadow = GW_RGB(0x10, 0x20, 0x40);
    gw_text_ex(font, str, &d);
}

static int32_t solid(int32_t c, int32_t r)
{
    return c >= 0 && c < COLS && r >= 0 && r < ROWS && map[r * COLS + c] != 0;
}

/* 天空：一条条横带从上到下变亮。大块的面用 gw_fill_rect（不透明、最便宜）；带抗锯齿的形状按半透明算绘制量，
 * 只用在小东西上（见 AGENTS.md 的预算）。 */
static void draw_sky(void)
{
    const int32_t bands = 60, h = (int32_t)gw_height() / bands; /* 一条 4 行（原生 8 行），颜色每条只差一点，看不出台阶 */
    for (int32_t i = 0; i < bands; i++) {
        int32_t t = i * 255 / (bands - 1);
        gw_fill_rect(0, i * h, gw_width(), i == bands - 1 ? (int32_t)gw_height() - i * h : h,
                     GW_RGB(0x5A + (0xB4 - 0x5A) * t / 255, 0x9C + (0xDC - 0x9C) * t / 255, 0xF0 + (0xFA - 0xF0) * t / 255));
    }
}

static void draw_tiles(void)
{
    for (int32_t r = 0; r < ROWS; r++) {
        for (int32_t c = 0; c < COLS; c++) {
            int32_t x = c * TILE, y = TOP + r * TILE;
            if (map[r * COLS + c] == TILE_GROUND) {
                gw_fill_rect(x * k, y * k, TILE * k, TILE * k, GW_RGB(0x8A, 0x5A, 0x3A)); /* 土 */
                if (!solid(c, r - 1)) { /* 上面是空的：铺一层草，两端圆角 */
                    gw_fixed left = fx(x) - (solid(c - 1, r) ? GW_FX(3) : 0), right = fx(x + TILE) + (solid(c + 1, r) ? GW_FX(3) : 0);
                    shape_rect(left, fx(y), right - left, GW_FX(5), GW_FX(2.5), GW_RGB(0x5C, 0xC0, 0x4A));
                }
            } else if (map[r * COLS + c] == TILE_BRICK) {
                gw_shape b = gw_shape_rect(S(fx(x) + GW_FX(0.5)), S(fx(y) + GW_FX(0.5)), S(GW_FX(15)), S(GW_FX(15)), S(GW_FX(3)), GW_RGB(0xE8, 0x8A, 0x3C));
                b.paint = GW_PAINT_LINEAR; /* 上亮下暗 */
                b.color1 = GW_RGB(0xC0, 0x5E, 0x28);
                b.gy0 = S(fx(y));
                b.gy1 = S(fx(y + TILE));
                gw_fill_shape(&b);
                gw_shape line = gw_shape_line(S(fx(x) + GW_FX(3)), S(fx(y) + GW_FX(8)), S(fx(x) + GW_FX(13)), S(fx(y) + GW_FX(8)), S(GW_FX(1)), GW_RGB(0xA8, 0x4C, 0x20));
                gw_fill_shape(&line);
            }
        }
    }
}

static void draw_coin(int32_t i)
{
    /* 上下浮动：每 64 帧一个来回，相邻的金币错开。 */
    uint32_t t = (gw_frame() + (uint32_t)i * 8u) % 64u;
    gw_fixed bob = (gw_fixed)((t < 32u ? t : 64u - t) * (uint32_t)GW_FX(0.0625)) - GW_FX(1);
    gw_fixed cx = fx((i % COLS) * TILE + TILE / 2), cy = fx(TOP + (i / COLS) * TILE + TILE / 2) + bob;
    gw_shape coin = gw_shape_circle(S(cx), S(cy), S(GW_FX(4.5)), GW_RGB(0xFF, 0xE0, 0x50));
    coin.paint = GW_PAINT_RADIAL;
    coin.color1 = GW_RGB(0xE0, 0x9A, 0x10);
    coin.gx0 = S(cx - GW_FX(1.5));
    coin.gy0 = S(cy - GW_FX(1.5));
    coin.gx1 = S(GW_FX(6));
    gw_fill_shape(&coin);
    shape_rect(cx - GW_FX(0.75), cy - GW_FX(2.5), GW_FX(1.5), GW_FX(5), GW_FX(0.75), GW_RGB(0xFF, 0xF4, 0xB0));
}

static void draw_flag(void)
{
    gw_fixed x = fx(flag_col * TILE + 4), top = fx(TOP + flag_row * TILE - 8), bottom = fx(TOP + (flag_row + 1) * TILE);
    gw_shape pole = gw_shape_line(S(x), S(top), S(x), S(bottom), S(GW_FX(1.5)), GW_RGB(0xE8, 0xEC, 0xF0));
    gw_fill_shape(&pole);
    gw_shape cloth = gw_shape_new(GW_SHAPE_TRIANGLE, GW_RGB(0xF0, 0x4A, 0x5A));
    cloth.x0 = S(x + GW_FX(1));
    cloth.y0 = S(top);
    cloth.x1 = S(x + GW_FX(11));
    cloth.y1 = S(top + GW_FX(4));
    cloth.x2 = S(x + GW_FX(1));
    cloth.y2 = S(top + GW_FX(8));
    gw_fill_shape(&cloth);
}

static void draw_hero(void)
{
    /* 走路时身体一上一下；在空中拉长一点。 */
    gw_fixed bob = on_ground && (walk_frames / 6) % 2 ? GW_FX(1) : 0, stretch = on_ground ? 0 : GW_FX(1.5);
    gw_fixed x = hero_x, y = hero_y + bob - stretch, h = fx(HERO_H) - bob + stretch;
    shape_rect(x, y, fx(HERO_W), h, GW_FX(5), GW_RGB(0x3C, 0x7C, 0xF0));
    shape_rect(x + GW_FX(1.5), y + GW_FX(1.5), fx(HERO_W) - GW_FX(3), GW_FX(4), GW_FX(2), GW_RGB(0x78, 0xA8, 0xFF)); /* 高光 */
    gw_fixed look = facing_left ? -GW_FX(1.5) : GW_FX(1.5), ex = x + fx(HERO_W / 2) + look;
    for (int side = -1; side <= 1; side += 2) {
        gw_shape white = gw_shape_circle(S(ex + side * GW_FX(2.5)), S(y + GW_FX(6)), S(GW_FX(2)), GW_WHITE);
        gw_fill_shape(&white);
        gw_shape pupil = gw_shape_circle(S(ex + side * GW_FX(2.5) + look / 2), S(y + GW_FX(6.3)), S(GW_FX(1)), GW_RGB(0x14, 0x18, 0x30));
        gw_fill_shape(&pupil);
    }
}

void game_render(void)
{
    int native = gw_screen_mode() == GW_SCREEN_NATIVE;
    gw_handle ui = native ? ASSET_UI_NATIVE : ASSET_UI, title_font = native ? ASSET_TITLE_NATIVE : ASSET_TITLE;
    k = native ? 2 : 1;
    draw_sky();
    gw_set_origin(-gw_fx_floor(cam.x * k), 0); /* 镜头：同 gw_camera_apply(&cam, 0, 0)，只是按倍数 k 移；之后按关卡里的坐标乘 k 画 */
    draw_tiles();
    for (int32_t i = 0; i < ROWS * COLS; i++) {
        if (coin_at[i]) {
            draw_coin(i);
        }
    }
    draw_flag();
    draw_hero();
    gw_set_origin(0, 0); /* 状态栏和文字按画面的坐标画，贴着画面的边 */
    gw_fill_rect(0, 0, gw_width(), TOP * k, GW_RGB(0x14, 0x22, 0x3C));
    char line[32];
    gw_text_draw d = gw_text_draw_new(GW_FX(6) * k, GW_FX(0.5) * k, GW_WHITE);
    snprintf(line, sizeof(line), "Coins %d / %d", (int)score, (int)coins_total);
    gw_text_ex(ui, line, &d);
    const char *title = state == STATE_TITLE ? "Platformer" : state == STATE_WIN ? "You made it!" : state == STATE_OVER ? "Game over" : 0;
    if (title != 0) {
        gw_color c = state == STATE_WIN ? GW_RGB(0xFF, 0xE0, 0x50) : state == STATE_OVER ? GW_RGB(0xFF, 0x6A, 0x5C) : GW_WHITE;
        text_center(title_font, (int32_t)gw_width() / 2, 36 * k, title, c);
        snprintf(line, sizeof(line), "Press %s", gw_button_name(GW_BUTTON_START)); /* 用机身上印的键名 */
        text_center(ui, (int32_t)gw_width() / 2, 76 * k, line, GW_WHITE);
    }
}
