/* Snake：用方向键控制蛇吃苹果，撞到墙或自己就结束。
 * 状态：标题（按 START 或 A 开始）→ 游戏 → 结束（按 START 或 A 再来一局）。
 * 最高分和游戏局数保存在存档槽 0。 */
#include <gw/gw.h>
#include <stdio.h>

#include "assets.h" /* gw 根据 assets/ 生成：ASSET_名字 是资源的句柄 */
#include "game.h"

#define CELL 10
#define COLS 24 /* 场地 240×220：最窄的画面（240）也放得下；画面更宽时场地在中间，两边是背景 */
#define ROWS 22
#define TOP 20 /* 上面 20 像素是分数栏 */
#define MAX_LEN (COLS * ROWS)
#define STEP_FRAMES 6 /* 每 6 帧走一格 */

enum { STATE_TITLE, STATE_PLAY, STATE_OVER };

typedef struct {
    int8_t x, y;
} cell;

typedef struct {
    uint32_t version;
    int32_t best;
    int32_t plays;
} save_data;

static const int8_t DX[4] = {1, 0, -1, 0};
static const int8_t DY[4] = {0, 1, 0, -1};

static cell body[MAX_LEN];
static int len, dir, next_dir, score, state, timer;
static cell food;
static save_data save;

static int on_snake(cell c, int count)
{
    for (int i = 0; i < count; i++) {
        if (body[i].x == c.x && body[i].y == c.y) {
            return 1;
        }
    }
    return 0;
}

static void place_food(void)
{
    do {
        food.x = (int8_t)gw_random_below(COLS);
        food.y = (int8_t)gw_random_below(ROWS);
    } while (on_snake(food, len));
}

static void new_game(void)
{
    len = 3;
    for (int i = 0; i < len; i++) {
        body[i].x = (int8_t)(COLS / 2 - i);
        body[i].y = ROWS / 2;
    }
    dir = next_dir = DIR_RIGHT;
    score = 0;
    timer = 0;
    place_food();
    gw_stop_music();
    state = STATE_PLAY;
}

static void game_over(void)
{
    state = STATE_OVER;
    gw_play_sfx(ASSET_DIE, 1, 255);
    save.plays++;
    if (score > save.best) {
        save.best = score;
    }
    gw_save(0, &save, sizeof(save));
}

int turn(int current, uint32_t held)
{
    /* 不能直接掉头。 */
    if ((held & GW_BUTTON_UP) && current != DIR_DOWN) {
        return DIR_UP;
    }
    if ((held & GW_BUTTON_DOWN) && current != DIR_UP) {
        return DIR_DOWN;
    }
    if ((held & GW_BUTTON_LEFT) && current != DIR_RIGHT) {
        return DIR_LEFT;
    }
    if ((held & GW_BUTTON_RIGHT) && current != DIR_LEFT) {
        return DIR_RIGHT;
    }
    return -1;
}

static void move_snake(void)
{
    dir = next_dir;
    cell head = {(int8_t)(body[0].x + DX[dir]), (int8_t)(body[0].y + DY[dir])};
    int grow = head.x == food.x && head.y == food.y;
    /* 不吃苹果时尾巴会让出位置，所以只和尾巴以外的身体比较。 */
    if (head.x < 0 || head.x >= COLS || head.y < 0 || head.y >= ROWS || on_snake(head, grow ? len : len - 1)) {
        game_over();
        return;
    }
    if (grow) {
        len++;
    }
    for (int i = len - 1; i > 0; i--) {
        body[i] = body[i - 1];
    }
    body[0] = head;
    if (grow) {
        score++;
        gw_play_sfx(ASSET_EAT, 0, 255);
        place_food();
    }
}

void game_init(void)
{
    gw_preload_all(ASSET_COUNT); /* 现在就把图像和音效读进内存，免得第一次用到的那一帧去读存储卡 */
    if (gw_load(0, &save, sizeof(save)) != (int32_t)sizeof(save) || save.version != 1) {
        save.version = 1;
        save.best = 0;
        save.plays = 0;
    }
    gw_play_music(ASSET_THEME, 1);
    state = STATE_TITLE;
}

void game_update(void)
{
    uint32_t pressed = gw_pressed(), held = gw_held();
    if (state != STATE_PLAY) {
        if (pressed & (GW_BUTTON_START | GW_BUTTON_A)) {
            new_game();
        }
    } else {
        int want = turn(dir, held);
        if (want >= 0) {
            next_dir = want;
        }
        if (++timer % STEP_FRAMES == 0) {
            move_snake();
        }
    }
    gw_export_int("state", state);
    gw_export_int("score", score);
    gw_export_int("length", len);
    gw_export_int("head_x", body[0].x);
    gw_export_int("head_y", body[0].y);
    gw_export_int("food_x", food.x);
    gw_export_int("food_y", food.y);
    gw_export_int("best", save.best);
    gw_export_int("plays", save.plays);
}

