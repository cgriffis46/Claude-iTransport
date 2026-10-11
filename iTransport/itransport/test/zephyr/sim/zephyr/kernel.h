// Stand-in for Zephyr's <zephyr/kernel.h>, for zephyr_spi_block_test: a
// k_sem that is only ever taken without waiting and given back.
// Declarations from Zephyr v4.4.2's names; nothing else of Zephyr here.
#pragma once
#include <cstdint>

struct k_sem { unsigned count; unsigned limit; };
struct k_timeout_t { int64_t ticks; };
#define K_NO_WAIT (k_timeout_t{0})
#define K_SEM_DEFINE(name, initial, lim) struct k_sem name = {initial, lim}

inline int k_sem_take(struct k_sem* s, k_timeout_t) {
    if (s->count == 0) return -16;   // -EBUSY
    --s->count;
    return 0;
}
inline void k_sem_give(struct k_sem* s) { if (s->count < s->limit) ++s->count; }
