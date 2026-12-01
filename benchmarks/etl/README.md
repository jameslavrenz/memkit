# MemKit vs ETL

Phase 1 compares five MemKit containers with the matching Embedded Template Library containers on a Mac mini M4. The production MemKit containers are unchanged. Embedded boards are not flashed in this round. The timing hooks for STM32F446, ESP32-S3, and ESP32-P4 stay in `platform.hpp` and `ports/README.md`.

`RESULTS.md` is produced from the CSV files by `aggregate.py` after a host run. This file states the method and the aggregation rules. Those rules are fixed here, before any reading of the speedups.

## Pins

| Source | Location | Revision |
| --- | --- | --- |
| MemKit | this tree, branch `bench/etl-comparison` | `9318690cb0639c6c6d8485984c08a807f05b8af6` on `main` (`docs: add evidence-based software verification and performance report`, 2026-10-25). Remote: `https://github.com/jameslavrenz/memkit`. |
| ETL stable, the only timed baseline | `third_party/etl-20.49.0` | tag `20.49.0`, commit `7d604f2e4f7fa79ff49bf675c089656943f9171b`, released 2026-09-08. `https://github.com/ETLCPP/etl`. |
| ETL master, not timed | `third_party/etl-master` | `831a9a28699838cef7a5e262779dcfca4bee871c` (2026-11-20). |

`vector.h` differs between 20.49.0 and that master tip. The difference is self-reference handling in the middle `insert` / `emplace` path. MemKit `Vector` has no insert or erase, so that difference is outside the timed set. `queue.h`, `circular_buffer.h`, `unordered_map.h`, and `stack.h` match between the two checkouts. The trees are fetched by `fetch_deps.sh` and are gitignored.

Host used for the numbers: Apple Mac mini M4 (arm64), macOS 27.2.1 build 26B131, Apple clang 21.0.0 (`clang-2100.4.1.1`), target `arm64-apple-darwin27.2.0`. The exact `sw_vers`, `sysctl`, and compiler lines from the run are in `out/environment.txt` and copied into `results.json`. The M4 does not run at a fixed frequency.

## Reproduce

From the repository root:

```sh
sh benchmarks/etl/fetch_deps.sh
make -f benchmarks/etl/Makefile host
```

`make benchmark-etl` calls that same host target. A two-type smoke build, not for publication, is:

```sh
make -f benchmarks/etl/Makefile quick
```

The host target builds and runs four timed configurations, then an ASan/UBSan check, a code-size build, an assembly probe, and `aggregate.py`.

Compiler flags, all four timed runs:

```text
-std=c++26 -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter
-Iinclude -Ibenchmarks/etl -Ithird_party/etl-20.49.0/include
-DMEMKIT_MCU=1
```

Plus one of `-O2`, `-O3`, `-Os`. The fourth run is `-O2 -flto` on both compile and link. Nothing defines `NDEBUG`, `ETL_NO_CHECKS`, `ETL_THROW_EXCEPTIONS`, or `ETL_DEBUG`. The benchmark defines `ETL_LOG_ERRORS`, `ETL_CHECK_PUSH_POP`, and `ETL_CHECK_INDEX_OPERATOR` in `etl_profile.hpp`, which is included before any ETL header. ETL's checked assertions then take a real branch and return on failure. The error handler has no callback installed, so the failure path constructs an error object and returns. MemKit returns a status enum on the same path.

`MEMKIT_MCU=1` is the project default and disables the host heap and mmap fallbacks. The timed API is the typed C++ API with caller-provided storage.

Each timed process uses 30 repetitions unless `--reps` is passed. `--quick` uses 3 and a compile-time subset (`uint32_t` and `NonTrivial`, capacities 16 and 31). The process exits 1 when any row has `correctness=fail`. The Makefile records that status and continues, because the known MemKit defects are part of the report. `unsupported`, `not_comparable`, and `skipped_ram` are not failures.

## What is compared

| MemKit | ETL | Notes that change the numbers |
| --- | --- | --- |
| `Vector<T>` | `etl::vector<T, N>` | MemKit has no insert, erase, or bulk insert. Those rows are `unsupported` and are not timed. `emplace_back` builds a temporary and move-pushes it. ETL constructs in place. `at()` always bounds-checks. ETL `operator[]` checks because `ETL_CHECK_INDEX_OPERATOR` is on. |
| `Queue<T>` | `etl::queue<T, N>` | `pop_front(T*)` passes move-out, so the source is destroyed. ETL `pop_into` move-assigns into a live object. |
| `Ring<T>` | `etl::circular_buffer<T, N>` | ETL stores N+1 slots so the usable capacity is N. ETL `push` overwrites the oldest element when full. MemKit `init(byte*, capacity)` forces `ring_policy::none`, and `set_policy` ignores its argument, so a caller-provided ring rejects a push when full. Those two behaviors are `not_comparable`. No speedup is published between overwrite and reject. |
| `HashMap<uint32_t, T, BenchHash, BenchEq>` | `etl::unordered_map<uint32_t, T, N, N, BenchHash, BenchEq>` | Same keys, same hash, same equality. MemKit open-addresses in caller storage and calls hash, equality, and copy through type-erased function pointers. ETL chains through an internal node pool plus a bucket array. Equal element capacity is not equal RAM. `insert` on a full ETL map asserts and then falls through, so insert-when-full is not timed. |
| `Stack<T>` | `etl::stack<T, N>` | Both are LIFO. MemKit pop move-constructs into raw storage and destroys the source. ETL `pop_into` move-assigns into a live object. |

