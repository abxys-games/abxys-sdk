/* .gwp 游戏包的二进制格式（格式版本 1）：文件头和段目录。不兼容的修改要升 GWP_FORMAT。
 * 由 gw pack 生成，设备和工具共用这份定义。所有整数都是小端，结构体按 4 字节对齐，
 * 桌面和设备上的布局完全相同。格式说明见 docs/game-package.md。 */
#ifndef GW_GWP_H
#define GW_GWP_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

#define GWP_MAGIC          0x4B505747u  /* 文件开头的 4 个字节是 "GWPK"，这是按小端读出的值 */
#define GWP_FORMAT         1u
#define GWP_ID_LEN         64u          /* 反向域名，例如 org.example.snake，NUL 补齐 */
#define GWP_NAME_LEN       32u          /* 显示名称，UTF-8，NUL 补齐 */
#define GWP_SECTION_ALIGN  32u          /* 各段按缓存行对齐 */
#define GWP_COVER_WIDTH    128u
#define GWP_COVER_HEIGHT   128u         /* 封面是 128×128 的 RGB565 原始像素 */
#define GWP_COVER_2X_WIDTH  256u
#define GWP_COVER_2X_HEIGHT 256u        /* 大封面是 256×256 的 RGB565 原始像素 */

/* 段类型 */
#define GWP_SECTION_CODE   1u  /* 代码和数据，链接到 0 地址 */
#define GWP_SECTION_RELOC  2u  /* 重定位表：需要加上加载基址的偏移（uint32 数组） */
#define GWP_SECTION_COVER  3u  /* 封面 */
#define GWP_SECTION_ASSETS 4u  /* 资源目录和资源数据，各架构共享 */
#define GWP_SECTION_COVER_2X 5u /* 可选的大封面，高分屏的启动器用；不认识它的系统忽略这个段 */
#define GWP_SECTION_SIGNATURE 6u /* 平台签名，总是最后一段，内容是 gwp_signature；不认识它的系统忽略这个段 */
#define GWP_SECTION_ASSETS_CLASSIC 7u /* 经典档格式的资源：兼容 G&W 的现代档游戏才有，没有现代档的设备按经典档运行它时用 */
#define GWP_SECTION_SCREENS 8u /* 游戏做了哪几层画面（gwp_screens）：只有像素一层的游戏没有这一段；不认识它的系统忽略这个段 */
/* 9 是系统包里的文件（modules/store/system.h 的 GWP_SECTION_FILE） */
#define GWP_SECTION_RECORDS 10u /* 上榜的模式和成就（gwp_records）：没有声明的游戏没有这一段；不认识它的系统忽略这个段 */
#define GWP_SECTION_NETPLAY 11u /* 联网模式（gwp_netplay）：没有声明的游戏没有这一段，不出现在联网入口；G&W 忽略这个段 */
/* 12 是简体中文的名字（firmware/apps/library.h 的 GWP_SECTION_NAME_ZH）：只有主菜单用，不算游戏的接口 */

/* 签名算法 */
#define GWP_SIG_NONE        0u  /* 未签名：gw pack 写的占位 */
#define GWP_SIG_ECDSA_P256  1u  /* ECDSA P-256，摘要用 SHA-256 */

/* 代码段以这个结构开头，后面紧跟 image_size 字节的代码和数据。偏移都相对加载基址（代码和数据的第一个字节）。
 * 加载器：读入代码和数据，按重定位表给每个偏移处的 32 位值加上加载基址，清零其后 bss_size 字节，
 * 依次调用 .init_array 里的函数，然后通过 entry 调用 gw_main。 */
typedef struct gwp_code {
    uint32_t entry;        /* gw_main 的偏移；Thumb 代码最低位为 1 */
    uint32_t image_size;   /* 代码和数据的字节数 */
    uint32_t bss_size;     /* 代码和数据之后需要清零的字节数 */
    uint32_t init_array;   /* .init_array 的偏移 */
    uint32_t init_count;   /* .init_array 的条目数 */
    uint32_t reserved[3];  /* 第 0 个由 gw 写成指令的字节数（其余是数据），平台检查和掌机的沙箱用。0 是 0.2.29 以前的 gw 打的包 */
} gwp_code;

/* 签名段的内容。gw pack 写一个 algorithm 为 GWP_SIG_NONE 的占位段，平台发布时就地填写它和它在段目录里的 crc32，
 * 包的其余字节不变。签名的消息是从文件开头到签名段数据之前的全部字节，其中签名段目录条目的 crc32 按 0 计；
 * 签名段必须是段目录的最后一条，数据正好是文件的最后 128 字节，否则视为签名无效。 */
typedef struct gwp_signature {
    uint32_t algorithm;           /* GWP_SIG_* */
    uint32_t key_id;              /* 平台密钥的编号，换密钥时加 1 */
    uint8_t  signature[64];       /* r 和 s 各 32 字节，大端 */
    uint8_t  reserved[56];        /* 填 0，不在签名里 */
} gwp_signature;

