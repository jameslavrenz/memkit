#include "etl_profile.hpp"

#include <etl/stack.h>

#include "harness.hpp"

#include "memkit/containers/stack.hpp"

#include <cstdio>
#include <utility>

namespace {

template<class T, std::size_t N>
void fill_stack(memkit::Stack<T>& mk, etl::stack<T, N>& etl, const Prepared<T, N>& values, std::size_t n)
{
    mk.clear();
    etl.clear();
    for (std::size_t i = 0; i < n; ++i) {
        (void)mk.push(values.items[i]);
        etl.push(values.items[i]);
    }
}

template<class T, std::size_t N, bool Hide>
const char* check_stack(std::size_t cap)
{
    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Stack<T> mk;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        return "stack init";
    }
    etl::stack<T, N> etl;
    for (std::size_t i = 0; i < N; ++i) {
        if (!memkit::ok(mk.push(values.items[i]))) {
            return "stack push";
        }
        etl.push(values.items[i]);
    }
    if (mk.size() != N || etl.size() != N || !mk.full() || !etl.full()) {
        return "stack full size";
    }
    if (memkit::ok(mk.push(values.items[0]))) {
        return "stack memkit accepted a push when full";
    }
    etl.push(values.items[0]);
    if (etl.size() != N) {
        return "stack etl grew when full";
    }
    if (mk.top() == nullptr || !same(*mk.top(), values.items[N - 1]) ||
        !same(etl.top(), values.items[N - 1])) {
        return "stack top";
    }
    if (!store.intact() || reinterpret_cast<std::uintptr_t>(mk.top()) % alignof(T) != 0) {
        return "stack alignment";
    }
    for (std::size_t i = 0; i < N; ++i) {
        RawSlot<T> slot;
        if (!memkit::ok(mk.pop(reinterpret_cast<T*>(slot.bytes)))) {
            return "stack pop";
        }
        slot.mark();
        T held{};
        etl.pop_into(held);
        if (!same(*slot.ptr(), values.items[N - 1 - i]) || !same(held, *slot.ptr())) {
            return "stack lifo mismatch";
        }
    }
    if (!mk.empty() || !etl.empty()) {
        return "stack not empty";
    }
    if (mk.pop(nullptr) != memkit::status::empty || mk.top() != nullptr) {
        return "stack pop empty";
    }
    etl.pop();
    if (!etl.empty()) {
        return "stack etl pop empty";
    }
    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.push(values.items[i]);
        etl.push(values.items[i]);
    }
    mk.clear();
    etl.clear();
    if (!mk.empty() || !etl.empty() || !store.intact()) {
        return "stack clear";
    }
    return nullptr;
}

