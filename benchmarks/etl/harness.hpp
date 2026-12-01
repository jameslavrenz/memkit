#pragma once

#include "platform.hpp"
#include "types.hpp"

#include "memkit/status.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

#ifndef MEMKIT_BENCH_OPT
#define MEMKIT_BENCH_OPT "unspecified"
#endif
#ifndef MEMKIT_BENCH_LTO
#define MEMKIT_BENCH_LTO 0
#endif
#ifndef MEMKIT_BENCH_COMPILER
#define MEMKIT_BENCH_COMPILER "unknown"
#endif

extern uint64_t g_clock_overhead_ticks;

struct Series {
    double v[64]{};
    int n = 0;
    void add(double x)
    {
        if (n < 64) {
            v[n++] = x;
        }
    }
};

struct Stats {
    int n = 0;
    double min = 0;
    double p25 = 0;
    double p50 = 0;
    double p75 = 0;
    double p95 = 0;
    double p99 = 0;
    double max = 0;
    double mean = 0;
    double stdev = 0;
};

inline double percentile_sorted(const double* s, int n, double p)
{
    int rank = static_cast<int>(std::ceil(p / 100.0 * static_cast<double>(n)));
    if (rank < 1) {
        rank = 1;
    }
    if (rank > n) {
        rank = n;
    }
    return s[rank - 1];
}

inline Stats summarize(Series s)
{
    Stats st{};
    if (s.n <= 0) {
        return st;
    }
    std::sort(s.v, s.v + s.n);
    st.n = s.n;
    st.min = s.v[0];
    st.max = s.v[s.n - 1];
    st.p25 = percentile_sorted(s.v, s.n, 25);
    st.p50 = percentile_sorted(s.v, s.n, 50);
    st.p75 = percentile_sorted(s.v, s.n, 75);
    st.p95 = percentile_sorted(s.v, s.n, 95);
    st.p99 = percentile_sorted(s.v, s.n, 99);
    double sum = 0;
    for (int i = 0; i < s.n; ++i) {
        sum += s.v[i];
    }
    st.mean = sum / static_cast<double>(s.n);
    if (s.n > 1) {
        double var = 0;
        for (int i = 0; i < s.n; ++i) {
            const double d = s.v[i] - st.mean;
            var += d * d;
        }
        st.stdev = std::sqrt(var / static_cast<double>(s.n - 1));
    }
    return st;
}

struct Row {
    const char* container = "";
    const char* operation = "";
    const char* scenario = "primary";
    const char* element = "";
    int elem_bytes = 0;
    int elem_align = 0;
    std::size_t capacity = 0;
    const char* occupancy = "n/a";
    int load_pct = -1;
    const char* cap_mode = "runtime";
    const char* layout = "embedded";
    const char* unit = "element";
    Stats mk{};
    Stats etl{};
    bool has_time = false;
    double mk_cold = -1;
    double etl_cold = -1;
    double overhead_ns = 0;
    const char* timing = "loop";
    std::uint64_t ops = 0;
    int reps = 0;
    std::size_t mk_ram = 0;
    std::size_t etl_ram = 0;
    std::size_t mk_object = 0;
    std::size_t etl_object = 0;
    std::size_t mk_storage = 0;
    std::size_t etl_storage = 0;
    std::size_t mk_buckets = 0;
    std::size_t etl_buckets = 0;
    std::size_t mk_slots = 0;
    std::size_t etl_max = 0;
    std::size_t usable = 0;
    const char* correctness = "pass";
    int loop_limited = 0;
    const char* notes = "";
};

struct Options {
    int reps = 30;
    bool perf = true;
    bool quick = false;
    const char* only = "all";

    bool want(const char* name) const
    {
        return std::strcmp(only, "all") == 0 || std::strcmp(only, name) == 0;
    }

    bool type_ok(const char* name) const
    {
        if (!quick) {
            return true;
        }
        return std::strcmp(name, "uint32_t") == 0 || std::strcmp(name, "NonTrivial") == 0;
    }

    bool cap_ok(std::size_t n) const
    {
        if (!quick) {
            return true;
        }
        return n == 16 || n == 31;
    }
};

