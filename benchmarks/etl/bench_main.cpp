#include "bench_decls.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

uint64_t g_clock_overhead_ticks = 0;

namespace {

void calibrate()
{
    constexpr int n = 20000;
    auto loop_cost = []() {
        const auto a = now_ticks();
        for (int i = 0; i < n; ++i) {
            asm volatile("" ::: "memory");
        }
        return now_ticks() - a;
    };
    auto pair_cost = []() {
        const auto a = now_ticks();
        for (int i = 0; i < n; ++i) {
            auto s = now_ticks();
            auto e = now_ticks();
            asm volatile("" : "+r"(s), "+r"(e)::"memory");
        }
        return now_ticks() - a;
    };
    (void)loop_cost();
    (void)pair_cost();
    const auto loops = loop_cost();
    const auto pairs = pair_cost();
    g_clock_overhead_ticks = pairs > loops ? (pairs - loops) / static_cast<uint64_t>(n) : 0;
    double samples[101];
    for (int i = 0; i < 101; ++i) {
        const auto a = now_ticks();
        const auto b = now_ticks();
        samples[i] = static_cast<double>(b - a);
    }
    std::sort(samples, samples + 101);
    std::fprintf(
        stderr,
        "clock pair median %.1f ns; loop-subtracted mean %llu ns\n",
        samples[50],
        static_cast<unsigned long long>(g_clock_overhead_ticks)
    );
}

} // namespace

int main(int argc, char** argv)
{
    Options opt;
    const char* out_path = "benchmarks/etl/out/bench.csv";
    bool reps_set = false;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--quick") == 0) {
            opt.quick = true;
        } else if (std::strcmp(arg, "--check") == 0) {
            opt.perf = false;
        } else if (std::strcmp(arg, "--reps") == 0 && i + 1 < argc) {
            opt.reps = std::atoi(argv[++i]);
            reps_set = true;
        } else if (std::strcmp(arg, "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (std::strcmp(arg, "--container") == 0 && i + 1 < argc) {
            opt.only = argv[++i];
        } else {
            std::fprintf(stderr, "unknown argument %s\n", arg);
            return 2;
        }
    }
    if (opt.quick && !reps_set) {
        opt.reps = 3;
    }
    if (opt.reps < 1) {
        opt.reps = 1;
    }
    if (opt.reps > 60) {
        opt.reps = 60;
    }

    bench_platform_init();
    calibrate();
    std::fprintf(
        stderr,
        "platform %s opt %s lto %d clock_overhead %.1f ns reps %d perf %d\n",
        platform_name(),
        MEMKIT_BENCH_OPT,
        MEMKIT_BENCH_LTO,
        ticks_to_ns(g_clock_overhead_ticks),
        opt.reps,
        opt.perf ? 1 : 0
    );

    FILE* fp = std::fopen(out_path, "w");
    if (fp == nullptr) {
        std::perror(out_path);
        return 2;
    }
    write_header(fp);
    Writer w;
    w.fp = fp;
    run_vector(opt, w);
    run_queue(opt, w);
    run_ring(opt, w);
    run_hashmap(opt, w);
    run_stack(opt, w);
    std::fflush(fp);
    std::fclose(fp);
    std::fprintf(stderr, "rows %d failures %d\n", w.rows, w.failures);
    return w.failures == 0 ? 0 : 1;
}
