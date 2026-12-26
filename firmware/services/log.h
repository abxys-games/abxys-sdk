/* 系统日志：写进内存里的环形缓冲。
 * 缓冲区导出为 logbuf / log_idx，gnwmanager monitor 不用额外配置就能读取（见 docs/target-hardware.md）；
 * gwemu 测试在 log_write 入口设断点，把每次写入的内容转发到电脑上。 */
#ifndef GWGO_LOG_H
#define GWGO_LOG_H

#include <stdint.h>

#define LOG_SIZE 4096u

/* 环形缓冲本身（services/logfile.c 从这里取内容写进文件）。 */
extern char logbuf[LOG_SIZE];

void log_write(const char *text, uint32_t len);
/* 每次写入的内容同时交给 fn（Host Runtime 用它把日志输出到标准错误）；默认没有。 */
void log_set_sink(void (*fn)(const char *text, uint32_t len));
/* 开机以来写入的总字节数；第 n 个字节在 logbuf[n % LOG_SIZE]。 */
uint32_t log_total(void);
void log_puts(const char *text);
/* 格式化写日志，只支持 %s %c %d %u %x 和宽度、补零，例如 %08x。 */
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* 同样的格式写进 buf（size 至少 1），结尾补 '\0'，放不下的部分截掉。返回写入的字符数。 */
uint32_t log_format(char *buf, uint32_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