struct Writer {
    FILE* fp = nullptr;
    int failures = 0;
    int rows = 0;

    void emit(const Row& row)
    {
        Row r = row;
        if (r.has_time && r.mk.p50 >= 0.0 && r.etl.p50 >= 0.0) {
            const double faster = r.mk.p50 < r.etl.p50 ? r.mk.p50 : r.etl.p50;
            const double slower = r.mk.p50 > r.etl.p50 ? r.mk.p50 : r.etl.p50;
            if (r.overhead_ns > 0.0 && faster < 3.0 * r.overhead_ns) {
                r.loop_limited = 1;
            }
            // A ratio this large on a sub-2 ns result is a hoisted load or a
            // timer quantum, not a container difference.
            if (faster < 2.0 && slower > faster * 20.0) {
                r.loop_limited = 1;
            }
        }
        double speedup = -1.0;
        double mk_ops = -1.0;
        double etl_ops = -1.0;
        double mk_cycles = -1.0;
        double etl_cycles = -1.0;
        if (r.has_time && r.mk.p50 > 0.0 && r.etl.p50 > 0.0) {
            if (std::strcmp(r.correctness, "pass") == 0) {
                speedup = r.etl.p50 / r.mk.p50;
            }
            mk_ops = 1.0e9 / r.mk.p50;
            etl_ops = 1.0e9 / r.etl.p50;
            if (cycle_counter_available()) {
                const double scale = static_cast<double>(ticks_per_second()) / 1.0e9;
                mk_cycles = r.mk.p50 * scale;
                etl_cycles = r.etl.p50 * scale;
            }
        }

        auto num = [&](bool on, double x) {
            if (!on || x < 0.0) {
                std::fputc(',', fp);
            } else {
                std::fprintf(fp, "%.4f,", x);
            }
        };

        std::fprintf(
            fp,
            "%s,%s,%s,%d,%s,%s,%s,%s,%s,%d,%d,%zu,%s,%d,%s,%s,%s,",
            platform_name(),
            MEMKIT_BENCH_COMPILER,
            MEMKIT_BENCH_OPT,
            MEMKIT_BENCH_LTO,
            "20.49.0",
            r.container,
            r.operation,
            r.scenario,
            r.element,
            r.elem_bytes,
            r.elem_align,
            r.capacity,
            r.occupancy,
            r.load_pct,
            r.cap_mode,
            r.layout,
            r.unit
        );
        num(r.has_time, r.mk.p50);
        num(r.has_time, r.etl.p50);
        num(speedup >= 0.0, speedup);
        num(r.has_time, r.mk.min);
        num(r.has_time, r.etl.min);
        num(r.has_time, r.mk.p25);
        num(r.has_time, r.etl.p25);
        num(r.has_time, r.mk.p75);
        num(r.has_time, r.etl.p75);
        num(r.has_time, r.mk.p95);
        num(r.has_time, r.etl.p95);
        num(r.has_time, r.mk.p99);
        num(r.has_time, r.etl.p99);
        num(r.has_time, r.mk.max);
        num(r.has_time, r.etl.max);
        num(r.has_time, r.mk.mean);
        num(r.has_time, r.etl.mean);
        num(r.has_time, r.mk.stdev);
        num(r.has_time, r.etl.stdev);
        num(r.mk_cold >= 0.0, r.mk_cold);
        num(r.etl_cold >= 0.0, r.etl_cold);
        num(true, r.overhead_ns);
        num(mk_ops >= 0.0, mk_ops);
        num(etl_ops >= 0.0, etl_ops);
        num(mk_cycles >= 0.0, mk_cycles);
        num(etl_cycles >= 0.0, etl_cycles);
        std::fprintf(
            fp,
            "%s,%llu,%d,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%s,%d,",
            r.timing,
            static_cast<unsigned long long>(r.ops),
            r.reps,
            r.mk_ram,
            r.etl_ram,
            r.mk_object,
            r.etl_object,
            r.mk_storage,
            r.etl_storage,
            r.mk_buckets,
            r.etl_buckets,
            r.mk_slots,
            r.etl_max,
            r.usable,
            r.correctness,
            r.loop_limited
        );
        for (const char* p = r.notes != nullptr ? r.notes : ""; *p != '\0'; ++p) {
            const char c = (*p == ',' || *p == '\n' || *p == '\r' || *p == '"') ? ';' : *p;
            std::fputc(c, fp);
        }
        std::fputc('\n', fp);
        ++rows;
        if (std::strcmp(r.correctness, "fail") == 0) {
            ++failures;
        }
    }
};

