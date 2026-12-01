#include "etl_profile.hpp"

#include <etl/unordered_map.h>

#include "harness.hpp"

#include "memkit/containers/hashmap.hpp"

#include <cstdio>
#include <cstdint>

namespace {

struct Step {
    std::uint8_t op;
    std::uint32_t key;
};

Step g_steps[8192];
int g_nsteps = 0;
int g_nt_get_extra = -1;
int g_nt_update_extra = -1;

template<class V, class Hash, std::size_t N>
struct SlotStore {
    using Map = memkit::HashMap<std::uint32_t, V, Hash, BenchEq>;
    using Slot = typename Map::open_slot;
    static constexpr std::uint64_t kPre = 0xA5A5A5A5A5A5A5A5ull;
    static constexpr std::uint64_t kPost = 0x5A5A5A5A5A5A5A5Aull;
    std::uint64_t pre = kPre;
    alignas(Slot) std::byte bytes[sizeof(Slot) * N];
    std::uint64_t post = kPost;

    Slot* data() { return reinterpret_cast<Slot*>(bytes); }
    bool intact() const { return pre == kPre && post == kPost; }
    static constexpr std::size_t storage_bytes = sizeof(Slot) * N;
    static constexpr std::size_t slot_bytes = sizeof(Slot);
};

template<class T, std::size_t N, class Hash>
std::uint64_t mix_map_mk(memkit::HashMap<std::uint32_t, T, Hash, BenchEq>& mk)
{
    std::uint64_t acc = 0;
    const auto st = mk.foreach([&](const std::uint32_t& key, const T& value) {
        acc ^= (static_cast<std::uint64_t>(key) << 32) ^ fingerprint(value);
        return memkit::status::ok;
    });
    if (!memkit::ok(st)) {
        acc ^= 0xBAD;
    }
    acc ^= static_cast<std::uint64_t>(mk.size()) << 48;
    return acc;
}

template<class Etl>
std::uint64_t mix_map_etl(Etl& etl)
{
    std::uint64_t acc = 0;
    for (auto it = etl.begin(); it != etl.end(); ++it) {
        acc ^= (static_cast<std::uint64_t>(it->first) << 32) ^ fingerprint(it->second);
    }
    acc ^= static_cast<std::uint64_t>(etl.size()) << 48;
    return acc;
}

template<class T, std::size_t N, class Hash>
const char* check_hash(std::size_t slots, bool* miss_broken)
{
    using Mk = memkit::HashMap<std::uint32_t, T, Hash, BenchEq>;
    using Etl = etl::unordered_map<std::uint32_t, T, N, N, Hash, BenchEq>;
    SlotStore<T, Hash, N> store;
    Mk mk;
    if (!memkit::ok(mk.init(store.data(), slots))) {
        return "hashmap init";
    }
    Etl etl;
    Prepared<T, N> values;
    for (std::size_t i = 0; i < N; ++i) {
        const auto key = static_cast<std::uint32_t>(i);
        if (!memkit::ok(mk.put(key, values.items[i]))) {
            return "hashmap put";
        }
        etl.insert(typename Etl::value_type(key, values.items[i]));
    }
    if (mk.size() != N || etl.size() != N) {
        return "hashmap size";
    }
    if (mk.bucket_count() != slots) {
        return "hashmap bucket count";
    }
    if (mk.put(static_cast<std::uint32_t>(N), values.items[0]) != memkit::status::full) {
        return "hashmap accepted a new key when full";
    }
    if (etl.size() != N) {
        return "etl size changed";
    }
    if (mix_map_mk<T, N, Hash>(mk) != mix_map_etl(etl)) {
        return "hashmap iteration mismatch";
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
        for (std::size_t i = 0; i < N; ++i) {
            const auto key = static_cast<std::uint32_t>(i);
            T out{};
            if (!memkit::ok(mk.get(key, out)) || !same(out, values.items[i])) {
                return "hashmap get";
            }
            const auto it = etl.find(key);
            if (it == etl.end() || !same(it->second, out)) {
                return "etl find";
            }
        }
        const T repl = make_value<T>(99);
        if (!memkit::ok(mk.put(0u, repl))) {
            return "hashmap update";
        }
        T out{};
        if (!memkit::ok(mk.get(0u, out)) || !same(out, repl)) {
            return "hashmap update readback";
        }
        auto it = etl.find(0u);
        if (it == etl.end()) {
            return "etl missing key 0";
        }
        it->second = repl;
        if (!same(it->second, repl)) {
            return "etl update";
        }
        (void)mk.put(0u, values.items[0]);
        it->second = values.items[0];
    } else {
        for (std::size_t i = 0; i < N; ++i) {
            const auto key = static_cast<std::uint32_t>(i);
            if (!mk.contains(key) || etl.find(key) == etl.end()) {
                return "hashmap contains";
            }
        }
    }
    if (etl.find(0xFFFFFFFEu) != etl.end()) {
        return "etl false hit";
    }
    if (mk.contains(0xFFFFFFFEu)) {
        if (miss_broken != nullptr) {
            *miss_broken = true;
        }
    }
    std::size_t erased = 0;
    for (std::size_t i = 0; i < N; i += 2) {
        const auto key = static_cast<std::uint32_t>(i);
        if (mk.remove(key) != memkit::status::ok || etl.erase(key) != 1u) {
            return "erase";
        }
        ++erased;
    }
    if (mk.size() != N - erased || etl.size() != N - erased) {
        return "size after erase";
    }
    if (mk.contains(0u)) {
        if (miss_broken != nullptr) {
            *miss_broken = true;
        }
    }
    if (mix_map_mk<T, N, Hash>(mk) != mix_map_etl(etl)) {
        return "mismatch after erase";
    }
    if (!store.intact()) {
        return "hashmap canary";
    }
    mk.clear();
    etl.clear();
    if (!mk.empty() || !etl.empty() || !store.intact()) {
        return "hashmap clear";
    }
    if (mk.remove(0u) != memkit::status::not_found || etl.erase(0u) != 0u) {
        return "erase missing on empty";
    }
    return nullptr;
}

void build_script(std::size_t n, bool trivial)
{
    bool live[1024] = {};
    for (std::size_t i = 0; i < n && i < 1024; ++i) {
        live[i] = true;
    }
    std::uint32_t rng = 0xC0FFEEu;
    auto next = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };
    std::size_t target = n + std::max<std::size_t>(n * 2u, 256u);
    if (target > 8192) {
        target = 8192;
    }
    g_nsteps = 0;
    for (std::size_t s = 0; s < target; ++s) {
        auto key = next() % static_cast<std::uint32_t>(n);
        std::uint32_t op = next() % 4u;
        if (op == 0u && live[key]) {
            op = 1u;
        }
        if (op == 2u && !live[key]) {
            op = 1u;
        }
        if (op == 3u && (!live[key] || !trivial)) {
            op = 1u;
        }
        if (op == 1u && !live[key]) {
            bool found = false;
            for (std::size_t k = 0; k < n; ++k) {
                if (live[k]) {
                    key = static_cast<std::uint32_t>(k);
                    found = true;
                    break;
                }
            }
            if (!found) {
                op = 0u;
            }
        }
        if (op == 0u) {
            live[key] = true;
        } else if (op == 2u) {
            live[key] = false;
        }
        g_steps[g_nsteps++] = Step{static_cast<std::uint8_t>(op), key};
    }
}

