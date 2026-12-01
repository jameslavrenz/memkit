#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hide a capacity from the optimizer, including under LTO. */
size_t bench_hide(size_t n);

/* Observe a buffer so earlier stores cannot be deleted. */
void bench_consume(const void* p, size_t n);
void bench_consume_u64(uint64_t x);

/* Failure-path anchor. Not used on success-path measurements. */
extern volatile uint64_t bench_fail_anchor;

#ifdef __cplusplus
}
#endif