/* 画面用形状（gw_fill_shape）和平滑字画，不用像素图和点阵字：高清和原生是现代风格（见 AGENTS.md 的“高清和原生”）。
 * 像素和高清一层按逻辑坐标画（像素一层 1 倍，高清一层系统按屏幕的物理像素画）；原生模式下画布高 480，
 * 是逻辑高度 240 的 2 倍，坐标、大小都乘 k = 2，字换成按 480 行做的 ASSET_UI_NATIVE、ASSET_TITLE_NATIVE。 */
static const gw_color BG = GW_RGB(0x0E, 0x14, 0x1F), FIELD = GW_RGB(0x18, 0x27, 0x33);
static const gw_color SNAKE_HEAD = GW_RGB(0xB8, 0xF0, 0x6A), SNAKE_TAIL = GW_RGB(0x2E, 0x9E, 0x5B);
static const gw_color DIM = GW_RGB(0x9A, 0xB0, 0xBC);

/* 这一帧的排版：倍数、场地左上角在画面上的位置、两种字。 */
typedef struct {
    int32_t k, ox, oy;
    int side; /* 分数放在场地两边（宽的原生画布），否则在上面的分数栏 */
    gw_handle ui, title;
} view;

static view layout(void)
{
    view v = {1, 0, TOP, 0, ASSET_UI, ASSET_TITLE};
    if (gw_screen_mode() == GW_SCREEN_NATIVE) {
        v.k = 2;
        v.ui = ASSET_UI_NATIVE;
        v.title = ASSET_TITLE_NATIVE;
        /* 4:3 的画布（640）两边各只剩 80，分数照样放在上面；3:2、16:9 两边宽，分数挪到两边，场地上下居中。 */
        v.side = gw_ratio() != GW_RATIO_4_3;
    }
    v.ox = ((int32_t)gw_width() - COLS * CELL * v.k) / 2;
    v.oy = v.side ? ((int32_t)gw_height() - ROWS * CELL * v.k) / 2 : TOP * v.k;
    return v;
}

static gw_fixed fx(int32_t v) { return gw_fx_from_int(v); }

enum { LEFT, CENTER, RIGHT };

/* 一行平滑字，y 是行顶；align 是 x 在文字的左端、中间还是右端。 */
static void text(gw_handle font, int32_t x, int32_t y, int align, const char *str, gw_color c)
{
    gw_fixed w = gw_text_width_ex(font, str);
    gw_fixed left = align == CENTER ? fx(x) - w / 2 : align == RIGHT ? fx(x) - w : fx(x);
    gw_text_draw d = gw_text_draw_new(left, fx(y), c);
    gw_text_ex(font, str, &d);
}

/* 两种颜色之间按 t（0–256）取中间的颜色。 */
static gw_color mix(gw_color a, gw_color b, int32_t t)
{
    gw_color out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int32_t ca = (int32_t)((a >> shift) & 0xFFu), cb = (int32_t)((b >> shift) & 0xFFu);
        out |= (gw_color)(ca + (cb - ca) * t / 256) << shift;
    }
    return out;
}

static void draw_food(const view *v)
{
    int32_t k = v->k;
    gw_fixed cx = fx(v->ox + (food.x * CELL + CELL / 2) * k), cy = fx(v->oy + (food.y * CELL + CELL / 2) * k);
    gw_blend_add(255);
    gw_shape glow = gw_shape_glow(cx, cy, GW_FX(9) * k, GW_RGB(0x60, 0x18, 0x10));
    gw_fill_shape(&glow);
    gw_blend_none();
    gw_shape apple = gw_shape_circle(cx, cy + GW_FX(0.5) * k, GW_FX(4) * k, GW_RGB(0xF0, 0x4A, 0x3C));
    apple.paint = GW_PAINT_RADIAL; /* 左上亮、右下暗，看起来是圆的 */
    apple.color1 = GW_RGB(0xB0, 0x1E, 0x24);
    apple.gx0 = cx - GW_FX(1.5) * k;
    apple.gy0 = cy - GW_FX(1) * k;
    apple.gx1 = GW_FX(6) * k;
    gw_fill_shape(&apple);
    gw_shape leaf = gw_shape_line(cx, cy - GW_FX(3.5) * k, cx + GW_FX(2) * k, cy - GW_FX(5) * k, GW_FX(1.5) * k, GW_RGB(0x6C, 0xC0, 0x4A));
    gw_fill_shape(&leaf);
}

