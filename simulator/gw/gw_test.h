/* C unit tests for games: tests/<name>_test.c includes this header and calls functions of the game directly to check
 * its rules.
 *
 *     #include <gw/gw_test.h>
 *     #include "game.h"              // a header in src/ that declares the functions under test
 *
 *     GW_TEST(line_clear_scores_100)
 *     {
 *         board_fill_row(19);
 *         GW_EXPECT_EQ(board_clear_lines(), 1);
 *         GW_EXPECT_EQ(score, 100);
 *     }
 *
 * On the desktop, gw test compiles src/ and tests/<name>_test.c into one program (with ASan / UBSan) and runs each
 * test in its own process, so global variables start from their initial values and a crash in one test does not
 * affect the others. The system function table gw is ready before a test runs: assets can be opened, the save
 * directory is empty and the random seed is 1. game_init is not called; a test that needs it calls it itself.
 * A test goes on after a failed check. The value of a check macro is whether the check passed; to stop at a failure,
 * write if (!GW_EXPECT(...)) return;
 *
 * Only compiled on the desktop; not part of the ABI. */
#ifndef GW_TEST_H
#define GW_TEST_H

#include <stdint.h>

#include "gw/gw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Defines a test. Names must be unique within a file; reports show the test as "file name without _test.c/name". */
#define GW_TEST(name)                                                              \
    static void gw_test_fn_##name(void);                                           \
    __attribute__((constructor)) static void gw_test_reg_##name(void)              \
    {                                                                              \
        gw_test_register(#name, __FILE__, __LINE__, gw_test_fn_##name);            \
    }                                                                              \
    static void gw_test_fn_##name(void)

/* The condition is true. */
#define GW_EXPECT(cond) gw_test_check((cond) != 0, __FILE__, __LINE__, "GW_EXPECT(" #cond ")", #cond)

/* Integer comparison (as int64_t): a is the actual value, b the expected one. */
#define GW_EXPECT_EQ(a, b) GW_TEST_CMP_(a, b, 0, "GW_EXPECT_EQ(" #a ", " #b ")", #a)
#define GW_EXPECT_NE(a, b) GW_TEST_CMP_(a, b, 1, "GW_EXPECT_NE(" #a ", " #b ")", #a)
#define GW_EXPECT_LT(a, b) GW_TEST_CMP_(a, b, 2, "GW_EXPECT_LT(" #a ", " #b ")", #a)
#define GW_EXPECT_LE(a, b) GW_TEST_CMP_(a, b, 3, "GW_EXPECT_LE(" #a ", " #b ")", #a)
#define GW_EXPECT_GT(a, b) GW_TEST_CMP_(a, b, 4, "GW_EXPECT_GT(" #a ", " #b ")", #a)
#define GW_EXPECT_GE(a, b) GW_TEST_CMP_(a, b, 5, "GW_EXPECT_GE(" #a ", " #b ")", #a)

/* Strings are equal (NULL only equals NULL). */
#define GW_EXPECT_STR_EQ(a, b) \
    gw_test_str((a), (b), __FILE__, __LINE__, "GW_EXPECT_STR_EQ(" #a ", " #b ")", #a)

/* The first n bytes of two memory blocks are equal; reports the first byte that differs. */
#define GW_EXPECT_MEM_EQ(a, b, n) \
    gw_test_mem((a), (b), (uint32_t)(n), __FILE__, __LINE__, "GW_EXPECT_MEM_EQ(" #a ", " #b ", " #n ")", #a)

/* Fails unconditionally; message goes into the report. */
#define GW_FAIL(message) gw_test_check(0, __FILE__, __LINE__, "GW_FAIL", (message))

/* ---- Used by the macros ---- */

/* The text is taken in the outer macro, so macros in the arguments (such as GW_BUTTON_LEFT) are not expanded. */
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
