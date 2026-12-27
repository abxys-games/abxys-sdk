/* The unit test runner: linked with the game, tests/<name>_test.c, the SDK and the Host Runtime (compiled with
 * GW_HOST_UNIT defined) into one program.
 *
 * Usage: unit [--assets FILE] [--records FILE] [--save-dir DIR] [--seed N] [--heap BYTES] (--list | --run ID)
 *   --list     one line per test: "test <ID> <file> <line>", sorted by file name and line number
 *   --run ID   runs one test: one line per failure, "fail <line>\t<file>\t<check>\t<message>\t<expected>\t<actual>",
 *              and at the end "done <number of failures>". No done line means the test crashed; the reason is in
 *              standard error
 * Results go to standard output; the game's own output is redirected to standard error, so it does not mix with
 * them. */
#define _POSIX_C_SOURCE 200809L /* fdopen, dup */

#include "gw/gw_test.h"
#include "host.h"
#include "port.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_TESTS 1024

typedef struct {
    char id[96];
    const char *file;
    int line;
    void (*fn)(void);
} unit_test;

static unit_test tests[MAX_TESTS];
static uint32_t test_count;
static FILE *out;
static uint32_t failures;

/* "tests/rules_test.c" -> "rules". */
static void test_id(char *dst, size_t len, const char *file, const char *name)
{
    const char *base = strrchr(file, '/');
    base = base != NULL ? base + 1 : file;
    size_t n = strlen(base);
    const char *suffix = "_test.c";
    if (n > strlen(suffix) && strcmp(base + n - strlen(suffix), suffix) == 0) {
        n -= strlen(suffix);
    } else if (n > 2 && strcmp(base + n - 2, ".c") == 0) {
        n -= 2;
    }
    snprintf(dst, len, "%.*s/%s", (int)n, base, name);
}

void gw_test_register(const char *name, const char *file, int line, void (*fn)(void))
{
    if (test_count == MAX_TESTS) {
        fprintf(stderr, "more than %d tests, %s is ignored\n", MAX_TESTS, name);
        return;
    }
    unit_test *t = &tests[test_count++];
    test_id(t->id, sizeof(t->id), file, name);
    t->file = file;
    t->line = line;
    t->fn = fn;
}

/* A result is one line separated by tabs; tabs and newlines inside a field become spaces. */
static void field(const char *s)
{
    fputc('\t', out);
    for (uint32_t i = 0; s != NULL && s[i] != '\0' && i < 400; i++) {
        fputc(s[i] == '\t' || s[i] == '\n' || s[i] == '\r' ? ' ' : s[i], out);
    }
}

static void report(const char *file, int line, const char *command, const char *message, const char *expected,
                   const char *actual)
{
    failures++;
    fprintf(out, "fail %d", line);
    field(file);
    field(command);
    field(message);
    field(expected);
    field(actual);
    fputc('\n', out);
    fflush(out);
}

int gw_test_check(int ok, const char *file, int line, const char *command, const char *text)
{
    if (!ok) {
        char msg[256];
        if (strcmp(command, "GW_FAIL") == 0) {
            snprintf(msg, sizeof(msg), "%s", text != NULL ? text : "");
        } else {
            snprintf(msg, sizeof(msg), "%s is false", text);
        }
        report(file, line, command, msg, "", "");
    }
    return ok;
}

int gw_test_cmp(int64_t a, int64_t b, int op, const char *file, int line, const char *command, const char *a_text)
{
    static const char *const ops[] = {"==", "!=", "<", "<=", ">", ">="};
    int ok = op == 0 ? a == b : op == 1 ? a != b : op == 2 ? a < b : op == 3 ? a <= b : op == 4 ? a > b : a >= b;
    if (!ok) {
        char msg[256], expected[256], actual[32];
        snprintf(msg, sizeof(msg), "%s is %" PRId64, a_text, a);
        snprintf(expected, sizeof(expected), "%s %s %" PRId64, a_text, ops[op], b);
        snprintf(actual, sizeof(actual), "%" PRId64, a);
        report(file, line, command, msg, expected, actual);
    }
    return ok;
}

int gw_test_str(const char *a, const char *b, const char *file, int line, const char *command, const char *a_text)
{
    int ok = (a == NULL || b == NULL) ? a == b : strcmp(a, b) == 0;
    if (!ok) {
        char msg[256], expected[256], actual[256];
        snprintf(msg, sizeof(msg), "%s differs", a_text);
        snprintf(expected, sizeof(expected), b != NULL ? "\"%s\"" : "%s", b != NULL ? b : "NULL");
        snprintf(actual, sizeof(actual), a != NULL ? "\"%s\"" : "%s", a != NULL ? a : "NULL");
        report(file, line, command, msg, expected, actual);
    }
    return ok;
}

int gw_test_mem(const void *a, const void *b, uint32_t n, const char *file, int line, const char *command,
                const char *a_text)
{
    const uint8_t *pa = a, *pb = b;
    for (uint32_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) {
            char msg[256], expected[8], actual[8];
            snprintf(msg, sizeof(msg), "%s differs at byte %u of %u", a_text, (unsigned)i, (unsigned)n);
            snprintf(expected, sizeof(expected), "0x%02x", pb[i]);
            snprintf(actual, sizeof(actual), "0x%02x", pa[i]);
            report(file, line, command, msg, expected, actual);
            return 0;
        }
    }
    return 1;
}

static int by_file_line(const void *a, const void *b)
{
    const unit_test *x = a, *y = b;
    int c = strcmp(x->file, y->file);
    return c != 0 ? c : x->line - y->line;
}

int main(int argc, char **argv)
{
    host_config c = {NULL, ".", 1, 256 * 1024, 60};
    const char *run = NULL;
    int list = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--list") == 0) {
            list = 1;
            continue;
        }
        if (v == NULL) {
            fprintf(stderr, "missing value for %s\n", a);
            return 2;
        }
        i++;
        if (port_option(a, v)) { /* device parameters: screen, buttons, modern-profile width */
            continue;
        }
        if (strcmp(a, "--run") == 0) {
            run = v;
        } else if (strcmp(a, "--assets") == 0) {
            c.assets = v;
        } else if (strcmp(a, "--records") == 0) {
            c.records = v;
        } else if (strcmp(a, "--save-dir") == 0) {
            c.save_dir = v;
        } else if (strcmp(a, "--seed") == 0) {
            c.seed = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--heap") == 0) {
            c.heap = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--fps") == 0) {
            c.fps = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--tier") == 0) {
            c.tier = (uint32_t)strtoul(v, NULL, 0);
        } else {
            fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    out = fdopen(dup(1), "w");
    if (out == NULL || dup2(2, 1) < 0) {
        return 3;
    }
    qsort(tests, test_count, sizeof(tests[0]), by_file_line);
    if (list) {
        for (uint32_t i = 0; i < test_count; i++) {
            fprintf(out, "test %s %s %d\n", tests[i].id, tests[i].file, tests[i].line);
        }
        fclose(out);
        return 0;
    }
    for (uint32_t i = 0; run != NULL && i < test_count; i++) {
        if (strcmp(tests[i].id, run) == 0) {
            if (host_setup(&c) != 0) {
                return 1;
            }
            gw = host_api();
            tests[i].fn();
            fprintf(out, "done %u\n", (unsigned)failures);
            fclose(out);
            return 0;
        }
    }
    fprintf(stderr, "no test %s\n", run != NULL ? run : "(use --list or --run ID)");
    return 2;
}
