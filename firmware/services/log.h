/* System log: written to a ring buffer in memory.
 * The buffer is exported as logbuf / log_idx, so gnwmanager monitor can read it without extra configuration (see
 * docs/target-hardware.md). The gwemu tests set a breakpoint at the entry of log_write and forward everything
 * written to the computer. */
#ifndef GWGO_LOG_H
#define GWGO_LOG_H

#include <stdint.h>

#define LOG_SIZE 4096u

/* The ring buffer itself (services/logfile.c takes what it writes to the file from here). */
extern char logbuf[LOG_SIZE];

void log_write(const char *text, uint32_t len);
/* Everything written is also passed to fn (the Host Runtime uses it to send the log to standard
 * error); none by default. */
void log_set_sink(void (*fn)(const char *text, uint32_t len));
/* Total bytes written since power-on; byte n is at logbuf[n % LOG_SIZE]. */
uint32_t log_total(void);
void log_puts(const char *text);
/* Formatted logging. Supports only %s %c %d %u %x, with width and zero padding, e.g. %08x. */
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Writes the same formats to buf (size at least 1), ending with '\0'; what does not fit is cut off. Returns the
 * number of characters written. */
uint32_t log_format(char *buf, uint32_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