template<class T, std::size_t N, class Hash>
std::uint64_t replay_mk(
    memkit::HashMap<std::uint32_t, T, Hash, BenchEq>& mk,
    const Prepared<T, N>& values,
    void* bytes,
    std::size_t nbytes
)
{
    std::uint64_t acc = 0;
    for (int i = 0; i < g_nsteps; ++i) {
        const auto key = g_steps[i].key;
        switch (g_steps[i].op) {
        case 0:
            acc += st_bit(mk.put(key, values.items[key]));
            break;
        case 1:
            acc ^= mk.contains(key) ? (fingerprint(values.items[key]) ^ key) : key;
            break;
        case 2:
            acc += st_bit(mk.remove(key));
            break;
        default:
            acc += st_bit(mk.put(key, values.items[(key + 1u) % N]));
            break;
        }
    }
    bench_consume(bytes, nbytes);
    return acc;
}

template<class T, std::size_t N, class Etl>
std::uint64_t replay_etl(Etl& etl, const Prepared<T, N>& values)
{
    std::uint64_t acc = 0;
    for (int i = 0; i < g_nsteps; ++i) {
        const auto key = g_steps[i].key;
        switch (g_steps[i].op) {
        case 0:
            etl.insert(typename Etl::value_type(key, values.items[key]));
            acc += key;
            break;
        case 1: {
            const auto it = etl.find(key);
            acc ^= it == etl.end() ? key : (fingerprint(it->second) ^ key);
            break;
        }
        case 2:
            acc += etl.erase(key);
            break;
        default: {
            auto it = etl.find(key);
            if (it != etl.end()) {
                it->second = values.items[(key + 1u) % N];
                acc += fingerprint(it->second);
            }
            break;
        }
        }
    }
    bench_consume(&etl, sizeof etl);
    return acc;
}