Both libraries see `BenchHash` / `BenchEq` (splitmix-style mix, then equality). A collision scenario uses a hash that returns 1. The default `std::hash` and `etl::hash` are not the ones being compared.

Element types: `uint8_t`, `uint32_t`, `uint64_t`, trivially copyable 16/32/64-byte structs, and a non-trivial type with construction and destruction counters. Capacities: 8, 16, 32, 64, 128, 256, 512, 1024, 15, 31, 63, 100. Occupancy 25/50/75/90 percent is a separate scenario for the focus capacities 16, 31, 64, 100, 256, and 1024, on `uint32_t` and `Pod32`.

## Fairness choices

- One compiler, one standard, one optimization flag, and one architecture per run. LTO is on for both libraries or off for both.
- MemKit's headline capacity is a runtime value passed through `bench_hide()` in another translation unit (`asm volatile` on the register plus a memory clobber), so a constant capacity does not survive into the container. ETL's embedded containers keep the compile-time `N`. That is the architectural comparison. A secondary `constant_cap` scenario repeats HashMap with a visible literal `N` and is not in the headline.
- A secondary `external` scenario times `etl::vector_ext` and `etl::circular_buffer_ext` with a runtime capacity. There is no `queue_ext` or `stack_ext` in this ETL. The external ring buffer holds N+1 elements.
- Bounds checks stay on for both sides. The benchmark does not call private MemKit functions and does not define `ETL_NO_CHECKS`.
- MemKit RAM is `sizeof` the container plus the external byte buffer. Those allocations are not adjacent. ETL embedded RAM is `sizeof` the ETL object, which already includes its element storage. Comparing `sizeof(MemKit)` alone with `sizeof(ETL)` is not a result this harness produces.
- Inputs are built before the timed region. A pop, index, or iteration checksums the value that came out of the container, on both libraries. An insert does not hash the prepared input inside the timed loop. `bench_consume` after the batch keeps the stores live. The success path does not use `volatile`. The failure path increments one shared `volatile` anchor on both libraries, so absolute failure-path times include that store. Failure rows are a separate scenario.
- Non-trivial MemKit pops write into raw aligned bytes (`RawSlot`), then the destructor runs before the slot is reused. Passing a live non-trivial object to `pop_*` or `HashMap::get` is not the timed path. ETL pop APIs move-assign into a live object. That API difference is stated on the pop rows.

## Measurement

Host time comes from `std::chrono::steady_clock` nanoseconds, with a compiler barrier around the read. `ticks_per_second()` is 1e9. `cycle_counter_available()` is false. Cycle columns stay empty. MCU ports, when they are built later, read `DWT->CYCCNT` or `esp_cpu_get_cycle_count()` and will fill those columns. Host nanoseconds are not copied in as cycles.

The empty-pair calibration prints two numbers. The single-pair median is often 0 or one tick (about 41 ns). The value subtracted from a batch is the loop-subtracted mean of 20,000 pairs. Each run's log records both.

The host tick cannot resolve a clock pair around a short segment. Batches therefore use one clock pair around about 20,000 element operations.

- `push`, `enqueue`, `insert`, and `emplace` repeat `clear()` plus N insertions inside that pair. Trivial `clear()` is O(1). Non-trivial `clear()` destroys N elements, and those destructors are inside the per-element number.
- `pop`, `dequeue`, and `erase` report `(refill + remove) - (refill + clear)`. Destructors that both paths run cancel. `fill_then_drain` and `push_pop_pair` still include construction and destruction, and they are the rows to use for the full non-trivial cost.
- `update` subtracts a refill that leaves the map full, so the reported time is the overwrite.
- `clear_full` is one clear per sample. The refill runs before the clock. A clear shorter than the host tick is flagged below the timer floor.
- `mixed` refills N-1 live keys inside the batch. The script is much longer than the refill. One slot stays empty.

Thirty independent repetitions follow a warmup, one batch after an 8 MiB cache scrub, and a rewarm. Library order alternates each repetition. The scrubbed batch is one long batch, so it is not a per-element cold-cache time. The benchmark sets interactive QoS on Apple platforms. Interrupts stay enabled.

A row is `loop_limited` when the faster median is under three times the empty-pair overhead charged to that operation, or when the faster median is under 2 ns and more than 20 times faster than the other median. The second clause catches a hoisted invariant load. With 30 samples, nearest-rank p99 (index `ceil(0.99 * 30) - 1`) is the maximum sample. It is not a worst-case execution-time bound. Sample standard deviation uses the N-1 divisor.