inline void write_header(FILE* fp)
{
    std::fputs(
        "platform,compiler,opt,lto,etl,container,operation,scenario,element,elem_bytes,elem_align,"
        "capacity,occupancy,load_pct,cap_mode,layout,unit,"
        "mk_median_ns,etl_median_ns,speedup,mk_min_ns,etl_min_ns,mk_p25_ns,etl_p25_ns,mk_p75_ns,etl_p75_ns,"
        "mk_p95_ns,etl_p95_ns,mk_p99_ns,etl_p99_ns,mk_max_ns,etl_max_ns,mk_mean_ns,etl_mean_ns,mk_stdev_ns,etl_stdev_ns,"
        "mk_cold_ns,etl_cold_ns,overhead_ns,mk_ops_per_s,etl_ops_per_s,mk_cycles,etl_cycles,"
        "timing,ops,reps,mk_ram,etl_ram,mk_object,etl_object,mk_storage,etl_storage,mk_buckets,etl_buckets,"
        "mk_slots,etl_max,usable,correctness,loop_limited,notes\n",
        fp
    );
}

inline void clobber_cache()
{
#if defined(MEMKIT_BENCH_HOST)
    static std::byte buf[8u << 20];
    constexpr std::size_t stride = 64;
#else
    static std::byte buf[4096];
    constexpr std::size_t stride = 32;
#endif
    for (std::size_t i = 0; i < sizeof buf; i += stride) {
        buf[i] = std::byte{static_cast<unsigned char>(static_cast<unsigned char>(buf[i]) + 1u)};
    }
    bench_consume(buf, sizeof buf);
}

template<class A, class B>
void collect_pair(A&& sample_a, B&& sample_b, int reps, Series& a, Series& b, double& cold_a, double& cold_b)
{
    (void)sample_a();
    (void)sample_b();
    clobber_cache();
    cold_a = sample_a();
    clobber_cache();
    cold_b = sample_b();
    (void)sample_a();
    (void)sample_b();
    for (int r = 0; r < reps; ++r) {
        if ((r & 1) == 0) {
            a.add(sample_a());
            b.add(sample_b());
        } else {
            b.add(sample_b());
            a.add(sample_a());
        }
    }
}

inline void finish(Row& row, const Series& mk, const Series& etl, double cold_mk, double cold_etl)
{
    row.mk = summarize(mk);
    row.etl = summarize(etl);
    row.has_time = mk.n > 0 && etl.n > 0;
    row.mk_cold = cold_mk;
    row.etl_cold = cold_etl;
    row.reps = mk.n;
}

inline std::uint64_t batch_repeats(std::size_t work_per_batch)
{
    if (work_per_batch == 0) {
        return 1;
    }
    const std::uint64_t target = 20000;
    std::uint64_t reps = (target + work_per_batch - 1) / work_per_batch;
    if (reps < 1) {
        reps = 1;
    }
    return reps;
}

inline double overhead_per_op(std::uint64_t clock_pairs, std::uint64_t ops)
{
    if (ops == 0) {
        return 0;
    }
    return ticks_to_ns(g_clock_overhead_ticks * clock_pairs) / static_cast<double>(ops);
}

inline void emit_fail(Writer& w, Row row, const char* op, const char* note)
{
    row.operation = op;
    row.correctness = "fail";
    row.notes = note;
    row.has_time = false;
    w.emit(row);
}

inline void emit_unsupported(Writer& w, Row row, const char* op, const char* note)
{
    row.operation = op;
    row.correctness = "unsupported";
    row.scenario = "unsupported";
    row.notes = note;
    row.has_time = false;
    w.emit(row);
}

inline void emit_skip(Writer& w, Row row, const char* note)
{
    row.operation = "skipped";
    row.correctness = "skipped_ram";
    row.notes = note;
    row.has_time = false;
    w.emit(row);
}