template<class T, std::size_t N, class Hash>
void fill_both(
    memkit::HashMap<std::uint32_t, T, Hash, BenchEq>& mk,
    etl::unordered_map<std::uint32_t, T, N, N, Hash, BenchEq>& etl,
    const Prepared<T, N>& values
)
{
    mk.clear();
    etl.clear();
    for (std::size_t i = 0; i < N; ++i) {
        const auto key = static_cast<std::uint32_t>(i);
        (void)mk.put(key, values.items[i]);
        etl.insert(typename etl::unordered_map<std::uint32_t, T, N, N, Hash, BenchEq>::value_type(
            key, values.items[i]
        ));
    }
}

template<class T, std::size_t N, bool Hide, class Hash>
void run_hash_case(const Options& opt, Writer& w, const char* scenario)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N)) {
        return;
    }
    using Mk = memkit::HashMap<std::uint32_t, T, Hash, BenchEq>;
    using Etl = etl::unordered_map<std::uint32_t, T, N, N, Hash, BenchEq>;
    const std::size_t slots = cap_of<Hide>(N);
    Row base;
    base.container = "hashmap";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.load_pct = 100;
    base.cap_mode = Hide ? "runtime" : "constant";
    base.scenario = scenario;
    base.layout = "embedded";
    base.mk_object = sizeof(Mk);
    base.mk_storage = SlotStore<T, Hash, N>::storage_bytes;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(Etl);
    base.etl_ram = sizeof(Etl);
    base.etl_storage = 0;
    base.mk_buckets = N;
    base.mk_slots = N;
    base.etl_buckets = N;
    base.etl_max = N;
    base.notes = "MemKit is open addressing over caller slots. ETL is chaining with an embedded node pool. etl_ram is sizeof(unordered_map) and already includes that pool; etl_storage is 0 so it is not added again.";

    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }
    std::fprintf(stderr, "hashmap %s cap %zu %s hash %s\n", type_name<T>(), N, base.cap_mode,
                 std::is_same_v<Hash, CollideHash> ? "collide" : "mix");
    reset_life();
    const char* err = nullptr;
    bool miss_broken = false;
    {
        err = check_hash<T, N, Hash>(slots, &miss_broken);
    }
    if (err == nullptr && !std::is_trivially_copyable_v<T> && life_balance() != 0) {
        err = "lifetime imbalance";
    }
    const char* ops[] = {"insert", "lookup_hit", "lookup_miss", "lookup_copy", "update", "erase",
                         "iterate", "mixed", "erase_missing"};
    if (err != nullptr) {
        std::fprintf(stderr, "  FAIL %s\n", err);
        for (const char* op : ops) {
            emit_fail(w, base, op, err);
        }
        return;
    }
    const bool assign_bug = !std::is_trivially_copyable_v<T> && (g_nt_get_extra > 0 || g_nt_update_extra > 1);
    const char* miss_note =
        "MemKit contains() is wrong once no empty slot remains. open_probe returns occupied after a full scan; so a missing key looks present at 100 percent load and after deletes. ETL find() is correct. lookup_miss is not timed.";
    if (miss_broken) {
        std::fprintf(stderr, "  FAIL %s\n", miss_note);
        emit_fail(w, base, "lookup_miss", miss_note);
    }
    if (!opt.perf) {
        for (const char* op : ops) {
            if (assign_bug && (std::strcmp(op, "lookup_copy") == 0 || std::strcmp(op, "update") == 0)) {
                emit_fail(w, base, op, "NonTrivial get/update placement-news over a live object; see get_lifetime");
                continue;
            }
            if (miss_broken && std::strcmp(op, "lookup_miss") == 0) {
                continue;
            }
            Row row = base;
            row.operation = op;
            row.notes = "check only";
            w.emit(row);
        }
        return;
    }

    SlotStore<T, Hash, N> store;
    Mk mk;
    Etl etl;
    Prepared<T, N> values;
    if (!memkit::ok(mk.init(store.data(), slots))) {
        emit_fail(w, base, "insert", "init failed");
        return;
    }
    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;
    const bool trivial = std::is_trivially_copyable_v<T>;

    measure_op(
        w, base, "insert",
        "Per new key. Host batches are clear() plus N inserts under one clock pair. Trivial clear is O(1). Non-trivial clear destroys N elements and is included. Identical keys and the same hash and equality. MemKit open-addresses; ETL chains. 100 percent load at the end of the batch.",
        "element", "segment", segs * N, segs, reps,
        [&]() {
            return time_segments(
                segs, segs * N, [&]() { mk.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.put(static_cast<std::uint32_t>(i), values.items[i]));
                    }
                    bench_consume(store.bytes, SlotStore<T, Hash, N>::storage_bytes);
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
                        etl.insert(typename Etl::value_type(static_cast<std::uint32_t>(i), values.items[i]));
                    }
                    bench_consume(&etl, sizeof etl);
                    return acc;
                }
            );
        }
    );

    fill_both<T, N, Hash>(mk, etl, values);
    const std::uint64_t scans = batch_repeats(N);
    measure_op(
        w, base, "lookup_hit",
        "Presence test of every inserted key. MemKit contains(); ETL find(). This is the comparable lookup. Materialized copies are lookup_copy.",
        "element", "loop", scans * N, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += mk.contains(static_cast<std::uint32_t>(i)) ? 1u : 0u;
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
                    acc += etl.find(static_cast<std::uint32_t>(i)) != etl.end() ? 1u : 0u;
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );

    if (!miss_broken) {
    measure_op(
        w, base, "lookup_miss",
        "Key 0xFFFFFFFE is not in the map.",
        "element", "loop", scans, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                acc += mk.contains(0xFFFFFFFEu) ? 1u : 0u;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                acc += etl.find(0xFFFFFFFEu) != etl.end() ? 1u : 0u;
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans);
        }
    );
    }

    if (assign_bug) {
        emit_fail(
            w, base, "lookup_copy",
            "NonTrivial get() placement-news into a live object. Not timed. See get_lifetime."
        );
        emit_fail(
            w, base, "update",
            "NonTrivial update placement-news over the live mapped value. Not timed. See update_lifetime."
        );
    } else if (trivial) {
        measure_op(
            w, base, "lookup_copy",
            "Materialized copy of a present value. MemKit get() into a live object (memcpy for trivial types). ETL find() plus copy of second.",
            "element", "loop", scans * N, 1, reps,
            [&]() {
                std::uint64_t acc = 0;
                T out{};
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < scans; ++r) {
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.get(static_cast<std::uint32_t>(i), out));
                        acc += fingerprint(out);
                    }
                }
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(scans * N);
            },
            [&]() {
                std::uint64_t acc = 0;
                T out{};
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < scans; ++r) {
                    for (std::size_t i = 0; i < N; ++i) {
                        const auto it = etl.find(static_cast<std::uint32_t>(i));
                        if (it != etl.end()) {
                            out = it->second;
                            acc += fingerprint(out);
                        }
                    }
                }
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(scans * N);
            }
        );
        const T repl = make_value<T>(77);
        measure_op(
            w, base, "update",
            "Overwrite the mapped value of an existing key. Host time subtracts a refill that leaves the map full. MemKit put(); ETL assigns through find().",
            "element", "delta", segs * N, 2, reps,
            [&]() {
                return time_delta(
                    segs, segs * N,
                    [&]() {
                        mk.clear();
                        for (std::size_t i = 0; i < N; ++i) {
                            (void)mk.put(static_cast<std::uint32_t>(i), values.items[i]);
                        }
                    },
                    [&]() -> std::uint64_t {
                        std::uint64_t acc = 0;
                        for (std::size_t i = 0; i < N; ++i) {
                            acc += st_bit(mk.put(static_cast<std::uint32_t>(i), repl));
                        }
                        bench_consume(store.bytes, SlotStore<T, Hash, N>::storage_bytes);
                        return acc;
                    },
                    [&]() -> std::uint64_t { return 0; }
                );
            },
            [&]() {
                return time_delta(
                    segs, segs * N,
                    [&]() {
                        etl.clear();
                        for (std::size_t i = 0; i < N; ++i) {
                            etl.insert(typename Etl::value_type(static_cast<std::uint32_t>(i), values.items[i]));
                        }
                    },
                    [&]() -> std::uint64_t {
                        std::uint64_t acc = 0;
                        for (std::size_t i = 0; i < N; ++i) {
                            auto it = etl.find(static_cast<std::uint32_t>(i));
                            if (it != etl.end()) {
                                it->second = repl;
                                acc += 1;
                            }
                        }
                        bench_consume(&etl, sizeof etl);
                        return acc;
                    },
                    [&]() -> std::uint64_t { return 0; }
                );
            }
        );
    }

    measure_op(
        w, base, "erase",
        "Per removed key. Host time is (refill+erase) minus (refill+clear), so destructors common to both cancel.",
        "element", "delta", segs * N, 2, reps,
        [&]() {
            return time_delta(
                segs, segs * N,
                [&]() {
                    mk.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        (void)mk.put(static_cast<std::uint32_t>(i), values.items[i]);
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.remove(static_cast<std::uint32_t>(i)));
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
            return time_delta(
                segs, segs * N,
                [&]() {
                    etl.clear();
                    for (std::size_t i = 0; i < N; ++i) {
                        etl.insert(typename Etl::value_type(static_cast<std::uint32_t>(i), values.items[i]));
                    }
                },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += etl.erase(static_cast<std::uint32_t>(i));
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

    fill_both<T, N, Hash>(mk, etl, values);
    measure_op(
        w, base, "iterate",
        "Per visited element. Checksums are order-independent because open addressing and chaining visit in different orders.",
        "element", "loop", scans * N, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                acc ^= mix_map_mk<T, N, Hash>(mk);
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        },
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                acc ^= mix_map_etl(etl);
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );

    if (std::is_same_v<Hash, BenchHash> && N <= 1024) {
        const std::size_t nlive = N > 1 ? N - 1 : N;
        build_script(nlive, trivial);
        auto fill_live = [&]() {
            mk.clear();
            etl.clear();
            for (std::size_t i = 0; i < nlive; ++i) {
                const auto key = static_cast<std::uint32_t>(i);
                (void)mk.put(key, values.items[i]);
                etl.insert(typename Etl::value_type(key, values.items[i]));
            }
        };
        {
            fill_live();
            (void)replay_mk<T, N, Hash>(mk, values, store.bytes, SlotStore<T, Hash, N>::storage_bytes);
            const auto mk_mix = mix_map_mk<T, N, Hash>(mk);
            const auto mk_sz = mk.size();
            fill_live();
            (void)replay_etl<T, N>(etl, values);
                if (mk_mix != mix_map_etl(etl) || mk_sz != etl.size()) {
                    std::fprintf(stderr, "  mixed diverge mk_size=%zu etl_size=%zu\n", mk_sz, etl.size());
                    emit_fail(w, base, "mixed", "mixed script contents diverged");
            } else {
                const std::uint64_t rounds = batch_repeats(static_cast<std::size_t>(g_nsteps));
                measure_op(
                    w, base, "mixed",
                    "Scripted insert/lookup/erase/update over keys 0..N-2 so one MemKit slot stays empty and the probe can stop. NonTrivial update is rewritten to lookup. Refill of the live keys is inside the timed batch and is amortized across the script.",
                    "element", "segment", rounds * static_cast<std::uint64_t>(g_nsteps), rounds, reps,
                    [&]() {
                        return time_segments(
                            rounds, rounds * static_cast<std::uint64_t>(g_nsteps),
                            [&]() { fill_live(); },
                            [&]() -> std::uint64_t {
                                return replay_mk<T, N, Hash>(
                                    mk, values, store.bytes, SlotStore<T, Hash, N>::storage_bytes
                                );
                            }
                        );
                    },
                    [&]() {
                        return time_segments(
                            rounds, rounds * static_cast<std::uint64_t>(g_nsteps),
                            [&]() { fill_live(); },
                            [&]() -> std::uint64_t { return replay_etl<T, N>(etl, values); }
                        );
                    }
                );
            }
        }
    }

    Row miss = base;
    miss.scenario = "failure";
    mk.clear();
    etl.clear();
    measure_op(
        w, miss, "erase_missing",
        "Erase of a key that is not present. Both libraries return a not-found result without logging an error.",
        "call", "loop", 2000, 1, reps,
        [&]() {
            constexpr std::uint64_t n = 2000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += st_bit(mk.remove(0xFFFFFFFEu));
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        },
        [&]() {
            constexpr std::uint64_t n = 2000;
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += etl.erase(0xFFFFFFFEu);
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(n);
        }
    );

    Row full = base;
    full.scenario = "etl_behavior";
    full.correctness = "not_comparable";
    full.operation = "insert_full";
    full.notes =
        "Not timed. etl::unordered_map::insert uses ETL_ASSERT and then falls through when the map is full, so the failure path is not safe to call. MemKit put() returns status::full.";
    w.emit(full);
}

template<class T, std::size_t N, int Load>
void run_hash_load(const Options& opt, Writer& w)
{
    if (!opt.type_ok(type_name<T>()) || !opt.cap_ok(N) || !focus_cap(N)) {
        return;
    }
    constexpr std::size_t B = buckets_for(N, Load);
    using Mk = memkit::HashMap<std::uint32_t, T, BenchHash, BenchEq>;
    using Etl = etl::unordered_map<std::uint32_t, T, N, B, BenchHash, BenchEq>;
    Row base;
    base.container = "hashmap";
    base.element = type_name<T>();
    base.elem_bytes = static_cast<int>(sizeof(T));
    base.elem_align = static_cast<int>(alignof(T));
    base.capacity = N;
    base.usable = N;
    base.load_pct = Load;
    base.cap_mode = "runtime";
    base.scenario = "load";
    base.layout = "embedded";
    base.mk_object = sizeof(Mk);
    base.mk_storage = SlotStore<T, BenchHash, B>::storage_bytes;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.etl_object = sizeof(Etl);
    base.etl_ram = sizeof(Etl);
    base.mk_buckets = B;
    base.mk_slots = B;
    base.etl_buckets = B;
    base.etl_max = N;
    base.notes =
        "Load study. MemKit is given B slots and can store B elements. ETL max size is N and max buckets is B. Excluded from the headline geomean.";
    if (!footprint_fits(base.mk_ram) || !footprint_fits(base.etl_ram)) {
        emit_skip(w, base, "footprint exceeds platform RAM budget");
        return;
    }
    std::fprintf(stderr, "hashmap load %s cap %zu load %d buckets %zu\n", type_name<T>(), N, Load, B);
    const std::size_t bslots = bench_hide(B);
    SlotStore<T, BenchHash, B> store;
    Mk mk;
    Etl etl;
    Prepared<T, N> values;
    if (!memkit::ok(mk.init(store.data(), bslots))) {
        emit_fail(w, base, "insert", "load init");
        return;
    }
    for (std::size_t i = 0; i < N; ++i) {
        const auto key = static_cast<std::uint32_t>(i);
        if (!memkit::ok(mk.put(key, values.items[i]))) {
            emit_fail(w, base, "insert", "load put");
            return;
        }
        etl.insert(typename Etl::value_type(key, values.items[i]));
    }
    if (mk.size() != N || etl.size() != N || mix_map_mk<T, N, BenchHash>(mk) != mix_map_etl(etl)) {
        emit_fail(w, base, "insert", "load mismatch");
        return;
    }
    const bool miss_ok = !mk.contains(0xFFFFFFFEu) && etl.find(0xFFFFFFFEu) == etl.end();
    if (!miss_ok) {
        emit_fail(w, base, "lookup_miss", "miss lookup failed at this load");
    }
    if (!opt.perf) {
        if (miss_ok) {
            Row row = base;
            row.operation = "lookup_miss";
            row.notes = "check only";
            w.emit(row);
        }
        return;
    }
    const std::uint64_t segs = batch_repeats(N);
    const int reps = opt.reps;
    mk.clear();
    etl.clear();
    measure_op(
        w, base, "insert", base.notes, "element", "segment", segs * N, segs, reps,
        [&]() {
            return time_segments(
                segs, segs * N, [&]() { mk.clear(); },
                [&]() -> std::uint64_t {
                    std::uint64_t acc = 0;
                    for (std::size_t i = 0; i < N; ++i) {
                        acc += st_bit(mk.put(static_cast<std::uint32_t>(i), values.items[i]));
                    }
                    bench_consume(store.bytes, SlotStore<T, BenchHash, B>::storage_bytes);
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
                        etl.insert(typename Etl::value_type(static_cast<std::uint32_t>(i), values.items[i]));
                    }
                    bench_consume(&etl, sizeof etl);
                    return acc;
                }
            );
        }
    );
    for (std::size_t i = 0; i < N; ++i) {
        (void)mk.put(static_cast<std::uint32_t>(i), values.items[i]);
        etl.insert(typename Etl::value_type(static_cast<std::uint32_t>(i), values.items[i]));
    }
    const std::uint64_t scans = batch_repeats(N);
    measure_op(
        w, base, "lookup_hit", base.notes, "element", "loop", scans * N, 1, reps,
        [&]() {
            std::uint64_t acc = 0;
            const auto a = now_ticks();
            for (std::uint64_t r = 0; r < scans; ++r) {
                for (std::size_t i = 0; i < N; ++i) {
                    acc += mk.contains(static_cast<std::uint32_t>(i)) ? 1u : 0u;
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
                    acc += etl.find(static_cast<std::uint32_t>(i)) != etl.end() ? 1u : 0u;
                }
            }
            const auto b = now_ticks();
            bench_consume_u64(acc);
            return ticks_to_ns(b - a) / static_cast<double>(scans * N);
        }
    );
    if (miss_ok) {
        measure_op(
            w, base, "lookup_miss", base.notes, "element", "loop", scans, 1, reps,
            [&]() {
                std::uint64_t acc = 0;
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < scans; ++r) {
                    acc += mk.contains(0xFFFFFFFEu) ? 1u : 0u;
                }
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(scans);
            },
            [&]() {
                std::uint64_t acc = 0;
                const auto a = now_ticks();
                for (std::uint64_t r = 0; r < scans; ++r) {
                    acc += etl.find(0xFFFFFFFEu) != etl.end() ? 1u : 0u;
                }
                const auto b = now_ticks();
                bench_consume_u64(acc);
                return ticks_to_ns(b - a) / static_cast<double>(scans);
            }
        );
    }
}

