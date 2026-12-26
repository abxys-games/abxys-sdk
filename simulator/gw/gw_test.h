/* 游戏的 C 单元测试：tests/<名字>_test.c 包含这个头文件，直接调用游戏里的函数检查规则。
 *
 *     #include <gw/gw_test.h>
 *     #include "game.h"              // src/ 下的头文件，声明要测试的函数
 *
 *     GW_TEST(line_clear_scores_100)
 *     {
 *         board_fill_row(19);
 *         GW_EXPECT_EQ(board_clear_lines(), 1);
 *         GW_EXPECT_EQ(score, 100);
 *     }
 *
 * gw test 在桌面上把 src/ 和 tests/<名字>_test.c 编译成一个程序（带 ASan / UBSan），每个测试单独起一个进程运行，
 * 所以全局变量从初始值开始，一个测试崩溃也不影响其他测试。运行前系统函数表 gw 已经准备好：
 * 资源可以打开，存档目录是空的，随机数种子是 1；game_init 不会被调用，需要时测试自己调。
 * 检查失败后测试继续运行；检查宏的值是检查是否通过，想在失败时停下就写 if (!GW_EXPECT(...)) return;
 *
 * 只在桌面上编译，不属于 ABI。 */
#ifndef GW_TEST_H
#define GW_TEST_H

#include <stdint.h>

#include "gw/gw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 定义一个测试。名字在同一个文件里不能重复，报告里显示为“文件名去掉 _test.c/名字”。 */
#define GW_TEST(name)                                                              \
    static void gw_test_fn_##name(void);                                           \
    __attribute__((constructor)) static void gw_test_reg_##name(void)              \
    {                                                                              \
        gw_test_register(#name, __FILE__, __LINE__, gw_test_fn_##name);            \
    }                                                                              \
    static void gw_test_fn_##name(void)

/* 条件为真。 */
#define GW_EXPECT(cond) gw_test_check((cond) != 0, __FILE__, __LINE__, "GW_EXPECT(" #cond ")", #cond)

/* 整数比较（按 int64_t 比较）：a 是实际值，b 是期望值。 */
#define GW_EXPECT_EQ(a, b) GW_TEST_CMP_(a, b, 0, "GW_EXPECT_EQ(" #a ", " #b ")", #a)
#define GW_EXPECT_NE(a, b) GW_TEST_CMP_(a, b, 1, "GW_EXPECT_NE(" #a ", " #b ")", #a)
#define GW_EXPECT_LT(a, b) GW_TEST_CMP_(a, b, 2, "GW_EXPECT_LT(" #a ", " #b ")", #a)
#define GW_EXPECT_LE(a, b) GW_TEST_CMP_(a, b, 3, "GW_EXPECT_LE(" #a ", " #b ")", #a)
#define GW_EXPECT_GT(a, b) GW_TEST_CMP_(a, b, 4, "GW_EXPECT_GT(" #a ", " #b ")", #a)
#define GW_EXPECT_GE(a, b) GW_TEST_CMP_(a, b, 5, "GW_EXPECT_GE(" #a ", " #b ")", #a)

/* 字符串相等（NULL 只等于 NULL）。 */
#define GW_EXPECT_STR_EQ(a, b) \
    gw_test_str((a), (b), __FILE__, __LINE__, "GW_EXPECT_STR_EQ(" #a ", " #b ")", #a)

/* 两块内存的前 n 个字节相等，报告第一个不同的字节。 */
#define GW_EXPECT_MEM_EQ(a, b, n) \
    gw_test_mem((a), (b), (uint32_t)(n), __FILE__, __LINE__, "GW_EXPECT_MEM_EQ(" #a ", " #b ", " #n ")", #a)

/* 无条件失败，message 写进报告。 */
#define GW_FAIL(message) gw_test_check(0, __FILE__, __LINE__, "GW_FAIL", (message))

/* ---- 以下由宏使用 ---- */

/* 宏的文字在外层取，参数里的宏（如 GW_BUTTON_LEFT）不会被展开。 */
#define GW_TEST_CMP_(a, b, op, command, a_text) \
    gw_test_cmp((int64_t)(a), (int64_t)(b), (op), __FILE__, __LINE__, command, a_text)

void gw_test_register(const char *name, const char *file, int line, void (*fn)(void));
int gw_test_check(int ok, const char *file, int line, const char *command, const char *text);
int gw_test_cmp(int64_t a, int64_t b, int op, const char *file, int line, const char *command, const char *a_text);
int gw_test_str(const char *a, const char *b, const char *file, int line, const char *command, const char *a_text);
int gw_test_mem(const void *a, const void *b, uint32_t n, const char *file, int line, const char *command,
                const char *a_text);

#ifdef __cplusplus
}
#endif

#endif
