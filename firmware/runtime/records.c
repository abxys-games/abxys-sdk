#include "runtime/records.h"

#include "gw/gwp.h"
#include "hal/hal.h"
#include "services/log.h"
#include "services/save.h"

#include <string.h>

/* 槽 4 的内容。结构变了就升 STORE_VERSION；正式发布前不做兼容，读到别的版本当作还没有纪录。 */
#define STORE_MAGIC   0x43525747u /* "GWRC" */
#define STORE_VERSION 3u
#define STORE_BESTS   16u /* 比模式的上限多一倍：游戏去掉、改名的模式留着的纪录满了才挤掉 */

typedef struct store_best {
    char id[GWP_RECORD_ID_LEN]; /* 模式的 id；空表示这一项没用 */
    uint32_t balance;           /* 这份个人最佳是哪个平衡版本的 */
    int32_t best;
    uint32_t day;               /* 每日一局：这份个人最佳是哪天（UTC）的，过了这天就不算 */
} store_best;

typedef struct store {
    uint32_t magic, version;
    store_best best[STORE_BESTS];
    char unlocked[GWP_RECORD_ACHIEVEMENTS][GWP_RECORD_ID_LEN]; /* 解锁了的成就的 id；空表示这一项没用 */
    char last_mode[GWP_RECORD_ID_LEN]; /* 上一次开局的模式：纪录面板和主菜单的详情先显示它 */
} store;

/* docs/records-ui.md 的“颜色和图标” */
#define COLOR_BEST  0xFFCC33u /* 金 */
#define COLOR_WORLD 0x7FD4FFu /* 冰蓝 */
#define COLOR_RIVAL 0xFF7A59u /* 珊瑚 */

HAL_BULK_BSS static gwp_mode modes[GWP_RECORD_MODES];
HAL_BULK_BSS static gwp_achievement achievements[GWP_RECORD_ACHIEVEMENTS];
static gwp_lines lines; /* 游戏自己加的挑战的话；没有时 count 为 0 */
HAL_BULK_BSS static store st;
static uint32_t mode_count, achievement_count, game_fps = 60;
static uint32_t section_at, section_size; /* 纪录段在文件里的位置：界面要的文字用到时才读 */
static int loaded;       /* st 读过了 */
static int32_t run_mode; /* begin 了、还没上报的模式；-1 表示没有 */
static int quiet;        /* 重放：不报给服务 */
static uint32_t today;   /* 每日一局的日期（hal_utc_day），游戏开始时定下；重放时换成录下的 */
static char game_path[200]; /* 游戏包的路径（同 SHELL_PATH_MAX） */
static records_outcome outcome;
static uint8_t unlocks[8]; /* 等着出牌子的成就 */
static uint32_t unlock_head, unlock_count;

__attribute__((weak)) void records_scored(const char *path, const char *mode, int32_t score)
{
    (void)path;
    (void)mode;
    (void)score;
}

__attribute__((weak)) void records_achieved(const char *path, const char *achievement)
{
    (void)path;
    (void)achievement;
}

__attribute__((weak)) int records_board_get(const char *path, const char *mode, uint32_t balance, records_board *out)
{
    (void)path;
    (void)mode;
    (void)balance;
    (void)out;
    return 0;
}

__attribute__((weak)) int records_fetch(const char *path, const char *mode)
{
    (void)path;
    (void)mode;
    return -1;
}

__attribute__((weak)) int records_fetched(records_detail *out)
{
    (void)out;
    return -1;
}

__attribute__((weak)) int records_challenge(const char *path, int what, uint32_t code, const char *mode, uint32_t line, int leave)
{
    (void)path;
    (void)what;
    (void)code;
    (void)mode;
    (void)line;
    (void)leave;
    return -1;
}

__attribute__((weak)) int records_challenged(records_rooms *out)
{
    (void)out;
    return RECORDS_ERR_FAIL;
}

void records_silence(void) { quiet = 1; }

void records_set_today(uint32_t day) { today = day; }

uint32_t records_today(void) { return today; }