void probe_nontrivial_lifetime(Writer& w)
{
    using Mk = memkit::HashMap<std::uint32_t, NonTrivial, BenchHash, BenchEq>;
    Row base;
    base.container = "hashmap";
    base.element = "NonTrivial";
    base.elem_bytes = static_cast<int>(sizeof(NonTrivial));
    base.elem_align = static_cast<int>(alignof(NonTrivial));
    base.capacity = 4;
    base.usable = 4;
    base.scenario = "primary";
    base.cap_mode = "runtime";
    base.layout = "embedded";
    base.mk_object = sizeof(Mk);
    base.mk_storage = SlotStore<NonTrivial, BenchHash, 4>::storage_bytes;
    base.mk_ram = base.mk_object + base.mk_storage;
    base.mk_slots = 4;
    base.mk_buckets = 4;

    reset_life();
    {
        SlotStore<NonTrivial, BenchHash, 4> store;
        Mk mk;
        (void)mk.init(store.data(), 4);
        NonTrivial src(1);
        (void)mk.put(1u, src);
        NonTrivial dest(2);
        const int after_dest = NonTrivial::constructed;
        (void)mk.get(1u, dest);
        g_nt_get_extra = NonTrivial::constructed - after_dest;
    }
    {
        SlotStore<NonTrivial, BenchHash, 4> store;
        Mk mk;
        (void)mk.init(store.data(), 4);
        NonTrivial src(1);
        (void)mk.put(1u, src);
        NonTrivial repl(4);
        const int mark = NonTrivial::constructed;
        (void)mk.put(1u, repl);
        g_nt_update_extra = NonTrivial::constructed - mark;
    }
    static char note[320];
    std::snprintf(
        note, sizeof note,
        "get extra constructions=%d (0 is an assign into the live out). update constructions during put=%d (1 is the temporary only).",
        g_nt_get_extra, g_nt_update_extra
    );
    std::fprintf(stderr, "hashmap lifetime %s\n", note);
    if (g_nt_get_extra > 0) {
        emit_fail(w, base, "get_lifetime", note);
    } else {
        Row row = base;
        row.operation = "get_lifetime";
        row.notes = note;
        w.emit(row);
    }
    if (g_nt_update_extra > 1) {
        emit_fail(w, base, "update_lifetime", note);
    } else {
        Row row = base;
        row.operation = "update_lifetime";
        row.notes = note;
        w.emit(row);
    }
}

} // namespace

