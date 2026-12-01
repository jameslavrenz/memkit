#include "etl_profile.hpp"

#include <etl/vector.h>

#include "harness.hpp"

#include "memkit/containers/vector.hpp"

#include <cstdio>
#include <utility>

namespace {

template<class T, std::size_t N, bool Hide>
const char* check_vector(std::size_t cap)
{
    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Vector<T> v;
    if (!memkit::ok(v.init(store.bytes, cap))) {
        return "memkit init failed";
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (!memkit::ok(v.push_back(values.items[i]))) {
            return "memkit push failed before capacity";
        }
    }
    if (v.size() != N) {
        return "memkit size after fill";
    }
    if (memkit::ok(v.push_back(values.items[0]))) {
        return "memkit push succeeded when full";
    }
    if (!store.intact()) {
        return "memkit canary after fill";
    }
    const T* first = v.at(0);
    if (first == nullptr ||
        reinterpret_cast<std::uintptr_t>(first) % alignof(T) != 0) {
        return "memkit alignment";
    }
    if (v.at(N) != nullptr) {
        return "memkit at(cap) was not null";
    }
    for (std::size_t i = 0; i < N; ++i) {
        const T* p = v.at(i);
        if (p == nullptr || !same(*p, values.items[i])) {
            return "memkit index mismatch";
        }
    }
    std::uint64_t mk_fp = 0;
    std::uint64_t ref_fp = 0;
    for (const T& item : v.elements()) {
        mk_fp += fingerprint(item);
    }
    for (std::size_t i = 0; i < N; ++i) {
        ref_fp += fingerprint(values.items[i]);
    }
    if (mk_fp != ref_fp) {
        return "memkit iteration mismatch";
    }

    etl::vector<T, N> e;
    for (std::size_t i = 0; i < N; ++i) {
        e.push_back(values.items[i]);
    }
    if (e.size() != N) {
        return "etl size after fill";
    }
    e.push_back(values.items[0]);
    if (e.size() != N) {
        return "etl grew past capacity";
    }
    if (reinterpret_cast<std::uintptr_t>(&e[0]) % alignof(T) != 0) {
        return "etl alignment";
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (!same(e[i], values.items[i]) || !same(e[i], *v.at(i))) {
            return "etl/memkit value mismatch";
        }
    }

    v.clear();
    if (!memkit::ok(v.emplace_back(values.items[0])) || v.size() != 1 ||
        !same(*v.at(0), values.items[0])) {
        return "memkit emplace_back";
    }
    e.clear();
    e.emplace_back(values.items[0]);
    if (e.size() != 1 || !same(e[0], values.items[0])) {
        return "etl emplace_back";
    }

    v.clear();
    e.clear();
    for (std::size_t i = 0; i < N; ++i) {
        (void)v.push_back(values.items[i]);
        e.push_back(values.items[i]);
    }
    for (std::size_t i = 0; i < N; ++i) {
        RawSlot<T> slot;
        if (!memkit::ok(v.pop_back(reinterpret_cast<T*>(slot.bytes)))) {
            return "memkit pop failed";
        }
        slot.mark();
        T held{};
        held = std::move(e.back());
        e.pop_back();
        if (!same(*slot.ptr(), values.items[N - 1 - i]) || !same(held, *slot.ptr())) {
            return "pop value mismatch";
        }
    }
    if (!v.empty() || !e.empty()) {
        return "not empty after drain";
    }
    if (v.pop_back(nullptr) != memkit::status::empty) {
        return "memkit pop on empty";
    }
    e.pop_back();
    if (!e.empty()) {
        return "etl pop on empty changed size";
    }
    for (std::size_t i = 0; i < N; ++i) {
        (void)v.push_back(values.items[i]);
    }
    v.clear();
    if (!v.empty() || !store.intact()) {
        return "memkit clear";
    }
    return nullptr;
}

template<class T, std::size_t N, bool Hide>
void run_vector_case(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N)) {
        return;
    }
    const std::size_t cap = cap_of<Hide>(N);
    Row base;
    base.container = "vector";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.cap_mode = Hide ? "runtime" : "constant";
    base.scenario = Hide ? "primary" : "constant_cap";
    base.layout = "embedded";
    base.mk_object = sizeof(memkit::Vector<T>);
    base.mk_storage = sizeof(T) * N;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(etl::vector<T, N>);
    base.etl_storage = sizeof(T) * N;
    base.etl_ram = base.etl_object;
    base.etl_max = N;
    base.mk_slots = N;

    emit_unsupported(w, base, "insert_begin", "MemKit Vector has no positional insert");
    emit_unsupported(w, base, "insert_middle", "MemKit Vector has no positional insert");
    emit_unsupported(w, base, "insert_end", "Use push_back; MemKit Vector has no insert");
    emit_unsupported(w, base, "erase_begin", "MemKit Vector has no erase");
    emit_unsupported(w, base, "erase_middle", "MemKit Vector has no erase");
    emit_unsupported(w, base, "erase_end", "Use pop_back; MemKit Vector has no erase");
    emit_unsupported(w, base, "bulk_insert", "MemKit Vector has no range insert");

    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }

    std::fprintf(stderr, "vector %s cap %zu %s\n", type_name<T>(), N, base.cap_mode);
    reset_life();
    const char* err = nullptr;
    {
        err = check_vector<T, N, Hide>(cap);
    }
    if (err == nullptr && !std::is_trivially_copyable_v<T> && life_balance() != 0) {
        err = "lifetime imbalance";
    }
    const char* timed_ops[] = {
        "init_destroy_empty", "push_back", "pop_back", "emplace_back", "index",
        "iterate", "clear_full", "fill_then_drain", "push_full", "pop_empty"};
    if (err != nullptr) {
        std::fprintf(stderr, "  FAIL %s\n", err);
        for (const char* op : timed_ops) {
            emit_fail(w, base, op, err);
        }
        return;
    }
    if (!opt.perf) {
        for (const char* op : timed_ops) {
            Row row = base;
            row.operation = op;
            row.correctness = "pass";
            row.notes = "check only";
            w.emit(row);
        }
        return;
    }

    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Vector<T> mk;
    etl::vector<T, N> etl;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        emit_fail(w, base, "push_back", "init failed at perf setup");
        return;
    }

    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;

    {
        Row row = base;
        measure_op(
            w, row, "init_destroy_empty",
            "Times default construction, init, and destruction of an empty container. ETL binds its internal buffer in the constructor; MemKit init() binds caller storage.",
            "container", "loop", 2000, 1, reps,
            [&]() -> double {
                constexpr std::uint64_t n = 2000;
                std::uint64_t acc = 0;
                const std::uint64_t a = now_ticks();
                for (std::uint64_t i = 0; i < n; ++i) {
                    memkit::Vector<T> local;
                    acc += st_bit(local.init(store.bytes, cap));
                }
                const std::uint64_t b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(n);
            },
            [&]() -> double {
                constexpr std::uint64_t n = 2000;
                std::uint64_t acc = 0;
                const std::uint64_t a = now_ticks();
                for (std::uint64_t i = 0; i < n; ++i) {
                    etl::vector<T, N> local;
                    acc += local.size();
                }
                const std::uint64_t b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(n);
            }
        );
        (void)row;
    }

    mk.clear();
    etl.clear();

    measure_op(
        w, base, "push_back",
        "Per inserted element. Host batches are clear() plus N inserts under one clock pair. Trivial clear is O(1). Non-trivial clear destroys N elements and is included.",
        "element", "segment", segs * N, segs, reps,
        [&]() -> double {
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
        [&]() -> double {
            return time_segments(
                segs, segs * N, [&]() { etl.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.push_back(values.items[i]);
                    }
                    bench_consume(&etl, sizeof etl);
                    return acc;
                }
            );
        }
    );

    measure_op(
        w, base, "emplace_back",
        "MemKit emplace_back constructs a temporary then move-pushes it. ETL emplace_back constructs in place. The batch includes clear(), same as push_back.",
        "element", "segment", segs * N, segs, reps,
        [&]() -> double {
            return time_segments(
                segs, segs * N, [&]() { mk.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.emplace_back(values.items[i]));
                    }
                    bench_consume(store.bytes, sizeof store.bytes);
                    return acc;
                }
            );
        },
        [&]() -> double {
            return time_segments(
                segs, segs * N, [&]() { etl.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.emplace_back(values.items[i]);
                    }
                    bench_consume(&etl, sizeof etl);
                    return acc;
                }
            );
        }
    );

    measure_op(
        w, base, "pop_back",
        "Per removed element. Host time is (refill+pop) minus (refill+clear), so destructors common to both cancel. fill_then_drain still includes construction and destruction. MemKit pop_back(T*) move-constructs into raw storage. ETL move-assigns from back() then pop_back().",
        "element", "delta", segs * N, 2, reps,
        [&]() -> double {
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
                        const auto st = mk.pop_back(reinterpret_cast<T*>(slot.bytes));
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
        [&]() -> double {
            T held{};
            return time_delta(
                segs, segs * N,
                [&]() {
                    etl.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.push_back(values.items[i]);
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        held = std::move(etl.back());
                        etl.pop_back();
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

    mk.clear();
    etl.clear();
    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push_back(values.items[i]);
    }
    const std::uint64_t scans = batch_repeats(N);
    measure_op(
        w, base, "index",
        "Per element. MemKit at() always bounds-checks. ETL operator[] checks in this build.",
        "element", "loop", scans * N, 1, reps,
        [&]() -> double {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += fingerprint(*mk.at(i));
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        },
        [&]() -> double {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += fingerprint(etl[i]);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );

    measure_op(
        w, base, "iterate",
        "Per element visited through MemKit elements() and ETL iterators.",
        "element", "loop", scans * N, 1, reps,
        [&]() -> double {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (const T& item : mk.elements()) {
                    acc += fingerprint(item);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        },
        [&]() -> double {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (const T& item : etl) {
                    acc += fingerprint(item);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );

    measure_op(
        w, base, "clear_full",
        "One clear of a full container. The refill runs before the clock. A clear shorter than the host tick is loop-limited.",
        "container", "once", 1, 1, reps,
        [&]() -> double {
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
        [&]() -> double {
            return time_one(
                [&]() {
                    if (etl.empty()) {
                        for (std::size_t i = 0; i < N; ++i) {
                            etl.push_back(values.items[i]);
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

    mk.clear();
    etl.clear();
    measure_op(
        w, base, "fill_then_drain",
        "Per element touch. Each batch pushes N elements and then pops them. Includes both directions.",
        "element", "loop", scans * N * 2, 1, reps,
        [&]() -> double {
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push_back(values.items[i]));
                }
                bench_consume(store.bytes, sizeof store.bytes);
                RawSlot<T> slot;
                for (std::size_t i = 0; i < N; ++i) {
                    slot.release();
                    const auto st = mk.pop_back(reinterpret_cast<T*>(slot.bytes));
                    acc += st_bit(st);
                    if (memkit::ok(st)) {
                        slot.mark();
                        acc += fingerprint(*slot.ptr());
                    }
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N * 2);
        },
        [&]() -> double {
            std::uint64_t acc = 0;
            T held{};
            const std::uint64_t a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push_back(values.items[i]);
                }
                for (std::size_t i = 0; i < N; ++i) {
                    held = std::move(etl.back());
                    etl.pop_back();
                    acc += fingerprint(held);
                }
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N * 2);
        }
    );

    Row fail = base;
    fail.scenario = "failure";
    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push_back(values.items[i]);
    }
    measure_op(
        w, fail, "push_full",
        "Rejected push on a full container. Each iteration is anchored with a volatile add so the call cannot be deleted. ETL failure also enters error_handler::error().",
        "call", "loop", 4000, 1, reps,
        [&]() -> double {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.push_back(values.items[0]));
                bench_fail_anchor += acc;
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() -> double {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                etl.push_back(values.items[0]);
                acc += etl.size();
                bench_fail_anchor += acc;
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        }
    );

    mk.clear();
    etl.clear();
    measure_op(
        w, fail, "pop_empty",
        "Rejected pop on an empty container. Volatile anchor and ETL error handler apply, as with push_full.",
        "call", "loop", 4000, 1, reps,
        [&]() -> double {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.pop_back(nullptr));
                bench_fail_anchor += acc;
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() -> double {
            constexpr std::uint64_t n = 4000;
            std::uint64_t acc = 0;
            const std::uint64_t a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                etl.pop_back();
                acc += etl.size();
                bench_fail_anchor += acc;
            }
            const std::uint64_t b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        }
    );

    if constexpr (Hide) {
        if ((std::is_same_v<T, std::uint32_t> || std::is_same_v<T, Pod32>) && focus_cap(N)) {
            for (int pct : kOccupancy) {
                if (pct == 100) {
                    continue;
                }
                const std::size_t nlive = std::max<std::size_t>(1, N * static_cast<std::size_t>(pct) / 100u);
                mk.clear();
                etl.clear();
                for (std::size_t i = 0; i < nlive; ++i) {
                    (void)mk.push_back(values.items[i]);
                    etl.push_back(values.items[i]);
                }
                Row occ = base;
                occ.scenario = "occupancy";
                occ.occupancy = occ_label(pct);
                const std::uint64_t occ_scans = batch_repeats(nlive);
                measure_op(
                    w, occ, "index",
                    "Indexed reads of a partially filled vector.",
                    "element", "loop", occ_scans * nlive, 1, reps,
                    [&]() -> double {
                        std::uint64_t acc = 0;
                        const std::uint64_t a = now_ticks();
                        for (std::uint64_t r = 0; r < occ_scans; ++r) {
                            for (std::size_t i = 0; i < nlive; ++i) {
                                acc += fingerprint(*mk.at(i));
                            }
                        }
                        const std::uint64_t b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(occ_scans * nlive);
                    },
                    [&]() -> double {
                        std::uint64_t acc = 0;
                        const std::uint64_t a = now_ticks();
                        for (std::uint64_t r = 0; r < occ_scans; ++r) {
                            for (std::size_t i = 0; i < nlive; ++i) {
                                acc += fingerprint(etl[i]);
                            }
                        }
                        const std::uint64_t b = now_ticks();
                        bench_consume_u64(acc);
                        return ticks_to_ns(b - a) / static_cast<double>(occ_scans * nlive);
                    }
                );
            }
        }
    }

    if (!std::is_trivially_copyable_v<T> && life_balance() != static_cast<int>(N)) {
        std::fprintf(stderr, "  lifetime drift after vector perf balance=%d\n", life_balance());
        ++w.failures;
    }
}

template<class T>
const char* check_vector_ext(std::size_t n, ByteStore<T, 1024>& mk_store, ByteStore<T, 1024>& etl_store)
{
    Prepared<T, 1024> values;
    memkit::Vector<T> v;
    if (!memkit::ok(v.init(mk_store.bytes, n))) {
        return "ext memkit init";
    }
    etl::vector_ext<T> e(etl_store.bytes, n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!memkit::ok(v.push_back(values.items[i]))) {
            return "ext memkit push";
        }
        e.push_back(values.items[i]);
    }
    if (v.size() != n || e.size() != n) {
        return "ext size";
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!same(*v.at(i), e[i])) {
            return "ext mismatch";
        }
    }
    if (memkit::ok(v.push_back(values.items[0])) || (e.push_back(values.items[0]), e.size() != n)) {
        return "ext full behavior";
    }
    return nullptr;
}

template<class T>
void run_vector_ext(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>())) {
        return;
    }
    ByteStore<T, 1024> mk_store;
    ByteStore<T, 1024> etl_store;
    Prepared<T, 1024> values;
    for (std::size_t n : kCaps) {
        if (!opt.cap_ok(n)) {
            continue;
        }
        const std::size_t cap = bench_hide(n);
        Row base;
        base.container = "vector";
        base.element = type_name<T>();
        base.elem_bytes = static_cast<int>(sizeof(T));
        base.elem_align = static_cast<int>(alignof(T));
        base.capacity = n;
        base.usable = n;
        base.cap_mode = "runtime";
        base.scenario = "external";
        base.layout = "external";
        base.mk_object = sizeof(memkit::Vector<T>);
        base.mk_storage = sizeof(T) * n;
        base.mk_ram = base.mk_object + base.mk_storage;
        base.etl_object = sizeof(etl::vector_ext<T>);
        base.etl_storage = sizeof(T) * n;
        base.etl_ram = base.etl_object + base.etl_storage;
        base.etl_max = n;
        const char* err = check_vector_ext<T>(cap, mk_store, etl_store);
        if (err != nullptr) {
            emit_fail(w, base, "push_back", err);
            continue;
        }
        if (!opt.perf) {
            continue;
        }
        memkit::Vector<T> mk;
        etl::vector_ext<T> etl(etl_store.bytes, cap);
        (void)mk.init(mk_store.bytes, cap);
        const std::uint64_t segs = batch_repeats(n);
        measure_op(
            w, base, "push_back",
            "External-storage secondary comparison. Both capacities are runtime values. Excluded from the headline geomean.",
            "element", "segment", segs * n, segs, opt.reps,
            [&]() -> double {
                return time_segments(
                    segs, segs * n, [&]() { mk.clear(); },
                    [&]() -> std::uint64_t {
                        std::uint64_t acc = 0;
                        for (std::size_t i = 0; i < n; ++i) {
                            acc += st_bit(mk.push_back(values.items[i]));
                        }
                        bench_consume(mk_store.bytes, sizeof(T) * n);
                        return acc;
                    }
                );
            },
            [&]() -> double {
                return time_segments(
                    segs, segs * n, [&]() { etl.clear(); },
                    [&]() -> std::uint64_t {
                        std::uint64_t acc = 0;
                        for (std::size_t i = 0; i < n; ++i) {
                            etl.push_back(values.items[i]);
                        }
                        bench_consume(etl_store.bytes, sizeof(T) * n);
                        return acc;
                    }
                );
            }
        );
    }
}

} // namespace

void run_vector(const Options& opt, Writer& w)
{
    if (!opt.want("vector")) {
        return;
    }
#if defined(MEMKIT_BENCH_QUICK)
    run_vector_case<std::uint32_t, 16, true>(opt, w);
    run_vector_case<std::uint32_t, 31, true>(opt, w);
    run_vector_case<NonTrivial, 16, true>(opt, w);
    run_vector_case<NonTrivial, 31, true>(opt, w);
    run_vector_ext<std::uint32_t>(opt, w);
#else
#define VCASE(T, N) run_vector_case<T, N, true>(opt, w);
#define VTYPE(T)                                                                                   \
    VCASE(T, 8)                                                                                    \
    VCASE(T, 16)                                                                                   \
    VCASE(T, 32)                                                                                   \
    VCASE(T, 64)                                                                                   \
    VCASE(T, 128)                                                                                  \
    VCASE(T, 256)                                                                                  \
    VCASE(T, 512)                                                                                  \
    VCASE(T, 1024)                                                                                 \
    VCASE(T, 15)                                                                                   \
    VCASE(T, 31)                                                                                   \
    VCASE(T, 63)                                                                                   \
    VCASE(T, 100)
    VTYPE(std::uint8_t)
    VTYPE(std::uint32_t)
    VTYPE(std::uint64_t)
    VTYPE(Pod16)
    VTYPE(Pod32)
    VTYPE(Pod64)
    VTYPE(NonTrivial)
#undef VCASE
#define VCASE(T, N) run_vector_case<T, N, false>(opt, w);
    VTYPE(std::uint32_t)
    VTYPE(Pod32)
#undef VCASE
#undef VTYPE
    run_vector_ext<std::uint32_t>(opt, w);
    run_vector_ext<Pod32>(opt, w);
    run_vector_ext<Pod64>(opt, w);
#endif
}
