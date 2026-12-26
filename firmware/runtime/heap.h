/* 游戏堆：首次适配的空闲链表，按地址排序，释放时与相邻空块合并。
 * 每次分配占用 8 字节块头加上按 8 字节向上取整的大小，heap_free 等于总量减去已分配块的占用之和；
 * Host Runtime 用系统 malloc 实现这组函数（simulator/host.c），按同一规则记账，所以两端的 heap_free 相同
 * （碎片只影响设备上能否分配成功）。 */
#ifndef GWGO_HEAP_H
#define GWGO_HEAP_H

#include <stdint.h>

/* 一次分配 bytes 字节实际占用的堆空间。 */
#define HEAP_COST(bytes) (8u + (((bytes) + 7u) & ~7u))

/* 用 [start, start + size) 建堆，start 按 8 字节对齐，size 向下取整到 8 的倍数。 */
void heap_init(uintptr_t start, uint32_t size);
void *heap_alloc(uint32_t bytes);
/* 释放 heap_alloc 返回的指针；NULL 忽略，不是本堆的指针或重复释放时返回 -1 且不做任何事。 */
int heap_free(void *ptr);
/* 总量减去已分配块的占用。 */
uint32_t heap_available(void);
/* 从 heap_init 起，已分配块的占用之和最多到过多少。 */
uint32_t heap_peak(void);

/* 分配器自己的状态（块头都在堆里）：联网对局回退重算（docs/netplay.md 的“本地先算”）时和游戏内存一起存、一起恢复。
 * 只有从游戏包加载代码的平台（HAL_STATIC_GAME 为 0）用 heap.c，也只有它们回退。 */
typedef struct heap_state {
    uintptr_t origin;
    uint32_t start, end, free_head, used;
} heap_state;
void heap_save(heap_state *out);
void heap_load(const heap_state *in);

#endif
