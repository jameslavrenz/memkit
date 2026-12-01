#include "etl_profile.hpp"

#include <etl/circular_buffer.h>

#include "harness.hpp"

#include "memkit/containers/ring.hpp"

#include <cstdio>
#include <cstring>
#include <utility>

namespace {

struct RingCheck {
    const char* core = nullptr;
    const char* bulk_empty = nullptr;
    const char* bulk_wrap = nullptr;
};

template<class T, std::size_t N, bool Hide>
RingCheck check_ring(std::size_t cap)
{
    RingCheck out;
    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Ring<T> mk;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        out.core = "ring init";
        return out;
    }
    etl::circular_buffer<T, N> etl;
    for (std::size_t i = 0; i < N; ++i) {
        if (!memkit::ok(mk.push_back(values.items[i]))) {
            out.core = "ring push";
            return out;
        }
        etl.push(values.items[i]);
    }
    if (mk.size() != N || etl.size() != N || !mk.full()) {
        out.core = "ring full size";
        return out;
    }
    mk.set_policy(memkit::ring_policy::overwrite_on_full);
    if (memkit::ok(mk.push_back(values.items[0])) || mk.size() != N) {
        out.core = "set_policy changed full behavior; expected reject";
        return out;
    }
    if (mk.data_at(0) == nullptr || !same(*mk.data_at(0), values.items[0])) {
        out.core = "ring front after rejected push";
        return out;
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (mk.data_at(i) == nullptr || !same(*mk.data_at(i), values.items[i]) ||
            !same(etl[i], values.items[i])) {
            out.core = "ring sequential mismatch";
            return out;
        }
    }
    if (!store.intact()) {
        out.core = "ring canary";
        return out;
    }

    // ETL overwrite model: keep the newest N values.
    {
        etl::circular_buffer<T, N> over;
        T model[N]{};
        std::size_t head = 0;
        std::size_t sz = 0;
        for (std::size_t step = 0; step < N + 5; ++step) {
            const T& value = values.items[step % N];
            over.push(value);
            if (sz == N) {
                head = (head + 1) % N;
                --sz;
            }
            model[(head + sz) % N] = value;
            ++sz;
        }
        if (over.size() != N) {
            out.core = "etl overwrite size";
            return out;
        }
        for (std::size_t i = 0; i < N; ++i) {
            if (!same(over[i], model[(head + i) % N])) {
                out.core = "etl overwrite order";
                return out;
            }
        }
    }

    for (std::size_t i = 0; i < N; ++i) {
        RawSlot<T> slot;
        if (!memkit::ok(mk.pop_front(reinterpret_cast<T*>(slot.bytes)))) {
            out.core = "ring pop";
            return out;
        }
        slot.mark();
        if (!same(*slot.ptr(), values.items[i])) {
            out.core = "ring pop order";
            return out;
        }
        etl.pop();
    }
    if (!mk.empty() || !etl.empty()) {
        out.core = "ring drain";
        return out;
    }