/* 画面段的内容（game.json 的 "screens"，规则见 gw_api.h 的“画面模式”）：像素一层总是有。 */
#define GWP_SCREENS_HD    (1u << 0) /* 做了高清 */
#define GWP_SCREENS_4_3   (1u << 1) /* 做了 4:3 的原生版（画布 640×480） */
#define GWP_SCREENS_3_2   (1u << 2) /* 做了 3:2 的原生版（画布 720×480） */
#define GWP_SCREENS_16_9  (1u << 3) /* 做了 16:9 的原生版（画布 853×480） */
#define GWP_SCREENS_RATIOS (GWP_SCREENS_4_3 | GWP_SCREENS_3_2 | GWP_SCREENS_16_9)
typedef struct gwp_screens {
    uint32_t flags; /* GWP_SCREENS_* */
} gwp_screens;

/* 纪录段的内容（game.json 的 "records"，规则见 docs/records.md）：gwp_records，接着 mode_count 个 gwp_mode、
 * achievement_count 个 gwp_achievement、一个 gwp_lines（游戏自己加的挑战的话），最后是字符串区。字符串是 NUL 结尾的 UTF-8，用相对本段开头的偏移表示，
 * 没有时为 0；每种文字两份，下标是 GW_LANG_*（0 英文，1 简体中文）。运行时只用定长的部分，名字和说明给启动器和网站。 */
#define GWP_RECORD_MODES        8u  /* 最多这么多个上榜的模式 */
#define GWP_RECORD_ACHIEVEMENTS 64u /* 最多这么多个成就 */
#define GWP_RECORD_ID_LEN       16u /* 模式和成就的 id：小写字母、数字和连字符，最多 15 个字符，NUL 补齐 */
#define GWP_RECORD_GRADES       24u /* 段位最多这么多个 */
#define GWP_GRADE_LEN           8u  /* 段位的名字：ASCII，最多 7 个字符，NUL 补齐 */

#define GWP_BETTER_HIGHER 0u /* 成绩越大越好 */
#define GWP_BETTER_LOWER  1u /* 成绩越小越好（用时） */

#define GWP_DISPLAY_NUMBER 0u /* 数字加单位：58 跳 */
#define GWP_DISPLAY_TIME   1u /* 成绩是帧数，按游戏的帧率显示成 1:02.33 */
#define GWP_DISPLAY_GRADE  2u /* 成绩是 段位下标 × 65536 + 数字，先比段位再比数字：S4 182 行 */

#define GWP_MODE_DAILY 1u /* gwp_mode.flags：每日一局，只有今日榜；个人最佳只算今天（UTC），种子是 gw_record_today() */

#define GWP_ACHIEVEMENT_HIDDEN 1u /* 解锁前不显示名字和说明 */

/* 联网段的内容（game.json 的 "netplay"，规则见 docs/netplay.md）：gwp_netplay，接着 mode_count 个 gwp_net_mode。
 * 席位数 = teams × 每队的人数（team_min 到 team_max），不超过 GW_MAX_SEATS；队伍按席位顺序连着分：前 k 个是 0 队。 */
#define GWP_NETPLAY_MODES 4u

typedef struct gwp_netplay {
    uint32_t mode_count; /* 1–4 */
} gwp_netplay;

typedef struct gwp_net_mode {
    char    id[GWP_RECORD_ID_LEN]; /* 同纪录的模式 id */
    uint8_t teams;                 /* 几个队，1–4（合作就是 1 个队） */
    uint8_t team_min, team_max;    /* 每队最少、最多几个席位 */
    uint8_t min_humans;            /* 至少几个真人，其余由游戏的 CPU 补 */
    char    name[2][32];           /* 模式的名字，UTF-8，NUL 补齐；下标是 GW_LANG_* */
} gwp_net_mode;

typedef struct gwp_records {
    uint32_t mode_count;        /* 0–8，第一个是主模式 */
    uint32_t achievement_count; /* 0–64 */
} gwp_records;

typedef struct gwp_mode {
    char     id[GWP_RECORD_ID_LEN];
    uint8_t  better;        /* GWP_BETTER_* */
    uint8_t  display;       /* GWP_DISPLAY_* */
    uint16_t balance;       /* 平衡版本，从 1 起：规则改到新旧成绩没法比时加 1，个人最佳和榜单另起一份 */
    int32_t  max;           /* 成绩的上限，超过的不收 */
    uint16_t grade_count;   /* GWP_DISPLAY_GRADE：段位的个数，grades 从低到高排 */
    uint16_t flags;         /* GWP_MODE_*（ABI 2.11；早先的包是 0） */
    char     grades[GWP_RECORD_GRADES][GWP_GRADE_LEN];
    uint32_t name[2];       /* 名字 */
    uint32_t measure[2];    /* 一句“比什么”：消 40 行的时间，越短越好 */
    uint32_t unit[2];       /* 数字的单位（跳、行），可以没有 */
} gwp_mode;