int records_start(const char *path, uint32_t offset, uint32_t size, uint32_t fps)
{
    mode_count = achievement_count = 0;
    memset(&lines, 0, sizeof(lines));
    section_at = offset;
    section_size = size;
    loaded = 0;
    run_mode = -1;
    quiet = 0;
    today = hal_utc_day();
    memset(&outcome, 0, sizeof(outcome));
    unlock_head = unlock_count = 0;
    game_path[0] = '\0'; /* Host Runtime 没有游戏包：path 为 NULL */
    if (path != 0) {
        strncpy(game_path, path, sizeof(game_path) - 1u);
        game_path[sizeof(game_path) - 1u] = '\0';
    }
    game_fps = fps == 30 ? 30u : 60u;
    if (size == 0) {
        return 0;
    }
    static hal_file f;
    gwp_records head;
    uint32_t n;
    int ok = hal_file_open(&f, path, HAL_OPEN_READ) == 0;
    if (!ok) {
        log_printf("records: cannot open %s\n", path);
        return -1;
    }
    ok = size >= sizeof(head) && hal_file_seek(&f, offset) == 0 && hal_file_read(&f, &head, sizeof(head), &n) == 0 &&
         n == sizeof(head) && head.mode_count <= GWP_RECORD_MODES && head.achievement_count <= GWP_RECORD_ACHIEVEMENTS &&
         sizeof(head) + head.mode_count * sizeof(gwp_mode) + head.achievement_count * sizeof(gwp_achievement) <= size;
    if (ok && head.mode_count != 0) {
        uint32_t len = head.mode_count * (uint32_t)sizeof(gwp_mode);
        ok = hal_file_read(&f, modes, len, &n) == 0 && n == len;
    }
    if (ok && head.achievement_count != 0) {
        uint32_t len = head.achievement_count * (uint32_t)sizeof(gwp_achievement);
        ok = hal_file_read(&f, achievements, len, &n) == 0 && n == len;
    }
    for (uint32_t i = 0; ok && i < head.achievement_count; i++) {
        achievements[i].id[GWP_RECORD_ID_LEN - 1] = '\0';
    }
    /* 挑战的话：早先的 gw 打的包没有这一块，魔数对不上就是没有 */
    if (ok && sizeof(head) + head.mode_count * sizeof(gwp_mode) + head.achievement_count * sizeof(gwp_achievement) + sizeof(lines) <= size &&
        (hal_file_read(&f, &lines, sizeof(lines), &n) != 0 || n != sizeof(lines) || lines.magic != GWP_LINES_MAGIC ||
         lines.count > GWP_CHALLENGE_LINES)) {
        memset(&lines, 0, sizeof(lines));
    }
    (void)hal_file_close(&f);
    if (!ok) {
        log_printf("records: the records section is damaged\n");
        return -1;
    }
    for (uint32_t i = 0; i < head.mode_count; i++) {
        modes[i].id[GWP_RECORD_ID_LEN - 1] = '\0';
        if (modes[i].grade_count > GWP_RECORD_GRADES) {
            modes[i].grade_count = GWP_RECORD_GRADES;
        }
        for (uint32_t k = 0; k < GWP_RECORD_GRADES; k++) {
            modes[i].grades[k][GWP_GRADE_LEN - 1] = '\0';
        }
    }
    mode_count = head.mode_count;
    achievement_count = head.achievement_count;
    return 0;
}

/* 第一次用到时读槽 4；读不到或读不懂就从空的开始。 */
static void load(void)
{
    if (loaded) {
        return;
    }
    loaded = 1;
    if (save_load(RECORDS_SLOT, &st, sizeof(st)) != (int32_t)sizeof(st) || st.magic != STORE_MAGIC ||
        st.version != STORE_VERSION) {
        memset(&st, 0, sizeof(st));
        st.magic = STORE_MAGIC;
        st.version = STORE_VERSION;
    }
}

/* 改了纪录：先记下，records_flush 时才写卡。原因：写卡（还要确认写完）在 G&W 上要几十到近百毫秒，
 * 在游戏的那一帧里写就是一次明显的卡顿；代价是游戏中途死机、断电时丢掉这一局刚改的纪录。 */
static int dirty;
static void store_now(void)
{
    dirty = 1;
}

