#include "bench_runtime.h"

extern "C" size_t bench_hide(size_t n)
{
    asm volatile("" : "+r"(n)::"memory");
    return n;
}

extern "C" void bench_consume(const void* p, size_t n)
{
    asm volatile("" : : "r"(p), "r"(n) : "memory");
}

extern "C" void bench_consume_u64(uint64_t x)
{
    asm volatile("" : "+r"(x)::"memory");
}

extern "C" volatile uint64_t bench_fail_anchor = 0;
