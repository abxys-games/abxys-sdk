/* The low-level functions a game needs to link with newlib-nano on the device (only compiled into device
 * builds): malloc / free use the system heap (gw->mem, limited by the heap budget in game.json), and printf
 * writes to the system log. */
#include "gw/gw.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <sys/stat.h>

struct _reent;

/* The size the user asked for is kept in front of each block, because realloc needs it. 8 bytes keep the alignment. */
typedef struct {
    uint32_t size;
    uint32_t pad;
} block;

void *malloc(size_t n)
{
    if (gw == NULL || n > 0x7FFFFFF0u) {
        return NULL;
    }
    block *b = gw->mem->alloc((uint32_t)(n + sizeof(block)));
    if (b == NULL) {
        return NULL;
    }
    b->size = (uint32_t)n;
    return b + 1;
}

void free(void *p)
{
    if (p != NULL) {
        gw->mem->free((block *)p - 1);
    }
}

void *calloc(size_t count, size_t n)
{
    if (n != 0 && count > (size_t)-1 / n) {
        return NULL;
    }
    void *p = malloc(count * n);
    if (p != NULL) {
        memset(p, 0, count * n);
    }
    return p;
}

void *realloc(void *p, size_t n)
{
    if (p == NULL) {
        return malloc(n);
    }
    void *q = malloc(n);
    if (q != NULL) {
        uint32_t old = ((block *)p - 1)->size;
        memcpy(q, p, old < n ? old : n);
        free(p);
    }
    return q;
}

/* The reentrant versions that newlib calls internally. */
void *_malloc_r(struct _reent *r, size_t n) { (void)r; return malloc(n); }
void _free_r(struct _reent *r, void *p) { (void)r; free(p); }
void *_calloc_r(struct _reent *r, size_t c, size_t n) { (void)r; return calloc(c, n); }
void *_realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return realloc(p, n); }

/* The heap does not grow through sbrk. */
void *_sbrk(ptrdiff_t incr)
{
    (void)incr;
    errno = ENOMEM;
    return (void *)-1;
}

/* Output of printf goes to the system log line by line. */
static char line[128];
static uint32_t line_len;

int _write(int fd, const char *buf, int len)
{
    (void)fd;
    for (int i = 0; i < len; i++) {
        if (buf[i] == '\n' || line_len == sizeof(line) - 1) {
            line[line_len] = '\0';
            if (gw != NULL) {
                gw_log(line);
            }
            line_len = 0;
        }
        if (buf[i] != '\n') {
            line[line_len++] = buf[i];
        }
    }
    return len;
}

int _read(int fd, char *buf, int len) { (void)fd; (void)buf; (void)len; return 0; }
int _close(int fd) { (void)fd; return -1; }
int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _fstat(int fd, struct stat *st) { (void)fd; st->st_mode = S_IFCHR; return 0; }
int _getpid(void) { return 1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
void _exit(int code)
{
    (void)code;
    if (gw != NULL) {
        gw->sys->request_exit();
    }
    for (;;) {
    }
}
