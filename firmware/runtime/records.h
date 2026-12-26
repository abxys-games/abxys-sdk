/* 纪录：游戏的个人最佳和成就（gw_api.h 的 gw_records_api，规则见 docs/records.md）。
 * 声明来自游戏包的纪录段（gwp.h 的 gwp_records）；个人最佳和成就存在当前存档目录的槽 4，第一次用到时才读，
 * 所以重放录制时换了存档目录也读得对。槽 4 和游戏的存档一样录进录制、跟着备份和删除。 */
#ifndef GWGO_RECORDS_H
#define GWGO_RECORDS_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw/gwp.h"

#define RECORDS_SLOT 4u /* 存档目录里归系统的槽，游戏的 storage 读写不到 */

/* 换游戏时调用：从 path 的 offset 处读纪录段（size 为 0 表示游戏没有声明）；fps 用来把帧数显示成时间。
 * 段不完整时记一行日志、按没有声明处理，返回 -1。 */
int records_start(const char *path, uint32_t offset, uint32_t size, uint32_t fps);

/* 把改过的纪录写进卡（退出游戏、打开系统菜单、休眠时，换游戏前）：游戏运行中改了纪录只记在内存里，免得写卡卡住那一帧。 */
void records_flush(void);

/* 重放录制时调用：这一次运行的成绩和成就不报给服务。下一次 records_start 恢复。 */
void records_silence(void);

/* 每日一局的日期（gw_records_api.today）：records_start 时取 hal_utc_day()，录进录制；重放时换成录下的。 */
uint32_t records_today(void);
void records_set_today(uint32_t day);

/* 能联网的掌机端接上这两个，把成绩和成就报给服务（modules/store 的 policy.c，docs/device-api.md 的“纪录”）；
 * 默认什么也不做（弱定义）。path 是游戏包，score 是在范围内的一局（不只是新的个人最佳），achievement 是新解锁的。 */
void records_scored(const char *path, const char *mode, int32_t score);
void records_achieved(const char *path, const char *achievement);

extern const gw_records_api records_api;

/* ---- 能联网的掌机端给的榜（modules/store 的 policy.c，docs/device-api.md 的“纪录”） ---- */

/* 一个模式在当前平衡版本下的榜单摘要（上次同步或这一次运行里上报带回的），加上追的人。 */
typedef struct records_board {
    uint8_t has_record, has_best, has_rival;
    int32_t record;                     /* 全球纪录 */
    int32_t best;                       /* 账号的个人最佳（各台掌机里最好的） */
    int32_t rival;                      /* 追的人现在的个人最佳 */
    uint32_t rank, players;             /* 全球榜的名次（0 是没有成绩）和人数 */
    uint32_t today_rank, today_players; /* 今日榜 */
    uint32_t rival_avatar;              /* 追的人的像素头像种子 */
    char rival_name[48];
    uint32_t reported;                  /* 这一次运行里收到这个榜的上报结果的次数：变了就是又报完了一局 */
    /* 账号在这个模式正在进行的挑战（docs/device-api.md 的“挑战”）：has_room 为 0 时没有 */
    uint8_t has_room, room_has_rank, room_has_ahead;
    uint32_t room_code, room_members, room_rank; /* 你在房间里的名次（room_has_rank：有成绩了） */
    uint32_t room_left;                         /* 还剩多少秒 */
    int32_t room_score, room_ahead;             /* 你在房间里的成绩、排在你前面的那个人的成绩 */
    uint32_t room_ahead_avatar;
    char room_ahead_name[48];
} records_board;

/* path 这款游戏 mode 模式的榜：离线、没绑定、开发版或者没有时返回 0。每帧都可能调用，要快。弱定义返回 0。 */
int records_board_get(const char *path, const char *mode, uint32_t balance, records_board *out);

/* 纪录面板要的榜（GET /api/device/board）：前三名、你前面的那个人和你自己，全球和今日各一份。 */
#define RECORDS_ROWS 5u
typedef struct records_row {
    uint32_t rank;
    int32_t score;
    uint32_t avatar;
    uint8_t me;
    char name[48];
} records_row;

typedef struct records_detail {
    uint32_t players[2]; /* 0 全球，1 今日 */
    uint32_t count[2];
    records_row rows[2][RECORDS_ROWS];
    uint32_t achievers;  /* 这款游戏的玩家数 */
    uint32_t achieved[GWP_RECORD_ACHIEVEMENTS]; /* 每个成就（声明的下标）有几个人解锁了 */
} records_detail;

/* 开始取 path 这款游戏 mode 模式的面板数据，返回 0；离线、没绑定时返回 -1。records_fetched 看结果：1 取到了（*out 有效），
 * 0 还在取，-1 失败。都是弱定义（返回 -1）。 */
int records_fetch(const char *path, const char *mode);
int records_fetched(records_detail *out);

/* ---- 挑战（docs/device-api.md 的“挑战”）：能联网的掌机端给，都是弱定义（离线） ---- */

typedef struct records_room {
    uint32_t code;         /* 4 位数 */
    char mode[GWP_RECORD_ID_LEN];
    char owner[48];        /* 发起人 */
    uint32_t owner_avatar;
    int32_t target;        /* 发起人的个人最佳 */
    uint32_t line;         /* 那句话（records_phrase 的下标） */
    uint32_t members;
    uint32_t left;         /* 还剩多少秒（取到的时候） */
    /* 你在的那一场才有： */
    uint32_t rank;         /* 你的名次，0 是还没有成绩 */
    int32_t score;
    uint32_t scored;       /* 有成绩的人数 */
    uint8_t has_ahead;
    int32_t ahead;         /* 排在你前面的那个人的成绩 */
    char ahead_name[48];
    uint32_t count;
    records_row rows[RECORDS_ROWS]; /* 房间榜：前三名、你前面的那个人和你 */
    char url[128];         /* 挑战页的地址（二维码） */
} records_room;