typedef struct gwp_achievement {
    char     id[GWP_RECORD_ID_LEN];
    uint32_t flags;          /* GWP_ACHIEVEMENT_* */
    uint32_t name[2];
    uint32_t description[2]; /* 怎样解锁 */
} gwp_achievement;

/* 挑战的话（docs/records.md 的“挑战”）：发起挑战时从平台的 8 句和这几句里选一句。早先的 gw 打的包没有这一块
 * （成就后面直接是字符串区），读的时候看魔数。 */
#define GWP_CHALLENGE_LINES 4u
#define GWP_LINES_MAGIC     0x4C435747u /* "GWCL" */
typedef struct gwp_lines {
    uint32_t magic;                        /* GWP_LINES_MAGIC */
    uint32_t count;                        /* 0–4 */
    uint32_t text[GWP_CHALLENGE_LINES][2]; /* 每句两种语言 */
} gwp_lines;

/* 文件头，位于文件开头。 */
typedef struct gwp_header {
    uint32_t magic;               /* GWP_MAGIC */
    uint16_t format;              /* GWP_FORMAT */
    uint16_t header_size;         /* sizeof(gwp_header)，以后追加字段时变大 */
    uint16_t abi_major;           /* 游戏编译时的 ABI 版本 */
    uint16_t abi_minor;
    char     id[GWP_ID_LEN];
    char     name[GWP_NAME_LEN];
    uint16_t version[3];          /* 游戏版本：主、次、修订 */
    uint8_t  fps;                 /* 60 或 30 */
    uint8_t  tier;                /* GW_TIER_*（gw_common.h） */
    uint16_t width;               /* 逻辑分辨率：经典档 320×240；现代档宽度由设备给出，这里是 0×240 */
    uint16_t height;
    uint32_t buttons;             /* 必需的逻辑按键，GW_BUTTON_* 位掩码 */
    uint32_t heap_size;           /* 内存需求（字节） */
    uint32_t stack_size;
    uint32_t section_count;       /* 段目录的条目数 */
    uint32_t section_offset;      /* 段目录在文件中的偏移 */
    uint32_t header_crc32;        /* 本结构体的 CRC32，计算时此字段按 0 处理 */
} gwp_header;

/* 段目录的一个条目。 */
typedef struct gwp_section {
    uint32_t type;                /* GWP_SECTION_* */
    uint32_t profile;             /* GW_PROFILE_*；资源和封面为 GW_PROFILE_ANY */
    uint32_t offset;              /* 在文件中的偏移，GWP_SECTION_ALIGN 对齐 */
    uint32_t size;                /* 字节数 */
    uint32_t crc32;
    uint32_t mem_size;            /* 代码段载入后占用的内存（含 BSS），其他段为 0 */
} gwp_section;

GW_STATIC_ASSERT(sizeof(gwp_header) == 144, "gwp_header layout");
GW_STATIC_ASSERT(sizeof(gwp_net_mode) == 84, "gwp_net_mode layout");
GW_STATIC_ASSERT(offsetof(gwp_header, id) == 12, "gwp_header.id offset");
GW_STATIC_ASSERT(offsetof(gwp_header, name) == 76, "gwp_header.name offset");
GW_STATIC_ASSERT(offsetof(gwp_header, version) == 108, "gwp_header.version offset");
GW_STATIC_ASSERT(offsetof(gwp_header, fps) == 114, "gwp_header.fps offset");
GW_STATIC_ASSERT(offsetof(gwp_header, buttons) == 120, "gwp_header.buttons offset");
GW_STATIC_ASSERT(offsetof(gwp_header, header_crc32) == 140, "gwp_header.header_crc32 offset");
GW_STATIC_ASSERT(sizeof(gwp_section) == 24, "gwp_section layout");
GW_STATIC_ASSERT(sizeof(gwp_code) == 32, "gwp_code layout");
GW_STATIC_ASSERT(sizeof(gwp_signature) == 128, "gwp_signature layout");
GW_STATIC_ASSERT(sizeof(gwp_screens) == 4, "gwp_screens layout");
GW_STATIC_ASSERT(sizeof(gwp_records) == 8, "gwp_records layout");
GW_STATIC_ASSERT(sizeof(gwp_mode) == 244, "gwp_mode layout");
GW_STATIC_ASSERT(sizeof(gwp_achievement) == 36, "gwp_achievement layout");
GW_STATIC_ASSERT(sizeof(gwp_lines) == 40, "gwp_lines layout");
GW_STATIC_ASSERT(offsetof(gwp_section, crc32) == 16, "gwp_section.crc32 offset");

GW_EXTERN_C_END

#endif
