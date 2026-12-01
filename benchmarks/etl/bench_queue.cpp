#include "etl_profile.hpp"

#include <etl/queue.h>

#include "harness.hpp"

#include "memkit/containers/queue.hpp"

#include <cstdio>
#include <utility>

namespace {

template<class T, std::size_t N>
void fill_pair(memkit::Queue<T>& mk, etl::queue<T, N>& etl, const Prepared<T, N>& values, std::size_t n)
{
    mk.clear();
    etl.clear();
    for (std::size_t i = 0; i < n; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push(values.items[i]);
    }
}

template<class T, std::size_t N, bool Hide>
const char* check_queue(std::size_t cap)
{
    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Queue<T> mk;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        return "queue init";
    }
    etl::queue<T, N> etl;
    for (std::size_t i = 0; i < N; ++i) {
        if (!memkit::ok(mk.push_back(values.items[i]))) {
            return "queue push";
        }
        etl.push(values.items[i]);
    }
    if (mk.size() != N || etl.size() != N || !mk.full() || !etl.full()) {
        return "queue full size";
    }
    if (memkit::ok(mk.push_back(values.items[0]))) {
        return "queue memkit accepted a push when full";
    }
    etl.push(values.items[0]);
    if (etl.size() != N) {
        return "queue etl grew when full";
    }
    if (mk.data_at(0) == nullptr || !same(*mk.data_at(0), values.items[0]) ||
        !same(etl.front(), values.items[0])) {
        return "queue front";
    }
    if (mk.data_at(N - 1) == nullptr || !same(*mk.data_at(N - 1), values.items[N - 1]) ||
        !same(etl.back(), values.items[N - 1])) {
        return "queue back";
    }
    if (!store.intact()) {
        return "queue canary";
    }
    for (std::size_t i = 0; i < N; ++i) {
        RawSlot<T> slot;
        if (!memkit::ok(mk.pop_front(reinterpret_cast<T*>(slot.bytes)))) {
            return "queue pop";
        }
        slot.mark();
        T held{};
        etl.pop_into(held);
        if (!same(*slot.ptr(), values.items[i]) || !same(held, values.items[i])) {
            return "queue fifo mismatch";
        }
    }
    if (!mk.empty() || !etl.empty()) {
        return "queue not empty";
    }
    if (mk.pop_front(nullptr) != memkit::status::empty) {
        return "queue pop empty";
    }
    etl.pop();
    if (!etl.empty()) {
        return "queue etl pop empty";
    }

    // Wrap: fill, drop half, refill with the same prefix. Logical order must match.
    const std::size_t half = N / 2;
    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push(values.items[i]);
    }
    for (std::size_t i = 0; i < half; ++i) {
        RawSlot<T> slot;
        (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
        slot.mark();
        etl.pop();
    }
    for (std::size_t i = 0; i < half; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push(values.items[i]);
    }
    if (mk.size() != N || etl.size() != N) {
        return "queue wrap size";
    }
    for (std::size_t i = 0; i < N; ++i) {
        const std::size_t logical = (half + i) % N;
        const T& expect = logical < half ? values.items[half + logical] : values.items[logical - half];
        // After popping `half` and pushing values[0, half), the sequence is
        // values[half, N) followed by values[0, half).
        const T& want = i < (N - half) ? values.items[half + i] : values.items[i - (N - half)];
        (void)expect;
        if (mk.data_at(i) == nullptr || !same(*mk.data_at(i), want) || !same(etl.front(), *mk.data_at(0))) {
            return "queue wrap order";
        }
        if (i == 0 && !same(etl.front(), want)) {
            return "queue wrap front";
        }
    }
    if (!same(etl.back(), *mk.data_at(N - 1))) {
        return "queue wrap back";
    }
    mk.clear();
    etl.clear();
    if (!mk.empty() || !etl.empty() || !store.intact()) {
        return "queue clear";
    }
    return nullptr;
}