## Correctness before timing

Each configuration checks values, size, order, full and empty behavior, wrap order, and canaries against a freestanding model or against the other library where the operations are defined to match. Hash contents are compared with an order-independent mix because open addressing and chaining visit different slots. A failed check emits `correctness=fail`, skips the timed samples for that operation, and makes the process exit 1.

The published `RESULTS.md` is the baseline from before the four correctness fixes below. A later quick smoke (uint32 and NonTrivial, capacities 16 and 31) exits 0 with no `correctness=fail` rows. Re-run `make -f benchmarks/etl/Makefile host` before treating any new number as comparable to that baseline.

Fixes now in the headers:

- `open_probe` returns not-found when the scan never saw the key, and an insert reuses the first deleted slot.
- `copy_assign` assigns into a live object. Trivial types still use `memcpy`. The C++ `HashMap` calls that path; the C API copy callback is unchanged.
- `Ring::pop_front` passes move-out, so the source is destroyed. `try_pop_front` pops into raw storage and then moves into the returned value.
- `writable_contiguous` returns the linear free run that starts at the write index.

ASan and UBSan are a separate `-O1` build (`--check`, no performance rows). The lifetime probe runs in that build.

Existing MemKit suites were already run on this tree and were not rerun for the benchmark: `make test_cpp` (32 C++ tests), `make test_c_api` (8 C API tests), and `make mcu` (4 MCU-shaped host examples). Logs: `out/regression_cpp.log`, `out/regression_c_api.log`, `out/regression_mcu.log`. MPU tests were not part of that pass.

## Aggregation rules

A workload is one row: container, operation, capacity, element, and occupancy or load.

Speedup = ETL median ns / MemKit median ns. Above 1, MemKit is faster. The writer leaves the speedup blank unless `correctness=pass` and both medians are positive.

Within a container, an operation's speedup is the geometric mean of its headline workloads. The container speedup is the geometric mean of those operation speedups. The platform speedup is the geometric mean of the five container speedups. Each operation has equal weight inside its container. Each container has equal weight. Raw row count is not the weight.

Headline filter, all of it:

- `scenario=primary`
- `cap_mode=runtime`
- `layout=embedded`
- `correctness=pass`
- `opt=O2`
- `lto=0`
- `loop_limited=0`

The inclusive platform geomean uses the same filter with `loop_limited` rows put back, when they have a speedup. Occupancy, load, collision, constant capacity, external storage, failure, and ETL-only behavior are separate sections.

A workload is a tie when `abs(memkit - etl) / max(memkit, etl) < 0.03`, or when each median lies inside the other library's `[p25, p75]`. An operation is a tie when its geomean speedup is in `[0.97, 1/0.97]`. The win percentage quoted first is the operation-level split. The workload-level split is reported next to it.

Code size is `__text` from separate `-Os -ffunction-sections -fdata-sections -Wl,-dead_strip` programs in `size_case.cpp`, one container and one library at a time, `uint32_t` capacity 64. The empty program is subtracted. Linker maps are under `out/size/`. This is not the size of the benchmark binary, and it is not an MCU image.

## Outputs

| File | Role |
| --- | --- |
| `out/O2.csv`, `out/O3.csv`, `out/Os.csv`, `out/O2-lto.csv` | Timed runs. Gitignored. |
| `out/asan.csv` | Correctness under ASan/UBSan. |
| `out/asm/probe.s` | `-O2` assembly of the probe functions. |
| `results.csv` | The four timed CSVs concatenated. |
| `results.json` | Environment text, the rules above, and the aggregated numbers. |
| `RESULTS.md` | The tables, generated from the CSVs. |
| `OPTIMIZATION_OPPORTUNITIES.md` | Ranked candidates after the baseline. Production headers are not modified. |

## Phase 2, not built

The pinned ETL has comparable types. They are not implemented in this harness.

| MemKit | ETL |
| --- | --- |
| `small_string` | `etl::string` |
| `deque` | `etl::deque` |
| `flat_map` | `etl::flat_map` |
| `objpool` | `etl::pool` |
| `spsc_queue` | `etl::queue_spsc_atomic` only. A lock-free queue is not compared with a non-atomic queue. |
| `pqueue` | `etl::priority_queue` |
| `list` | `etl::list`, `etl::forward_list` |

## Embedded ports

`platform.hpp` selects a port with exactly one of `MEMKIT_BENCH_PLATFORM_STM32F446`, `MEMKIT_BENCH_PLATFORM_ESP32S3`, or `MEMKIT_BENCH_PLATFORM_ESP32P4`. The host build defines none of them. RAM skip thresholds are half of 128 KiB, 256 KiB, and 512 KiB respectively. No board was identified or flashed for this report. Pi Zero 2 W is not in this port set.