    // Continuous wrap of single elements.
    for (std::size_t step = 0; step < N * 3; ++step) {
        if (!memkit::ok(mk.push_back(values.items[step % N]))) {
            out.core = "ring wrap push";
            return out;
        }
        etl.push(values.items[step % N]);
        if (mk.size() == N) {
            RawSlot<T> slot;
            (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
            slot.mark();
            etl.pop();
        }
    }

    if constexpr (std::is_trivially_copyable_v<T>) {
        mk.clear();
        etl.clear();
        T* dst = nullptr;
        const std::size_t nwrite = mk.writable_contiguous(&dst);
        if (dst == nullptr || nwrite < N) {
            out.bulk_empty = "writable_contiguous on empty did not cover capacity";
        } else {
            for (std::size_t i = 0; i < N; ++i) {
                std::memcpy(dst + i, &values.items[i], sizeof(T));
            }
            mk.commit_write(N);
            if (mk.size() != N) {
                out.bulk_empty = "commit_write size";
            } else {
                for (std::size_t i = 0; i < N; ++i) {
                    if (mk.data_at(i) == nullptr || !same(*mk.data_at(i), values.items[i])) {
                        out.bulk_empty = "bulk contents";
                        break;
                    }
                }
            }
        }

        mk.clear();
        for (std::size_t i = 0; i < N; ++i) {
            (void)mk.push_back(values.items[i]);
        }
        const std::size_t half = N / 2;
        for (std::size_t i = 0; i < half; ++i) {
            RawSlot<T> slot;
            (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
            slot.mark();
        }
        T* wrapped = nullptr;
        const std::size_t got = mk.writable_contiguous(&wrapped);
        mk.clear();
        const std::size_t npush = N / 2;
        const std::size_t npop = N / 4;
        std::size_t got_mid = 0;
        if (npop > 0) {
            for (std::size_t i = 0; i < npush; ++i) {
                (void)mk.push_back(values.items[i]);
            }
            for (std::size_t i = 0; i < npop; ++i) {
                RawSlot<T> slot;
                (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                slot.mark();
            }
            T* mid = nullptr;
            got_mid = mk.writable_contiguous(&mid);
        }
        const std::size_t expect_mid = N - npush;
        if (got != half || (npop > 0 && got_mid != expect_mid)) {
            static char wrap_note[280];
            std::snprintf(
                wrap_note,
                sizeof wrap_note,
                "writable_contiguous length is wrong. After fill+pop half got %zu expected %zu (head<tail underflows). After partial fill got %zu expected %zu (head>=tail reports total free; not the contiguous run).",
                got,
                half,
                got_mid,
                expect_mid
            );
            out.bulk_wrap = wrap_note;
        }
    }
    mk.clear();
    if (!store.intact()) {
        out.core = "ring canary after ops";
    }
    return out;
}

template<class T, std::size_t N, bool Hide>
void run_ring_case(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N)) {
        return;
    }
    const std::size_t cap = cap_of<Hide>(N);
    Row base;
    base.container = "ring";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.cap_mode = Hide ? "runtime" : "constant";
    base.scenario = Hide ? "primary" : "constant_cap";
    base.layout = "embedded";
    base.mk_object = sizeof(memkit::Ring<T>);
    base.mk_storage = sizeof(T) * N;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(etl::circular_buffer<T, N>);
    base.etl_storage = sizeof(T) * (N + 1);
    base.etl_ram = base.etl_object;
    base.etl_max = N;

    emit_unsupported(
        w, base, "overwrite_when_full",
        "Not comparable. etl::circular_buffer overwrites the oldest element. MemKit Ring rejects when full; set_policy(overwrite_on_full) is a no-op and init() on caller storage forces ring_policy::none. ETL keeps one extra slot (usable N, storage N+1)."
    );

    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }
    std::fprintf(stderr, "ring %s cap %zu %s\n", type_name<T>(), N, base.cap_mode);
    const char* pop_note = nullptr;
    static char pop_note_buf[320];
    if constexpr (!std::is_trivially_copyable_v<T>) {
        reset_life();
        {
            ByteStore<T, N> store;
            memkit::Ring<T> mk;
            (void)mk.init(store.bytes, cap);
            for (std::size_t i = 0; i < N; ++i) {
                (void)mk.push_back(make_value<T>(static_cast<std::uint32_t>(i)));
            }
            for (std::size_t i = 0; i < N; ++i) {
                RawSlot<T> slot;
                (void)mk.pop_front(reinterpret_cast<T*>(slot.bytes));
                slot.mark();
            }
            mk.clear();
        }
        const int leak = life_balance();
        if (leak != 0) {
            std::snprintf(
                pop_note_buf,
                sizeof pop_note_buf,
                "Ring::pop_front copies into T* and does not destroy the source (public API leaves move_out false; Queue passes true). Abandoned objects after popping %zu: %d. Pop and fill/drain are not timed.",
                N,
                leak
            );
            pop_note = pop_note_buf;
            std::fprintf(stderr, "  FAIL %s\n", pop_note);
        }
    }
    reset_life();
    RingCheck chk;
    {
        chk = check_ring<T, N, Hide>(cap);
    }
    const char* ops[] = {"push", "pop", "sequential", "front", "back", "push_pop_pair",
                         "fill_then_drain", "clear_full"};
    if (chk.core != nullptr) {
        std::fprintf(stderr, "  FAIL %s\n", chk.core);
        for (const char* op : ops) {
            emit_fail(w, base, op, chk.core);
        }
        return;
    }
    if (pop_note != nullptr) {
        emit_fail(w, base, "pop", pop_note);
        emit_fail(w, base, "push_pop_pair", pop_note);
        emit_fail(w, base, "fill_then_drain", pop_note);
    }
    if (chk.bulk_wrap != nullptr) {
        emit_fail(w, base, "bulk_wrapped", chk.bulk_wrap);
    }
    if constexpr (!std::is_trivially_copyable_v<T>) {
        emit_unsupported(
            w, base, "bulk_push",
            "MemKit commit_write does not construct elements. Bulk byte writes are only compared for trivially copyable types."
        );
    } else if (chk.bulk_empty != nullptr) {
        emit_fail(w, base, "bulk_push", chk.bulk_empty);
    }