template<class T, std::size_t N, bool Hide>
void run_queue_case(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N)) {
        return;
    }
    const std::size_t cap = cap_of<Hide>(N);
    Row base;
    base.container = "queue";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.cap_mode = Hide ? "runtime" : "constant";
    base.scenario = Hide ? "primary" : "constant_cap";
    base.layout = "embedded";
    base.mk_object = sizeof(memkit::Queue<T>);
    base.mk_storage = sizeof(T) * N;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(etl::queue<T, N>);
    base.etl_storage = sizeof(T) * N;
    base.etl_ram = base.etl_object;
    base.etl_max = N;

    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }
    std::fprintf(stderr, "queue %s cap %zu %s\n", type_name<T>(), N, base.cap_mode);
    reset_life();
    const char* err = nullptr;
    {
        err = check_queue<T, N, Hide>(cap);
    }
    if (err == nullptr && !std::is_trivially_copyable_v<T> && life_balance() != 0) {
        err = "lifetime imbalance";
    }
    const char* ops[] = {"enqueue", "dequeue", "front", "back", "push_pop_pair", "fill_then_drain",
                         "clear_full", "push_full", "pop_empty"};
    if (err != nullptr) {
        std::fprintf(stderr, "  FAIL %s\n", err);
        for (const char* op : ops) {
            emit_fail(w, base, op, err);
        }
        return;
    }
    if (!opt.perf) {
        for (const char* op : ops) {
            Row row = base;
            row.operation = op;
            row.notes = "check only";
            w.emit(row);
        }
        return;
    }

    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Queue<T> mk;
    etl::queue<T, N> etl;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        emit_fail(w, base, "enqueue", "init failed");
        return;
    }
    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;
    const std::size_t half = N / 2;

    measure_op(
        w, base, "enqueue",
        "Per inserted element into an empty queue. Host batches are clear() plus N inserts under one clock pair. Trivial clear is O(1). Non-trivial clear destroys N elements and is included.",
        "element", "segment", segs * N, segs, reps,
        [&]() {
            return time_segments(
                segs, segs * N, [&]() { mk.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.push_back(values.items[i]));
                    }
                    bench_consume(store.bytes, sizeof store.bytes);
                    return acc;
                }
            );
        },
        [&]() {
            return time_segments(
                segs, segs * N, [&]() { etl.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.push(values.items[i]);
                    }
                    bench_consume(&etl, sizeof etl);
                    return acc;
                }
            );
        }
    );

    measure_op(
        w, base, "dequeue",
        "Per removed element. Host time is (refill+pop) minus (refill+clear), so destructors common to both cancel. fill_then_drain still includes construction and destruction. MemKit pop_front(T*) move-constructs; ETL pop_into move-assigns.",
        "element", "delta", segs * N, 2, reps,
        [&]() {
            return time_delta(
                segs, segs * N,
                [&]() {
                    mk.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        (void)mk.push_back(values.items[i]);
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    RawSlot<T> slot;
                    for (std::size_t i = 0; i < N; ++i) {
                        slot.release();
                        const auto st = mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                        acc += st_bit(st);
                        if (memkit::ok(st)) {
                            slot.mark();
                            acc += fingerprint(*slot.ptr());
                        }
                    }
                    return acc;
                },
                [&]() -> std::uint64_t {
                    mk.clear();
                    return 0;
                }
            );
        },
        [&]() {
            T held{};
            return time_delta(
                segs, segs * N,
                [&]() {
                    etl.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.push(values.items[i]);
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.pop_into(held);
                        acc += fingerprint(held);
                    }
                    return acc;
                },
                [&]() -> std::uint64_t {
                    etl.clear();
                    return 0;
                }
            );
        }
    );

    auto wrap_fill = [&]() {
        fill_pair(mk, etl, values, N);
        for (std::size_t i = 0; i < half; ++i) {
            RawSlot<T> slot;
            (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
            slot.mark();
            etl.pop();
        }
        for (std::size_t i = 0; i < half; ++i) {
            (void)mk.push_back(values.items[i]);
            etl.push(values.items[i]);
        }
    };
    wrap_fill();
    const std::uint64_t reads = batch_repeats(1) * 64;
    measure_op(
        w, base, "front",
        "Read of the oldest element on a wrapped full queue. MemKit data_at(0); ETL front().",
        "element", "loop", reads, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(*mk.data_at(0));
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        },
        [&]() {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(etl.front());
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        }
    );
    measure_op(
        w, base, "back",
        "Read of the newest element on a wrapped full queue. MemKit data_at(size-1); ETL back().",
        "element", "loop", reads, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            const std::size_t last = mk.size() - 1;
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(*mk.data_at(last));
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        },
        [&]() {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(etl.back());
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        }
    );

    mk.clear();
    etl.clear();
    const std::uint64_t pairs = segs * N;
    measure_op(
        w, base, "push_pop_pair",
        "One op is one enqueue plus one dequeue. An untimed prelude of 3N pairs advances the cursors so the timed region is already wrapping.",
        "pair", "loop", pairs, 1, reps,
        [&]() {
            for (int round = 0; round < 3; ++round) {
                for (std::size_t i = 0; i < N; ++i) {
                    (void)mk.push_back(values.items[i]);
                    RawSlot<T> slot;
                    (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                    slot.mark();
                }
            }
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            RawSlot<T> slot;
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push_back(values.items[i]));
                    slot.release();
                    const auto st = mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                    acc += st_bit(st);
                    if (memkit::ok(st)) {
                        slot.mark();
                        acc += fingerprint(*slot.ptr());
                    }
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs);
        },
        [&]() {
            for (int round = 0; round < 3; ++round) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                    etl.pop();
                }
            }
            std::uint64_t acc = 0;
            T held{};
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                    etl.pop_into(held);
                    acc += fingerprint(held);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs);
        }
    );

    measure_op(
        w, base, "fill_then_drain",
        "Per element touch while filling an empty queue and then draining it.",
        "element", "loop", pairs * 2, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push_back(values.items[i]));
                }
                bench_consume(store.bytes, sizeof store.bytes);
                RawSlot<T> slot;
                for (std::size_t i = 0; i < N; ++i) {
                    slot.release();
                    const auto st = mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                    acc += st_bit(st);
                    if (memkit::ok(st)) {
                        slot.mark();
                        acc += fingerprint(*slot.ptr());
                    }
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs * 2);
        },
        [&]() {
            std::uint64_t acc = 0;
            T held{};
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                }
                for (std::size_t i = 0; i < N; ++i) {
                    etl.pop_into(held);
                    acc += fingerprint(held);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs * 2);
        }
    );

    measure_op(
        w, base, "clear_full",
        "One clear of a full queue. The refill runs before the clock. A clear shorter than the host tick is loop-limited.",
        "container", "once", 1, 1, reps,
        [&]() {
            return time_one(
                [&]() {
                    if (mk.empty()) {
                        for (std::size_t i = 0; i < N; ++i) {
                            (void)mk.push_back(values.items[i]);
                        }
                    }
                },
                [&]() -> std::uint64_t {
                    mk.clear();
                    return mk.size();
                }
            );
        },
        [&]() {
            return time_one(
                [&]() {
                    if (etl.empty()) {
                        for (std::size_t i = 0; i < N; ++i) {
                            etl.push(values.items[i]);
                        }
                    }
                },
                [&]() -> std::uint64_t {
                    etl.clear();
                    return etl.size();
                }
            );
        }
    );

    Row fail = base;
    fail.scenario = "failure";
    fill_pair(mk, etl, values, N);
    measure_op(
        w, fail, "push_full",
        "Rejected enqueue on a full queue. Volatile anchor; ETL also calls error_handler::error().",
        "call", "loop", 4000, 1, reps,
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.push_back(values.items[0]));
                bench_fail_anchor += acc;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                etl.push(values.items[0]);
                acc += etl.size();
                bench_fail_anchor += acc;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        }
    );
    mk.clear();
    etl.clear();
    measure_op(
        w, fail, "pop_empty",
        "Rejected dequeue on an empty queue.",
        "call", "loop", 4000, 1, reps,
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.pop_front(nullptr));
                bench_fail_anchor += acc;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                etl.pop();
                acc += etl.size();
                bench_fail_anchor += acc;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        }
    );

    if constexpr (Hide) {
        if ((std::is_same_v<T, std::uint32_t> || std::is_same_v<T, Pod32>) && focus_cap(N)) {
            for (int pct : kOccupancy) {
                if (pct >= 100) {
                    continue;
                }
                const std::size_t nlive = std::max<std::size_t>(1, N * static_cast<std::size_t>(pct) / 100u);
                fill_pair(mk, etl, values, nlive);
                Row occ = base;
                occ.scenario = "occupancy";
                occ.occupancy = occ_label(pct);
                const std::uint64_t nops = segs * 32;
                measure_op(
                    w, occ, "push_pop_pair",
                    "Pairs at a stable occupancy. The queue is prefilled outside the timer.",
                    "pair", "loop", nops, 1, reps,
                    [&]() {
                        std::uint64_t acc = 0;
                        const auto a = now_ticks();
                        RawSlot<T> slot;
                        for (std::uint64_t i = 0; i < nops; ++i) {
                            acc += st_bit(mk.push_back(values.items[i % N]));
                            slot.release();
                            const auto st = mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                            acc += st_bit(st);
                            if (memkit::ok(st)) {
                                slot.mark();
                                acc += fingerprint(*slot.ptr());
                            }
                        }
                        const auto b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(nops);
                    },
                    [&]() {
                        std::uint64_t acc = 0;
                        T held{};
                        const auto a = now_ticks();
                        for (std::uint64_t i = 0; i < nops; ++i) {
                            etl.push(values.items[i % N]);
                            etl.pop_into(held);
                            acc += fingerprint(held);
                        }
                        const auto b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(nops);
                    }
                );
            }
        }
    }
}

} // namespace