static void draw_snake(const view *v)
{
    int32_t k = v->k, size = CELL * k;
    for (int i = len - 1; i >= 0; i--) {
        int32_t x = v->ox + body[i].x * size, y = v->oy + body[i].y * size;
        gw_color c = mix(SNAKE_HEAD, SNAKE_TAIL, len > 1 ? i * 256 / (len - 1) : 0);
        gw_shape seg = gw_shape_rect(fx(x) + GW_FX(0.5) * k, fx(y) + GW_FX(0.5) * k, fx(size) - GW_FX(1) * k, fx(size) - GW_FX(1) * k, GW_FX(3) * k, c);
        gw_fill_shape(&seg);
    }
    /* 眼睛朝着前进的方向。 */
    gw_fixed cx = fx(v->ox + body[0].x * size + size / 2), cy = fx(v->oy + body[0].y * size + size / 2);
    for (int side = -1; side <= 1; side += 2) {
        gw_fixed ex = cx + (DX[dir] * GW_FX(1.5) - DY[dir] * side * GW_FX(2.2)) * k;
        gw_fixed ey = cy + (DY[dir] * GW_FX(1.5) + DX[dir] * side * GW_FX(2.2)) * k;
        gw_shape eye = gw_shape_circle(ex, ey, GW_FX(1.2) * k, GW_RGB(0x10, 0x1C, 0x14));
        gw_fill_shape(&eye);
    }
}

/* 分数：上面的分数栏贴着画面左右两边；宽的原生画布上放在场地两边的空地中间，标签小字、数字大字。 */
static void draw_scores(const view *v)
{
    char line[24];
    int32_t k = v->k, w = (int32_t)gw_width();
    if (!v->side) {
        snprintf(line, sizeof(line), "SCORE %d", score);
        text(v->ui, 6 * k, 3 * k, LEFT, line, GW_WHITE);
        snprintf(line, sizeof(line), "BEST %d", (int)save.best);
        text(v->ui, w - 6 * k, 3 * k, RIGHT, line, DIM);
        return;
    }
    int32_t y = v->oy + 40;
    text(v->ui, v->ox / 2, y, CENTER, "SCORE", DIM);
    snprintf(line, sizeof(line), "%d", score);
    text(v->title, v->ox / 2, y + 36, CENTER, line, GW_WHITE);
    text(v->ui, w - v->ox / 2, y, CENTER, "BEST", DIM);
    snprintf(line, sizeof(line), "%d", (int)save.best);
    text(v->title, w - v->ox / 2, y + 36, CENTER, line, DIM);
}

void game_render(void)
{
    /* 画面的宽度随屏幕变（gw_width()）：场地在中间，玩法不受宽度影响。 */
    view v = layout();
    int32_t k = v.k, cx = v.ox + COLS * CELL * k / 2;
    gw_clear(BG);
    /* 大块的面用 gw_fill_rect（不透明、最便宜）；带抗锯齿的形状按半透明算绘制量，只用在小东西上（见 AGENTS.md 的预算）。 */
    gw_fill_rect(v.ox, v.oy, COLS * CELL * k, ROWS * CELL * k, FIELD);
    draw_scores(&v);
    char line[24];
    /* 标题和结束的字按场地顶上的距离排（逻辑坐标乘 k），各种排版都在场地中间。 */
    if (state == STATE_TITLE) {
        text(v.title, cx, v.oy + 50 * k, CENTER, "SNAKE", SNAKE_HEAD);
        snprintf(line, sizeof(line), "Press %s", gw_button_name(GW_BUTTON_START)); /* 用机身上印的键名 */
        text(v.ui, cx, v.oy + 108 * k, CENTER, line, GW_WHITE);
        text(v.ui, cx, v.oy + 128 * k, CENTER, "Arrows to steer", DIM);
        return;
    }
    draw_food(&v);
    draw_snake(&v);
    if (state == STATE_OVER) {
        gw_shape panel = gw_shape_rect(fx(cx - 85 * k), fx(v.oy + 72 * k), GW_FX(170) * k, GW_FX(64) * k, GW_FX(10) * k, GW_BLACK);
        panel.fade0 = 64; /* 半透明，底下的场地透出来 */
        gw_fill_shape(&panel);
        text(v.title, cx, v.oy + 76 * k, CENTER, "Game over", GW_RGB(0xFF, 0x6A, 0x5C));
        snprintf(line, sizeof(line), "Press %s", gw_button_name(GW_BUTTON_START));
        text(v.ui, cx, v.oy + 116 * k, CENTER, line, GW_WHITE);
    }
}