void records_flush(void)
{
    if (!dirty) {
        return;
    }
    dirty = 0;
    if (save_store(RECORDS_SLOT, &st, sizeof(st)) < 0) {
        log_printf("records: cannot save\n");
    }
}

static int same_id(const char *a, const char *b) { return strncmp(a, b, GWP_RECORD_ID_LEN) == 0; }

/* 这个模式在 st 里的那一项；没有时返回 -1。 */
static int32_t find_best(const char *id)
{
    for (uint32_t i = 0; i < STORE_BESTS; i++) {
        if (st.best[i].id[0] != '\0' && same_id(st.best[i].id, id)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int declared_mode(const char *id)
{
    for (uint32_t i = 0; i < mode_count; i++) {
        if (same_id(modes[i].id, id)) {
            return 1;
        }
    }
    return 0;
}

/* 给一个模式找一项来写：已有的、空的，都没有就挤掉一个游戏已经不再声明的模式。 */
static int32_t slot_for(const char *id)
{
    int32_t i = find_best(id);
    for (uint32_t k = 0; i < 0 && k < STORE_BESTS; k++) {
        if (st.best[k].id[0] == '\0') {
            i = (int32_t)k;
        }
    }
    for (uint32_t k = 0; i < 0 && k < STORE_BESTS; k++) {
        if (!declared_mode(st.best[k].id)) {
            i = (int32_t)k;
        }
    }
    return i;
}

/* 这个模式当前平衡版本的个人最佳（每日一局只算今天的）；没有返回 0。 */
static int has_best(const gwp_mode *m, int32_t *best)
{
    int32_t i = find_best(m->id);
    if (i < 0 || st.best[i].balance != m->balance || ((m->flags & GWP_MODE_DAILY) != 0u && st.best[i].day != today)) {
        return 0;
    }
    *best = st.best[i].best;
    return 1;
}

static int beats(const gwp_mode *m, int32_t a, int32_t b) { return m->better == GWP_BETTER_LOWER ? a < b : a > b; }

static int in_range(const gwp_mode *m, int32_t score)
{
    if (score < 0) {
        return 0;
    }
    if (m->display == GWP_DISPLAY_GRADE) {
        return (uint32_t)score >> 16 < m->grade_count && (int32_t)((uint32_t)score & 0xFFFFu) <= m->max;
    }
    return score <= m->max;
}

/* ---- 标签：按清单的显示方式写成 ASCII ---- */

static char *put_str(char *p, char *end, const char *s)
{
    while (*s != '\0' && p < end) {
        *p++ = *s++;
    }
    return p;
}

/* 无符号整数；digits 是至少写几位（补 0），group 为真时每三位加逗号。 */
static char *put_uint(char *p, char *end, uint32_t v, uint32_t digits, int group)
{
    char tmp[16];
    uint32_t n = 0;
    do {
        if (group && n % 4 == 3) {
            tmp[n++] = ',';
        }
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v != 0 || n < digits);
    while (n > 0 && p < end) {
        *p++ = tmp[--n];
    }
    return p;
}

static void format_label(const gwp_mode *m, int32_t score, char *out, uint32_t cap)
{
    char *p = out, *end = out + cap - 1;
    uint32_t v = (uint32_t)score;
    if (m->display == GWP_DISPLAY_TIME) {
        uint32_t cs = (uint32_t)((uint64_t)v * 100u / game_fps); /* 百分之一秒 */
        p = put_uint(p, end, cs / 6000u, 1, 0);
        p = put_str(p, end, ":");
        p = put_uint(p, end, cs / 100u % 60u, 2, 0);
        p = put_str(p, end, ".");
        p = put_uint(p, end, cs % 100u, 2, 0);
    } else if (m->display == GWP_DISPLAY_GRADE) {
        uint32_t g = v >> 16;
        p = put_str(p, end, g < m->grade_count ? m->grades[g] : "?");
        p = put_str(p, end, " ");
        p = put_uint(p, end, v & 0xFFFFu, 1, 1);
    } else {
        p = put_uint(p, end, v, 1, 1);
    }
    *p = '\0';
}

/* 一局的结果（结算条）：新的全球纪录 > 抢回来了 > 新的个人最佳。抢回来了一定也是新的个人最佳（追的人超过的是你的最佳），
 * 所以排在它前面才看得到。离线时只有新的个人最佳。 */
static void settle(uint32_t mode, int32_t score, int had, int32_t best)
{
    const gwp_mode *m = &modes[mode];
    records_board b;
    int online = !quiet && records_board_get(game_path, m->id, m->balance, &b);
    outcome.serial++;
    outcome.open = !quiet;
    outcome.online = online;
    outcome.mode = mode;
    outcome.score = score;
    outcome.kind = RECORDS_PLAIN;
    outcome.gain = 0;
    outcome.rival[0] = '\0';
    outcome.reported = online ? b.reported : 0;
    outcome.room = online && b.has_room;
    outcome.room_rank = online && b.has_room && b.room_has_rank ? b.room_rank : 0;
    if (had && !beats(m, score, best)) {
        return;
    }
    outcome.kind = RECORDS_BEST;
    outcome.gain = had ? (score > best ? score - best : best - score) : -1;
    if (!online) {
        return;
    }
    /* 追的人：这一局超过了他，原来的个人最佳没超过 */
    if (b.has_rival && beats(m, score, b.rival) && !(had && !beats(m, b.rival, best))) {
        outcome.kind = RECORDS_BACK;
        memcpy(outcome.rival, b.rival_name, sizeof(outcome.rival));
        outcome.rival[sizeof(outcome.rival) - 1u] = '\0';
    }
    if (!b.has_record || beats(m, score, b.record)) {
        outcome.kind = RECORDS_WORLD;
    }
}

/* ---- gw_records_api ---- */

static void rec_begin(uint32_t mode)
{
    if (mode >= mode_count) {
        log_printf("records: begin of mode %u, the game declares %u\n", (unsigned)mode, (unsigned)mode_count);
        run_mode = -1;
        return;
    }
    run_mode = (int32_t)mode;
    outcome.open = 0;
    load();
    if (!same_id(st.last_mode, modes[mode].id)) { /* 换了模式才写卡 */
        memcpy(st.last_mode, modes[mode].id, GWP_RECORD_ID_LEN);
        store_now();
    }
}

static int32_t rec_submit(uint32_t mode, int32_t score)
{
    if (mode >= mode_count || run_mode != (int32_t)mode) {
        log_printf("records: score for mode %u without begin\n", (unsigned)mode);
        return -1;
    }
    run_mode = -1;
    const gwp_mode *m = &modes[mode];
    if (!in_range(m, score)) {
        log_printf("records: %s score %d is out of range\n", m->id, (int)score);
        return -1;
    }
    if (!quiet) {
        records_scored(game_path, m->id, score);
    }
    load();
    int32_t best;
    int had = has_best(m, &best);
    settle(mode, score, had, best);
    if (had && !beats(m, score, best)) {
        log_printf("records: %s %d\n", m->id, (int)score);
        return 0;
    }
    int32_t i = slot_for(m->id);
    memset(&st.best[i], 0, sizeof(st.best[i]));
    memcpy(st.best[i].id, m->id, GWP_RECORD_ID_LEN);
    st.best[i].balance = m->balance;
    st.best[i].best = score;
    st.best[i].day = today;
    store_now();
    log_printf("records: %s %d new best\n", m->id, (int)score);
    return (int32_t)GW_RECORD_NEW_BEST;
}

static uint32_t rec_lines(uint32_t mode, gw_record_line *out, uint32_t max)
{
    if (mode >= mode_count || max == 0 || out == 0) {
        return 0;
    }
    load();
    const gwp_mode *m = &modes[mode];
    int32_t best;
    uint32_t n = 0;
    int had = has_best(m, &best);
    if (had) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].kind = GW_LINE_BEST;
        out[n].value = best;
        out[n].color = COLOR_BEST;
        format_label(m, best, out[n].label, sizeof(out[n].label));
        n++;
    }
    /* 要追的：在挑战里时是房间里排在你前面的那个人；不然 24 小时内超过你的人还在你前面时是他，否则是全球纪录
     * （不是你自己的）。重放时没有（不录进录制）。 */
    records_board b;
    if (n < max && !quiet && records_board_get(game_path, m->id, m->balance, &b)) {
        memset(&out[n], 0, sizeof(out[n]));
        if (b.has_room && b.room_has_ahead) {
            out[n].kind = GW_LINE_RIVAL;
            out[n].value = b.room_ahead;
            out[n].color = COLOR_RIVAL;
            out[n].avatar = b.room_ahead_avatar;
        } else if (b.has_rival && (!had || beats(m, b.rival, best))) {
            out[n].kind = GW_LINE_RIVAL;
            out[n].value = b.rival;
            out[n].color = COLOR_RIVAL;
            out[n].avatar = b.rival_avatar;
        } else if (b.has_record && (!had || beats(m, b.record, best))) {
            out[n].kind = GW_LINE_WORLD;
            out[n].value = b.record;
            out[n].color = COLOR_WORLD;
        }
        if (out[n].kind != 0) {
            format_label(m, out[n].value, out[n].label, sizeof(out[n].label));
            n++;
        }
    }
    return n;
}

static int32_t find_unlocked(const char *id)
{
    for (uint32_t i = 0; i < GWP_RECORD_ACHIEVEMENTS; i++) {
        if (st.unlocked[i][0] != '\0' && same_id(st.unlocked[i], id)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int declared_achievement(const char *id)
{
    for (uint32_t i = 0; i < achievement_count; i++) {
        if (same_id(achievements[i].id, id)) {
            return 1;
        }
    }
    return 0;
}

static int32_t rec_unlock(uint32_t achievement)
{
    if (achievement >= achievement_count) {
        return -1;
    }
    load();
    const char *id = achievements[achievement].id;
    if (find_unlocked(id) >= 0) {
        return 0;
    }
    int32_t free_at = -1;
    for (uint32_t i = 0; free_at < 0 && i < GWP_RECORD_ACHIEVEMENTS; i++) {
        if (st.unlocked[i][0] == '\0' || !declared_achievement(st.unlocked[i])) {
            free_at = (int32_t)i; /* 空的，或者游戏已经不再声明的成就 */
        }
    }
    if (free_at < 0) {
        return -1; /* 声明最多 64 个，走不到这里 */
    }
    memcpy(st.unlocked[free_at], id, GWP_RECORD_ID_LEN);
    store_now();
    log_printf("records: achievement %s\n", id);
    if (!quiet) {
        records_achieved(game_path, id);
        if (unlock_count < sizeof(unlocks)) {
            unlocks[(unlock_head + unlock_count++) % sizeof(unlocks)] = (uint8_t)achievement;
        }
    }
    return 1;
}

static int32_t rec_unlocked(uint32_t achievement)
{
    if (achievement >= achievement_count) {
        return -1;
    }
    load();
    return find_unlocked(achievements[achievement].id) >= 0 ? 1 : 0;
}

static uint32_t rec_today(void) { return today; }

const gw_records_api records_api = {sizeof(gw_records_api), rec_begin, rec_submit, rec_lines, rec_unlock, rec_unlocked, rec_today};

/* ---- 系统界面用 ---- */

uint32_t records_mode_count(void) { return mode_count; }
uint32_t records_achievement_count(void) { return achievement_count; }
const gwp_mode *records_mode(uint32_t i) { return i < mode_count ? &modes[i] : 0; }
const gwp_achievement *records_achievement(uint32_t i) { return i < achievement_count ? &achievements[i] : 0; }
const char *records_path(void) { return game_path; }
uint32_t records_fps(void) { return game_fps; }
const records_outcome *records_last(void) { return &outcome; }

void records_text(const uint32_t texts[2], int zh, char *out, uint32_t cap)
{
    uint32_t off = zh && texts[1] != 0 ? texts[1] : texts[0], n = 0;
    out[0] = '\0';
    if (off == 0 || off >= section_size || cap < 2u) {
        return;
    }
    static hal_file f;
    if (hal_file_open(&f, game_path, HAL_OPEN_READ) != 0) {
        return;
    }
    uint32_t len = section_size - off < cap - 1u ? section_size - off : cap - 1u;
    if (hal_file_seek(&f, section_at + off) == 0 && hal_file_read(&f, out, len, &n) == 0) {
        out[n] = '\0';
    } else {
        out[0] = '\0';
    }
    (void)hal_file_close(&f);
}

/* 平台的 8 句挑战的话（docs/records-ui.md 的“发起挑战和挑战码”）：英文、中文。 */
static const char *const platform_lines[RECORDS_PLATFORM_LINES][2] = {
    {"Think you can beat this?", "来比比？"},
    {"Your move.", "该你了。"},
    {"Catch me if you can.", "追得上我吗？"},
    {"Loser buys the drinks.", "输了的请喝奶茶。"},
    {"Who's on top today?", "今天谁第一？"},
    {"Don't hold back.", "别客气，全力来。"},
    {"Everyone's in but you.", "就差你了。"},
    {"24 hours. Bring it.", "24 小时，放马过来。"},
};

uint32_t records_phrase_count(void) { return RECORDS_PLATFORM_LINES + lines.count; }

void records_phrase(uint32_t i, int zh, char *out, uint32_t cap)
{
    out[0] = '\0';
    if (i < RECORDS_PLATFORM_LINES) {
        const char *s = platform_lines[i][zh ? 1 : 0];
        uint32_t n = 0;
        while (s[n] != '\0' && n + 1u < cap) {
            out[n] = s[n];
            n++;
        }
        out[n] = '\0';
    } else if (i - RECORDS_PLATFORM_LINES < lines.count) {
        records_text(lines.text[i - RECORDS_PLATFORM_LINES], zh, out, cap);
    }
}

int records_best(uint32_t mode, int32_t *best)
{
    if (mode >= mode_count) {
        return 0;
    }
    load();
    return has_best(&modes[mode], best);
}

int records_is_unlocked(uint32_t achievement) { return rec_unlocked(achievement) == 1; }

void records_format(uint32_t mode, int32_t score, char *out, uint32_t cap)
{
    if (mode >= mode_count) {
        out[0] = '\0';
        return;
    }
    format_label(&modes[mode], score, out, cap);
}

int records_beats(uint32_t mode, int32_t a, int32_t b) { return mode < mode_count && beats(&modes[mode], a, b); }

uint32_t records_last_mode(void)
{
    load();
    for (uint32_t i = 0; i < mode_count; i++) {
        if (same_id(modes[i].id, st.last_mode)) {
            return i;
        }
    }
    return 0;
}

int records_board_of(uint32_t mode, records_board *out)
{
    return mode < mode_count && records_board_get(game_path, modes[mode].id, modes[mode].balance, out);
}

int records_next_unlock(uint32_t *achievement)
{
    if (unlock_count == 0) {
        return 0;
    }
    *achievement = unlocks[unlock_head];
    unlock_head = (unlock_head + 1u) % sizeof(unlocks);
    unlock_count--;
    return 1;
}

int records_open(const char *path, const char *id)
{
    static hal_file f;
    gwp_header h;
    uint32_t n, offset = 0, size = 0;
    if (hal_file_open(&f, path, HAL_OPEN_READ) != 0) {
        return -1;
    }
    int ok = hal_file_read(&f, &h, sizeof(h), &n) == 0 && n == sizeof(h) && h.magic == GWP_MAGIC && h.section_count <= 64u;
    for (uint32_t i = 0; ok && i < h.section_count && size == 0; i++) {
        gwp_section sec;
        ok = hal_file_seek(&f, h.section_offset + i * (uint32_t)sizeof(sec)) == 0 && hal_file_read(&f, &sec, sizeof(sec), &n) == 0 &&
             n == sizeof(sec);
        if (ok && sec.type == GWP_SECTION_RECORDS) {
            offset = sec.offset;
            size = sec.size;
        }
    }
    (void)hal_file_close(&f);
    if (!ok || size == 0 || save_select(id) != 0) {
        mode_count = achievement_count = 0;
        return -1;
    }
    return records_start(path, offset, size, h.fps) == 0 && (mode_count != 0 || achievement_count != 0) ? 0 : -1;
}