void run_hashmap(const Options& opt, Writer& w)
{
    if (!opt.want("hashmap")) {
        return;
    }
    probe_nontrivial_lifetime(w);
#if defined(MEMKIT_BENCH_QUICK)
    run_hash_case<std::uint32_t, 16, true, BenchHash>(opt, w, "primary");
    run_hash_case<std::uint32_t, 31, true, BenchHash>(opt, w, "primary");
    run_hash_case<NonTrivial, 16, true, BenchHash>(opt, w, "primary");
    run_hash_case<NonTrivial, 31, true, BenchHash>(opt, w, "primary");
#else
#define HCASE(T, N) run_hash_case<T, N, true, BenchHash>(opt, w, "primary");
#define HTYPE(T)                                                                                   \
    HCASE(T, 8) HCASE(T, 16) HCASE(T, 32) HCASE(T, 64) HCASE(T, 128) HCASE(T, 256) HCASE(T, 512)   \
        HCASE(T, 1024) HCASE(T, 15) HCASE(T, 31) HCASE(T, 63) HCASE(T, 100)
    HTYPE(std::uint8_t)
    HTYPE(std::uint32_t)
    HTYPE(std::uint64_t)
    HTYPE(Pod16)
    HTYPE(Pod32)
    HTYPE(Pod64)
    HTYPE(NonTrivial)
#undef HCASE
#define HCASE(T, N) run_hash_case<T, N, false, BenchHash>(opt, w, "constant_cap");
    HTYPE(std::uint32_t)
    HTYPE(Pod32)
#undef HCASE
#undef HTYPE
#define CCASE(T, N) run_hash_case<T, N, true, CollideHash>(opt, w, "collision");
#define CTYPE(T)                                                                                   \
    CCASE(T, 16) CCASE(T, 31) CCASE(T, 64) CCASE(T, 100) CCASE(T, 256) CCASE(T, 1024)
    CTYPE(std::uint32_t)
    CTYPE(Pod32)
#undef CCASE
#undef CTYPE
#define LCASE(T, N)                                                                                \
    run_hash_load<T, N, 25>(opt, w);                                                               \
    run_hash_load<T, N, 50>(opt, w);                                                               \
    run_hash_load<T, N, 75>(opt, w);                                                               \
    run_hash_load<T, N, 90>(opt, w);
#define LTYPE(T) LCASE(T, 16) LCASE(T, 31) LCASE(T, 64) LCASE(T, 100) LCASE(T, 256) LCASE(T, 1024)
    LTYPE(std::uint32_t)
    LTYPE(Pod32)
#undef LCASE
#undef LTYPE
#endif
}