    if (!opt.perf) {
        for (const char* op : ops) {
            if (pop_note != nullptr &&
                (std::strcmp(op, "pop") == 0 || std::strcmp(op, "push_pop_pair") == 0 ||
                 std::strcmp(op, "fill_then_drain") == 0)) {
                continue;
            }
            Row row = base;
            row.operation = op;
            row.notes = "check only";
            w.emit(row);
        }
        return;
    }

    ByteStore<T, N> store;
    Prepared<T, N> values;
    memkit::Ring<T> mk;
    etl::circular_buffer<T, N> etl;
    if (!memkit::ok(mk.init(store.bytes, cap))) {
        emit_fail(w, base, "push", "init failed");
        return;
    }
    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;

    measure_op(
        w, base, "push",
        "Per inserted element while the ring is not full. Host batches are clear() plus N inserts under one clock pair. Trivial clear is O(1). Non-trivial clear destroys N elements and is included. ETL does not overwrite because the batch stops at capacity.",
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

    if (pop_note == nullptr) {
    measure_op(
        w, base, "pop",
        "Per removed element. Host time is (refill+pop) minus (refill+clear), so destructors common to both cancel. fill_then_drain still includes construction and destruction. MemKit pop_front(T*) move-constructs into raw storage. ETL move-assigns from front() then pop().",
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
                        held = std::move(etl.front());
                        etl.pop();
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
    }

    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.push_back(values.items[i]);
        etl.push(values.items[i]);
    }
    const char* seq_note =
        "Per element on a wrapped full ring. MemKit data_at uses modulo. ETL operator[] uses modulo by capacity+1.";
    if (pop_note == nullptr) {
        const std::size_t half = N / 2;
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
    } else {
        seq_note =
            "Per element on a full ring that has not wrapped. Wrapped index is not timed because Ring::pop_front does not destroy NonTrivial elements.";
    }
    const std::uint64_t scans = batch_repeats(N);
    measure_op(
        w, base, "sequential",
        seq_note,
        "element", "loop", scans * N, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += fingerprint(*mk.data_at(i));
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += fingerprint(etl[i]);
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );

    const std::uint64_t ends = batch_repeats(1);
    measure_op(
        w, base, "front",
        "Oldest element of a wrapped full ring. MemKit data_at(0); ETL front().",
        "element", "loop", ends, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < ends; ++i) {
                acc += fingerprint(*mk.data_at(0));
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(ends);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < ends; ++i) {
                acc += fingerprint(etl.front());
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(ends);
        }
    );
    measure_op(
        w, base, "back",
        "Newest element of a wrapped full ring. MemKit data_at(size-1); ETL back().",
        "element", "loop", ends, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const std::size_t last = mk.size() - 1;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < ends; ++i) {
                acc += fingerprint(*mk.data_at(last));
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(ends);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < ends; ++i) {
                acc += fingerprint(etl.back());
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(ends);
        }
    );

    mk.clear();
    etl.clear();
    const std::uint64_t pairs = segs * N;
    if (pop_note == nullptr) {
    measure_op(
        w, base, "push_pop_pair",
        "Sustained push/pop. Untimed prelude of 3N pairs leaves the cursors away from zero so the timed region wraps.",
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
            RawSlot<T> slot;
            const auto a = now_ticks();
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
            const auto b = now_ticks();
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
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    etl.push(values.items[i]);
                    held = std::move(etl.front());
                    etl.pop();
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
        "Fill to capacity without hitting overwrite, then drain.",
        "element", "loop", pairs * 2, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < segs; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += st_bit(mk.push_back(values.items[i]));
                }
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
                    held = std::move(etl.front());
                    etl.pop();
                    acc += fingerprint(held);
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(pairs * 2);
        }
    );
    }

    measure_op(
        w, base, "clear_full",
        "One clear of a full ring. The refill runs before the clock. A clear shorter than the host tick is loop-limited.",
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

    if constexpr (std::is_trivially_copyable_v<T>) {
        if (chk.bulk_empty == nullptr) {
            measure_op(
                w, base, "bulk_push",
                "Per element of a full-capacity bulk transfer from a prepared array. MemKit memcpy into writable_contiguous plus commit_write. ETL push(first, last) constructs element by element. Both stop at capacity, so ETL does not overwrite.",
                "element", "segment", segs * N, segs, reps,
                [&]() {
                    return time_segments(
                        segs, segs * N, [&]() { mk.clear(); },
                        [&]() -> std::uint64_t {
                            T* dst = nullptr;
                            const std::size_t nwrite = mk.writable_contiguous(&dst);
                            const std::size_t n = nwrite < N ? nwrite : N;
                            for (std::size_t i = 0; i < n; ++i) {
                                std::memcpy(dst + i, &values.items[i], sizeof(T));
                            }
                            mk.commit_write(n);
                            bench_consume(store.bytes, sizeof store.bytes);
                            return n;
                        }
                    );
                },
                [&]() {
                    return time_segments(
                        segs, segs * N, [&]() { etl.clear(); },
                        [&]() -> std::uint64_t {
                            etl.push(values.items, values.items + N);
                            bench_consume(&etl, sizeof etl);
                            return etl.size();
                        }
                    );
                }
            );
        }
    }

    Row behavior = base;
    behavior.scenario = "etl_behavior";
    behavior.correctness = "not_comparable";
    measure_op(
        w, behavior, "push_when_full",
        "NOT A SPEEDUP COMPARISON. MemKit returns full and keeps the old elements. ETL overwrites the oldest element. Times are reported only to show the two behaviors.",
        "call", "loop", 2000, 1, reps,
        [&]() {
            mk.clear();
            for (std::size_t i = 0; i < N; ++i) {
                (void)mk.push_back(values.items[i]);
            }
            constexpr std::uint64_t n = 2000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.push_back(values.items[i % N]));
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() {
            etl.clear();
            for (std::size_t i = 0; i < N; ++i) {
                etl.push(values.items[i]);
            }
            constexpr std::uint64_t n = 2000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                etl.push(values.items[i % N]);
                acc += fingerprint(etl.front());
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
                mk.clear();
                etl.clear();
                for (std::size_t i = 0; i < nlive; ++i) {
                    (void)mk.push_back(values.items[i]);
                    etl.push(values.items[i]);
                }
                Row occ = base;
                occ.scenario = "occupancy";
                occ.occupancy = occ_label(pct);
                const std::uint64_t nops = segs * 32;
                measure_op(
                    w, occ, "push_pop_pair",
                    "Pairs at a stable occupancy below capacity, so neither reject nor overwrite is hit.",
                    "pair", "loop", nops, 1, reps,
                    [&]() {
                        std::uint64_t acc = 0;
                        RawSlot<T> slot;
                        const auto a = now_ticks();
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
                            held = std::move(etl.front());
                            etl.pop();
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

template<class T>
void run_ring_ext(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>())) {
        return;
    }
    for (std::size_t n : kCaps) {
        if (!opt.cap_ok(n) || n > 1024) {
            continue;
        }
        Row base;
        base.container = "ring";
        base.operation = "push_pop_pair";
        base.element = type_name<T>();
        base.elem_bytes = static_cast<int>(sizeof(T));
        base.elem_align = static_cast<int>(alignof(T));
        base.capacity = n;
        base.usable = n;
        base.cap_mode = "runtime";
        base.scenario = "external";
        base.layout = "external";
        base.mk_object = sizeof(memkit::Ring<T>);
        base.mk_storage = sizeof(T) * n;
        base.mk_ram = base.mk_object + base.mk_storage;
        base.etl_object = sizeof(etl::circular_buffer_ext<T>);
        base.etl_storage = sizeof(T) * (n + 1);
        base.etl_ram = base.etl_object + base.etl_storage;
        base.notes =
            "Secondary comparison. etl::circular_buffer_ext is sized to usable n and therefore owns n+1 slots. Excluded from the headline geomean.";
        if (!opt.perf) {
            w.emit(base);
            continue;
        }
        const std::size_t cap = bench_hide(n);
        ByteStore<T, 1025> mk_store;
        ByteStore<T, 1025> etl_store;
        Prepared<T, 1024> values;
        memkit::Ring<T> mk;
        if (!memkit::ok(mk.init(mk_store.bytes, cap))) {
            emit_fail(w, base, "push_pop_pair", "ext init");
            continue;
        }
        etl::circular_buffer_ext<T> etl(etl_store.bytes, cap);
        const std::uint64_t segs = batch_repeats(n);
        const std::uint64_t pairs = segs * n;
        measure_op(
            w, base, "push_pop_pair", base.notes, "pair", "loop", pairs, 1, opt.reps,
            [&]() {
                std::uint64_t acc = 0;
                RawSlot<T> slot;
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < segs; ++r) {
                    for (std::size_t i = 0; i < n; ++i) {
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
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(pairs);
            },
            [&]() {
                std::uint64_t acc = 0;
                T held{};
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < segs; ++r) {
                    for (std::size_t i = 0; i < n; ++i) {
                        etl.push(values.items[i]);
                        held = std::move(etl.front());
                        etl.pop();
                        acc += fingerprint(held);
                    }
                }
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(pairs);
            }
        );
    }
}

} // namespace

void run_ring(const Options& opt, Writer& w)
{
    if (!opt.want("ring")) {
        return;
    }
#if defined(MEMKIT_BENCH_QUICK)
    run_ring_case<std::uint32_t, 16, true>(opt, w);
    run_ring_case<std::uint32_t, 31, true>(opt, w);
    run_ring_case<NonTrivial, 16, true>(opt, w);
    run_ring_case<NonTrivial, 31, true>(opt, w);
    run_ring_ext<std::uint32_t>(opt, w);
#else
#define RCASE(T, N) run_ring_case<T, N, true>(opt, w);
#define RTYPE(T)                                                                                   \
    RCASE(T, 8) RCASE(T, 16) RCASE(T, 32) RCASE(T, 64) RCASE(T, 128) RCASE(T, 256) RCASE(T, 512)   \
        RCASE(T, 1024) RCASE(T, 15) RCASE(T, 31) RCASE(T, 63) RCASE(T, 100)
    RTYPE(std::uint8_t)
    RTYPE(std::uint32_t)
    RTYPE(std::uint64_t)
    RTYPE(Pod16)
    RTYPE(Pod32)
    RTYPE(Pod64)
    RTYPE(NonTrivial)
#undef RCASE
#define RCASE(T, N) run_ring_case<T, N, false>(opt, w);
    RTYPE(std::uint32_t)
    RTYPE(Pod32)
#undef RCASE
#undef RTYPE
    run_ring_ext<std::uint32_t>(opt, w);
    run_ring_ext<Pod32>(opt, w);
#endif
}