inline std::uint64_t st_bit(memkit::status s)
{
    return static_cast<std::uint64_t>(s);
}

template<class Mk, class Etl>
void measure_op(
    Writer& w,
    Row row,
    const char* op,
    const char* notes,
    const char* unit,
    const char* timing,
    std::uint64_t ops,
    std::uint64_t clock_pairs,
    int reps,
    Mk&& mk,
    Etl&& etl
)
{
    row.operation = op;
    row.notes = notes;
    row.unit = unit;
    row.timing = timing;
    row.ops = ops;
    // Segment batches use one clock pair around setup+work. Callers still pass
    // the segment count; the host timer cannot resolve a pair per segment.
    const std::uint64_t pairs = std::strcmp(timing, "segment") == 0 ? 1 : clock_pairs;
    row.overhead_ns = overhead_per_op(pairs, ops);
    Series a;
    Series b;
    double cold_a = -1.0;
    double cold_b = -1.0;
    collect_pair(mk, etl, reps, a, b, cold_a, cold_b);
    finish(row, a, b, cold_a, cold_b);
    w.emit(row);
}

template<class Setup, class Work>
double time_segments(std::uint64_t segs, std::uint64_t ops, Setup setup, Work work)
{
    // One clock pair around the whole batch. The host clock quantum is tens of
    // nanoseconds, so a pair around each segment rounded short fills to zero.
    // setup() therefore runs inside the timed region (typically clear()).
    std::uint64_t acc = 0;
    const std::uint64_t a = now_ticks();
    for (std::uint64_t r = 0; r < segs; ++r) {
        setup();
        acc += work();
    }
    const std::uint64_t b = now_ticks();
    bench_consume_u64(acc);
    std::uint64_t ticks = b > a ? b - a : 0;
    if (ticks > g_clock_overhead_ticks) {
        ticks -= g_clock_overhead_ticks;
    } else {
        ticks = 0;
    }
    return ticks_to_ns(ticks) / static_cast<double>(ops);
}

template<class Body>
std::uint64_t time_loop(std::uint64_t segs, Body body)
{
    std::uint64_t acc = 0;
    const std::uint64_t a = now_ticks();
    for (std::uint64_t r = 0; r < segs; ++r) {
        acc += body();
    }
    const std::uint64_t b = now_ticks();
    bench_consume_u64(acc);
    return b > a ? b - a : 0;
}

// (setup+work) minus (setup+baseline). Both loops must leave the container in
// the same state so the next setup costs the same. The two clock pairs cancel.
// baseline() is the restore that work() itself does not get credit for
// (clear, after a pop that already emptied the container).
template<class Setup, class Work, class Baseline>
double time_delta(std::uint64_t segs, std::uint64_t ops, Setup setup, Work work, Baseline baseline)
{
    setup();
    (void)baseline();
    const std::uint64_t tw = time_loop(segs, [&]() -> std::uint64_t {
        setup();
        return work();
    });
    const std::uint64_t tb = time_loop(segs, [&]() -> std::uint64_t {
        setup();
        return baseline();
    });
    const std::uint64_t ticks = tw > tb ? tw - tb : 0;
    return ticks_to_ns(ticks) / static_cast<double>(ops);
}

// One operation per sample. prep() runs before the clock (refill a container
// that clear() is about to empty).
template<class Prep, class Once>
double time_one(Prep prep, Once once)
{
    prep();
    std::uint64_t acc = 0;
    const std::uint64_t a = now_ticks();
    acc = once();
    const std::uint64_t b = now_ticks();
    bench_consume_u64(acc);
    std::uint64_t ticks = b > a ? b - a : 0;
    if (ticks > g_clock_overhead_ticks) {
        ticks -= g_clock_overhead_ticks;
    } else {
        ticks = 0;
    }
    return ticks_to_ns(ticks);
}

inline const char* occ_label(int pct)
{
    switch (pct) {
    case 25:
        return "25";
    case 50:
        return "50";
    case 75:
        return "75";
    case 90:
        return "90";
    case 100:
        return "100";
    default:
        return "custom";
    }
}