#define RECORDS_OPEN_ROOMS 4u
typedef struct records_rooms {
    uint8_t has_mine;
    records_room mine;     /* 你在的那一场（发起、加入的结果也在这里） */
    uint32_t count;
    records_room open[RECORDS_OPEN_ROOMS]; /* 这款游戏别的正在进行的挑战；按码查到的那一场放在 open[0] */
    uint32_t busy;         /* RECORDS_ERR_BUSY：你在的那一场的码 */
} records_rooms;

enum { RECORDS_LIST, RECORDS_FIND, RECORDS_CREATE, RECORDS_JOIN };
enum {
    RECORDS_ERR_FAIL = -1,   /* 网络、服务出错，或者离线 */
    RECORDS_ERR_NONE = -2,   /* 没有这场挑战（或者已经结束） */
    RECORDS_ERR_FULL = -3,   /* 满 100 人了 */
    RECORDS_ERR_BUSY = -4,   /* 已经在这款游戏的另一场挑战里（busy 是它的码） */
    RECORDS_ERR_NOBEST = -5, /* 没有个人最佳，发起不了 */
    RECORDS_ERR_UNBOUND = -6, /* 这台掌机没绑定 */
};

/* 开始一个挑战的请求，交给纪录线程，一次一个（新的顶掉还没回来的）：path 这款游戏（records_path()），
 * RECORDS_LIST 你在的那一场和正在进行的挑战，RECORDS_FIND code 那一场，RECORDS_CREATE 用 mode、line 发起，
 * RECORDS_JOIN 加入 code；leave 为真时先离开你在的那一场。返回 0 开始了，-1 离线、没绑定。 */
int records_challenge(const char *path, int what, uint32_t code, const char *mode, uint32_t line, int leave);
/* 结果：1 好了（*out 有效），0 还在做，RECORDS_ERR_* 失败。发起、加入成功后，这款游戏的榜单摘要跟着换成新的挑战。 */
int records_challenged(records_rooms *out);

/* 挑战的话：平台的 8 句，接着游戏清单里的（最多 4 句）。 */
#define RECORDS_PLATFORM_LINES 8u
uint32_t records_phrase_count(void);
void records_phrase(uint32_t i, int zh, char *out, uint32_t cap);

/* ---- 系统界面用（apps/records_ui.c、主菜单） ---- */

uint32_t records_mode_count(void);
uint32_t records_achievement_count(void);
const gwp_mode *records_mode(uint32_t i);
/* 第 i 个成就（定长的部分：id 和 flags）；没有时返回 NULL。 */
const gwp_achievement *records_achievement(uint32_t i);
/* 纪录段里的一段文字（gwp_mode.name 这种两种语言的偏移）：按系统的语言取，没有时取英文，从游戏包里读。 */
void records_text(const uint32_t texts[2], int zh, char *out, uint32_t cap);
/* 这个模式在卡上的个人最佳（当前平衡版本）：有时返回 1。 */
int records_best(uint32_t mode, int32_t *best);
/* 成就解锁了没有。 */
int records_is_unlocked(uint32_t achievement);
/* 成绩按清单的显示方式写成 ASCII（不带单位），同 lines 的标签：58、182,400、1:02.33、S4 182。 */
void records_format(uint32_t mode, int32_t score, char *out, uint32_t cap);
/* a 比 b 好。 */
int records_beats(uint32_t mode, int32_t a, int32_t b);
/* 上一次开局的模式（存在槽 4，跨运行）；没有时是 0（主模式）。 */
uint32_t records_last_mode(void);
/* 这款游戏的榜单摘要（records_board_get），mode 是声明的下标。 */
int records_board_of(uint32_t mode, records_board *out);
/* 游戏包的路径（records_start 给的）和游戏的帧率。 */
const char *records_path(void);
uint32_t records_fps(void);
/* 主菜单上看一款不在运行的游戏：从包里找到纪录段读进来，个人最佳和成就读 /saves/<id>/ 的槽 4。没有声明时返回 -1。 */
int records_open(const char *path, const char *id);

/* 一局的结果（结算条用）：上报一局时定下来，下一次开局时结束。 */
enum { RECORDS_PLAIN, RECORDS_BEST, RECORDS_BACK, RECORDS_WORLD }; /* 没刷新、新的个人最佳、抢回来了、新的全球纪录 */
typedef struct records_outcome {
    uint32_t serial;  /* 这次运行里上报过几局；0 是还没有 */
    int open;         /* 结算中：上报之后、下一次开局之前 */
    int online;       /* 上报时有联网的榜 */
    uint32_t mode;
    int32_t score;
    uint32_t kind;    /* RECORDS_* */
    int32_t gain;     /* RECORDS_BEST：比原来的个人最佳好多少（绝对值，同成绩的单位）；第一次有成绩时 -1 */
    char rival[48];   /* RECORDS_BACK：又超过的那个人 */
    uint32_t reported; /* 上报时榜的 reported：变了就是这一局的排名回来了 */
    int room;          /* 上报时在这个模式的挑战里 */
    uint32_t room_rank; /* 上报之前在房间里的名次（0 是还没有成绩）：结算条写“升到第 N 名” */
} records_outcome;

const records_outcome *records_last(void);

/* 解锁了的成就排队等着出牌子（apps/records_ui.c 取走）：取到时返回 1，id 是声明的下标。 */
int records_next_unlock(uint32_t *achievement);

#endif