template<class T, std::size_t N, bool Hide>
void run_stack_case(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N)) {
        return;
    }
    const std::size_t cap = cap_of<Hide>(N);
    Row base;
    base.container = "stack";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.cap_mode = Hide ? "runtime" : "constant";
    base.scenario = Hide ? "primary" : "constant_cap";
    base.layout = "embedded";
    base.mk_object = sizeof(memkit::Stack<T>);
    base.mk_storage = sizeof(T) * N;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(etl::stack<T, N>);
    base.etl_storage = sizeof(T) * N;
    base.etl_ram = base.etl_object;
    base.etl_max = N;

    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }
    std::fprintf(stderr, "stack %s cap %zu %s\n", type_name<T>(), N, base.cap_mode);
    reset_life();
    const char* err = nullptr;
    {
        err = check_stack<T, N, Hide>(cap);
    }
    if (err == nullptr && !std::is_trivially_copyable_v<T> && life_balance() != 0) {
        err = "lifetime imbalance";
    }
    const char* ops[] = {"push", "pop", "top", "push_pop_pair", "fill_then_drain", "clear_full",
                         "push_full", "pop_empty"};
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
    memkit::Stack<T> mk;
    etl::stack<T, N> etl;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        emit_fail(w, base, "push", "init failed");
        return;
    }
    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;

    measure_op(
        w, base, "push",
        "Per inserted element into an empty stack. Host batches are clear() plus N inserts under one clock pair. Trivial clear is O(1). Non-trivial clear destroys N elements and is included.",
        "element", "segment", segs * N, segs, reps,
        [&]() {
            return time_segments(
                segs, segs * N, [&]() { mk.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.push(values.items[i]));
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
        w, base, "pop",
        "Per removed element. Host time is (refill+pop) minus (refill+clear), so destructors common to both cancel. fill_then_drain still includes construction and destruction. MemKit pop(T*) move-constructs into raw storage. ETL pop_into move-assigns into a live object.",
        "element", "delta", segs * N, 2, reps,
        [&]() {
            return time_delta(
                segs, segs * N,
                [&]() {
                    mk.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        (void)mk.push(values.items[i]);
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    RawSlot<T> slot;
                    for (std::size_t i = 0; i < N; ++i) {
                        slot.release();
                        const auto st = mk.pop(reinterpret_cast<T*>(slot.bytes));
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

    fill_stack(mk, etl, values, N);
    const std::uint64_t reads = batch_repeats(1);
    measure_op(
        w, base, "top",
        "Read of the newest element on a full stack. MemKit top() returns a pointer. ETL top() returns a reference.",
        "element", "loop", reads, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(*mk.top());
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < reads; ++i) {
                acc += fingerprint(etl.top());
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(reads);
        }
    );

    mk.clear();
    etl.clear();
    const std::uint64_t pairs = segs * N;
    measure_op(
        w, base, "push_pop_pair",
        "One op is one push plus one pop. The stack stays empty between pairs.",
        "pair", "loop", pairs, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            RawSlot<T> slot;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push(values.items[i]));
                    slot.release();
                    const auto st = mk.pop(reinterpret_cast<T*>(slot.bytes));
                    acc += st_bit(st);
                    if (memkit::ok(st)) {
                        slot.mark();
                        acc += fingerprint(*slot.ptr());
                    }
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs);
        },
        [&]() {
            std::uint64_t acc = 0;
            T held{};
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                    etl.pop_into(held);
                    acc += fingerprint(held);
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs);
        }
    );

    measure_op(
        w, base, "fill_then_drain",
        "Per element touch. Each batch pushes N elements and then pops them.",
        "element", "loop", pairs * 2, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            RawSlot<T> slot;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push(values.items[i]));
                }
                bench_consume(store.bytes, sizeof store.bytes);
                for (std::size_t i = 0; i < N; ++i) {
                    slot.release();
                    const auto st = mk.pop(reinterpret_cast<T*>(slot.bytes));
                    acc += st_bit(st);
                    if (memkit::ok(st)) {
                        slot.mark();
                        acc += fingerprint(*slot.ptr());
                    }
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs * 2);
        },
        [&]() {
            std::uint64_t acc = 0;
            T held{};
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                }
                for (std::size_t i = 0; i < N; ++i) {
                    etl.pop_into(held);
                    acc += fingerprint(held);
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs * 2);
        }
    );

    measure_op(
        w, base, "clear_full",
        "One clear of a full stack. The refill runs before the clock. A clear shorter than the host tick is loop-limited.",
        "container", "once", 1, 1, reps,
        [&]() {
            return time_one(
                [&]() {
                    if (mk.empty()) {
                        for (std::size_t i = 0; i < N; ++i) {
                            (void)mk.push(values.items[i]);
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
    fill_stack(mk, etl, values, N);
    measure_op(
        w, fail, "push_full",
        "Rejected push on a full stack. Volatile anchor; ETL also calls error_handler::error().",
        "call", "loop", 4000, 1, reps,
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.push(values.items[0]));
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
        "Rejected pop on an empty stack.",
        "call", "loop", 4000, 1, reps,
        [&]() {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.pop(nullptr));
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
                const std::size_t nlive =
                    std::max<std::size_t>(1, N * static_cast<std::size_t>(pct) / 100u);
                fill_stack(mk, etl, values, nlive);
                Row occ = base;
                occ.scenario = "occupancy";
                occ.occupancy = occ_label(pct);
                const std::uint64_t nops = segs * 16;
                measure_op(
                    w, occ, "top",
                    "Top read at a stable occupancy.",
                    "element", "loop", nops, 1, reps,
                    [&]() {
                        std::uint64_t acc = 0;
                        const auto a = now_ticks();
                        for (std::uint64_t i = 0; i < nops; ++i) {
                            acc += fingerprint(*mk.top());
                        }
                        const auto b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(nops);
                    },
                    [&]() {
                        std::uint64_t acc = 0;
                        const auto a = now_ticks();
                        for (std::uint64_t i = 0; i < nops; ++i) {
                            acc += fingerprint(etl.top());
                        }
                        const auto b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(nops);
                    }
                );
                measure_op(
                    w, occ, "push_pop_pair",
                    "Pairs that preserve occupancy. Not run at 100 percent because a full stack rejects the push.",
                    "pair", "loop", nops, 1, reps,
                    [&]() {
                        std::uint64_t acc = 0;
                        RawSlot<T> slot;
                        const auto a = now_ticks();
                        for (std::uint64_t i = 0; i < nops; ++i) {
                            acc += st_bit(mk.push(values.items[i % N]));
                            slot.release();
                            const auto st = mk.pop(reinterpret_cast<T*>(slot.bytes));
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

void run_stack(const Options& opt, Writer& w)
{
    if (!opt.want("stack")) {
        return;
    }
#if defined(MEMKIT_BENCH_QUICK)
    run_stack_case<std::uint32_t, 16, true>(opt, w);
    run_stack_case<std::uint32_t, 31, true>(opt, w);
    run_stack_case<NonTrivial, 16, true>(opt, w);
    run_stack_case<NonTrivial, 31, true>(opt, w);
#else
#define SCASE(T, N) run_stack_case<T, N, true>(opt, w);
#define STYPE(T)                                                                                   \
    SCASE(T, 8) SCASE(T, 16) SCASE(T, 32) SCASE(T, 64) SCASE(T, 128) SCASE(T, 256) SCASE(T, 512)   \
        SCASE(T, 1024) SCASE(T, 15) SCASE(T, 31) SCASE(T, 63) SCASE(T, 100)
    STYPE(std::uint8_t)
    STYPE(std::uint32_t)
    STYPE(std::uint64_t)
    STYPE(Pod16)
    STYPE(Pod32)
    STYPE(Pod64)
    STYPE(NonTrivial)
#undef SCASE
#define SCASE(T, N) run_stack_case<T, N, false>(opt, w);
    STYPE(std::uint32_t)
    STYPE(Pod32)
#undef SCASE
#undef STYPE
#endif
}