void run_queue(const Options& opt, Writer& w)
{
    if (!opt.want("queue")) {
        return;
    }
#if defined(MEMKIT_BENCH_QUICK)
    run_queue_case<std::uint32_t, 16, true>(opt, w);
    run_queue_case<std::uint32_t, 31, true>(opt, w);
    run_queue_case<NonTrivial, 16, true>(opt, w);
    run_queue_case<NonTrivial, 31, true>(opt, w);
#else
#define QCASE(T, N) run_queue_case<T, N, true>(opt, w);
#define QTYPE(T)                                                                                   \
    QCASE(T, 8) QCASE(T, 16) QCASE(T, 32) QCASE(T, 64) QCASE(T, 128) QCASE(T, 256) QCASE(T, 512)   \
        QCASE(T, 1024) QCASE(T, 15) QCASE(T, 31) QCASE(T, 63) QCASE(T, 100)
    QTYPE(std::uint8_t)
    QTYPE(std::uint32_t)
    QTYPE(std::uint64_t)
    QTYPE(Pod16)
    QTYPE(Pod32)
    QTYPE(Pod64)
    QTYPE(NonTrivial)
#undef QCASE
#define QCASE(T, N) run_queue_case<T, N, false>(opt, w);
    QTYPE(std::uint32_t)
    QTYPE(Pod32)
#undef QCASE
#undef QTYPE
#endif
}
