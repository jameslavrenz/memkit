#pragma once

// Host timing plus the cycle-counter ports for later MCU builds.
// Host builds do not define a platform macro. MCU builds define exactly one of:
//   MEMKIT_BENCH_PLATFORM_STM32F446
//   MEMKIT_BENCH_PLATFORM_ESP32S3
//   MEMKIT_BENCH_PLATFORM_ESP32P4
//
// No MCU binary is produced or flashed by the host run.

#include "bench_runtime.h"

#include <stddef.h>
#include <stdint.h>

#if defined(MEMKIT_BENCH_PLATFORM_STM32F446)
#define MEMKIT_BENCH_MCU 1
#elif defined(MEMKIT_BENCH_PLATFORM_ESP32S3)
#define MEMKIT_BENCH_MCU 1
#elif defined(MEMKIT_BENCH_PLATFORM_ESP32P4)
#define MEMKIT_BENCH_MCU 1
#else
#define MEMKIT_BENCH_HOST 1
#endif

#if defined(MEMKIT_BENCH_PLATFORM_STM32F446)

#include "stm32f446xx.h"

inline void bench_platform_init()
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

inline uint64_t now_ticks()
{
    static uint32_t last = 0;
    static uint64_t high = 0;
    const uint32_t c = DWT->CYCCNT;
    if (c < last) {
        high += (1ull << 32);
    }
    last = c;
    return high | uint64_t(c);
}

inline uint64_t ticks_per_second() { return SystemCoreClock; }
inline bool cycle_counter_available() { return true; }
inline constexpr size_t ram_budget() { return 128u * 1024u; }
inline const char* platform_name() { return "stm32f446-cortex-m4f"; }

#elif defined(MEMKIT_BENCH_PLATFORM_ESP32S3) || defined(MEMKIT_BENCH_PLATFORM_ESP32P4)

#include "esp_clk.h"
#include "esp_cpu.h"

inline void bench_platform_init() {}

inline uint64_t now_ticks()
{
    static uint32_t last = 0;
    static uint64_t high = 0;
    const uint32_t c = esp_cpu_get_cycle_count();
    if (c < last) {
        high += (1ull << 32);
    }
    last = c;
    return high | uint64_t(c);
}

inline uint64_t ticks_per_second() { return esp_clk_cpu_freq(); }
inline bool cycle_counter_available() { return true; }

inline constexpr size_t ram_budget()
{
#if defined(MEMKIT_BENCH_PLATFORM_ESP32P4)
    return 512u * 1024u;
#else
    return 256u * 1024u;
#endif
}

inline const char* platform_name()
{
#if defined(MEMKIT_BENCH_PLATFORM_ESP32P4)
    return "esp32p4-riscv";
#else
    return "esp32s3-lx7";
#endif
}

#else

#include <chrono>

#if defined(__APPLE__)
#include <pthread/qos.h>
#endif

inline void bench_platform_init()
{
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

inline uint64_t now_ticks()
{
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
    uint64_t ticks = static_cast<uint64_t>(ns);
    asm volatile("" : "+r"(ticks)::"memory");
    return ticks;
}

inline uint64_t ticks_per_second() { return 1000000000ull; }
inline bool cycle_counter_available() { return false; }
inline constexpr size_t ram_budget() { return 256ull << 20; }
inline const char* platform_name() { return "host-arm64-mac-mini-m4"; }

#endif

inline double ticks_to_ns(uint64_t ticks)
{
    return static_cast<double>(ticks) * 1.0e9 / static_cast<double>(ticks_per_second());
}

inline bool footprint_fits(size_t bytes)
{
    return bytes <= ram_budget() / 2u;
}
