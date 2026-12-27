/* The ring buffer of the system log. */
#include "log.h"

#include <stdarg.h>
#include <stddef.h>

/* The names and types are fixed: gnwmanager monitor looks up these two symbols by name. */
__attribute__((used)) char logbuf[LOG_SIZE];
__attribute__((used)) volatile uint32_t log_idx;
static volatile uint32_t total; /* bytes written since power-on; the log file uses it to tell what is new */
static void (*sink)(const char *text, uint32_t len);

/* Not inlined: the gwemu tests set a breakpoint at the entry of this function and read what is
 * being written from r0/r1. */
__attribute__((noinline, used)) void log_write(const char *text, uint32_t len)
{
    uint32_t idx = log_idx;
    for (uint32_t i = 0; i < len; i++) {
        logbuf[idx] = text[i];
        idx = (idx + 1u) % LOG_SIZE;
    }
    log_idx = idx;
    total += len;
    if (sink != 0) {
        sink(text, len);
    }
}

void log_set_sink(void (*fn)(const char *text, uint32_t len))
{
    sink = fn;
}

uint32_t log_total(void)
{
    return total;
}

void log_puts(const char *text)
{
    uint32_t len = 0;
    while (text[len] != '\0') {
        len++;
    }
    log_write(text, len);
}

/* Supports only %s %c %d %u %x %08x: enough for logging, without depending on libc's formatting. What does not fit is
 * cut off; the result always ends with '\0'. */
static uint32_t vformat(char *buf, uint32_t size, const char *fmt, va_list ap)
{
    uint32_t n = 0;
    for (const char *p = fmt; *p != '\0' && n < size - 1; p++) {
        if (*p != '%') {
            buf[n++] = *p;
            continue;
        }
        p++;
        uint32_t width = 0;
        int zero = 0;
        if (*p == '0') {
            zero = 1;
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (uint32_t)(*p++ - '0');
        }
        char tmp[12];
        uint32_t t = 0;
        switch (*p) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            while (s != NULL && *s != '\0' && n < size - 1) {
                buf[n++] = *s++;
            }
            continue;
        }
        case 'c':
            buf[n++] = (char)va_arg(ap, int);
            continue;
        case 'd': {
            int32_t v = va_arg(ap, int);
            uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
            do {
                tmp[t++] = (char)('0' + u % 10);
                u /= 10;
            } while (u != 0);
            if (v < 0) {
                tmp[t++] = '-';
            }
            break;
        }
        case 'u': {
            uint32_t u = va_arg(ap, unsigned);
            do {
                tmp[t++] = (char)('0' + u % 10);
                u /= 10;
            } while (u != 0);
            break;
        }
        case 'x': {
            uint32_t u = va_arg(ap, unsigned);
            do {
                tmp[t++] = "0123456789abcdef"[u & 0xF];
                u >>= 4;
            } while (u != 0);
            break;
        }
        case '%':
            buf[n++] = '%';
            continue;
        default:
            continue;
        }
        while (t < width && t < sizeof(tmp)) {
            tmp[t++] = zero ? '0' : ' ';
        }
        while (t > 0 && n < size - 1) {
            buf[n++] = tmp[--t];
        }
    }
    buf[n] = '\0';
    return n;
}

uint32_t log_format(char *buf, uint32_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    uint32_t n = vformat(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

void log_printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    uint32_t n = vformat(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log_write(buf, n);
}
