# Embedded ports (not executed)

This round measured the Mac mini M4 host only. The timing hooks for the three MCU ports stay in `platform.hpp`. No board was identified, flashed, or timed, and this tree contains no MCU results.

Build a later port by defining exactly one of:

- `MEMKIT_BENCH_PLATFORM_STM32F446`
- `MEMKIT_BENCH_PLATFORM_ESP32S3`
- `MEMKIT_BENCH_PLATFORM_ESP32P4`

Do not define more than one. The host build defines none of them.

## STM32F446 (Cortex-M4F)

- Compiler seen on this machine: `arm-none-eabi-g++` (GCC) 16.2.0. OpenOCD is installed. `st-flash` and `STM32_Programmer_CLI` are not.
- Flags to add to the host set: `-mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb`, plus the STM32F4 device headers so `stm32f446xx.h`, `DWT`, and `SystemCoreClock` resolve.
- Clock source: `DWT->CYCCNT`, extended in software when the 32-bit counter wraps. `ticks_per_second()` is `SystemCoreClock`.
- One core. Do not start the second context. RAM budget in the harness is 128 KiB; a case is skipped when the footprint exceeds half of that.
- Emit results with `printf` or semihosting. Keep that I/O outside the timed region.

## ESP32-S3 (Xtensa LX7) and ESP32-P4 (RISC-V)

- ESP-IDF trees on this machine: `/Users/jimlavrenz/esp/esp-idf-v5.5` and `v6.1`.
- Toolchains under `~/.espressif/tools`: `xtensa-esp-elf` and `riscv32-esp-elf`, versions `esp-14.2.0_20260121` and `esp-15.2.0_20251204`.
- Clock source: `esp_cpu_get_cycle_count()`, extended on wrap. Frequency: `esp_clk_cpu_freq()`.
- Pin the benchmark to one core. Do not compare a lock-free SPSC queue with a non-atomic queue.
- RAM budgets in the harness: 256 KiB (S3) and 512 KiB (P4). Same half-budget skip as the host.

## What a later port must not change

Same sources, same ETL 20.49.0 pin, same `-fno-exceptions -fno-rtti`, same check macros, and the same CSV columns. Report cycles from the hardware counter. Do not copy host nanoseconds in as if they were MCU cycles.
