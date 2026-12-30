/**
 * @file log_ring.c
 * @brief 飞控日志环形缓冲实现。
 *
 * @details
 * 保留一个空槽区分满与空。记录内容写完后才发布 head，取出后才发布 tail；
 * 编译器屏障防止记录拷贝被重排到索引更新之后。
 */

#include "diag/log_ring.h"

#if defined(__arm__) || defined(__thumb__)
#define DRONE_COMPILER_BARRIER() __asm__ volatile("" ::: "memory")
#else
/* Host tests run in the LLVM interpreter, which cannot execute inline asm or fences. */
#define DRONE_COMPILER_BARRIER() ((void)0)
#endif

void drone_log_ring_reset(drone_log_ring_t *ring)
{
    ring->head = 0u;
    ring->tail = 0u;
    ring->drops = 0u;
}

int drone_log_ring_push(drone_log_ring_t *ring, const drone_log_record_t *record)
{
    unsigned int head = ring->head;
    unsigned int next = (head + 1u) % DRONE_LOG_RING_CAPACITY;
    if (next == ring->tail) {
        ++ring->drops;
        return -1;
    }
    ring->records[head] = *record;
    DRONE_COMPILER_BARRIER();
    ring->head = next;
    return 0;
}

int drone_log_ring_pop(drone_log_ring_t *ring, drone_log_record_t *record)
{
    unsigned int tail = ring->tail;
    if (tail == ring->head) return 0;
    DRONE_COMPILER_BARRIER();
    *record = ring->records[tail];
    DRONE_COMPILER_BARRIER();
    ring->tail = (tail + 1u) % DRONE_LOG_RING_CAPACITY;
    return 1;
}
