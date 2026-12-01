#include <cstddef>
#include <cstdint>

#if defined(SIZE_VECTOR_ETL) || defined(SIZE_QUEUE_ETL) || defined(SIZE_RING_ETL) || \
    defined(SIZE_HASH_ETL) || defined(SIZE_STACK_ETL)
#include "etl_profile.hpp"
#endif

#if defined(SIZE_VECTOR_ETL)
#include <etl/vector.h>
#elif defined(SIZE_QUEUE_ETL)
#include <etl/queue.h>
#elif defined(SIZE_RING_ETL)
#include <etl/circular_buffer.h>
#elif defined(SIZE_HASH_ETL)
#include <etl/unordered_map.h>
#elif defined(SIZE_STACK_ETL)
#include <etl/stack.h>
#elif defined(SIZE_VECTOR_MK)
#include "memkit/containers/vector.hpp"
#elif defined(SIZE_QUEUE_MK)
#include "memkit/containers/queue.hpp"
#elif defined(SIZE_RING_MK)
#include "memkit/containers/ring.hpp"
#elif defined(SIZE_HASH_MK)
#include "memkit/containers/hashmap.hpp"
#include "bench_runtime.h"
#elif defined(SIZE_STACK_MK)
#include "memkit/containers/stack.hpp"
#endif

#if defined(SIZE_VECTOR_MK) || defined(SIZE_QUEUE_MK) || defined(SIZE_RING_MK) || defined(SIZE_STACK_MK)
#include "bench_runtime.h"
#endif

#if defined(SIZE_HASH_ETL) || defined(SIZE_HASH_MK)
struct SizeHash {
    std::size_t operator()(std::uint32_t k) const { return k * 0x9E3779B1u; }
};
struct SizeEq {
    bool operator()(std::uint32_t a, std::uint32_t b) const { return a == b; }
};
#endif

int main()
{
#if defined(SIZE_EMPTY)
    return 0;
#elif defined(SIZE_VECTOR_MK)
    alignas(std::uint32_t) std::byte buf[64 * sizeof(std::uint32_t)];
    memkit::Vector<std::uint32_t> v;
    v.init(buf, bench_hide(64));
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        acc += static_cast<std::uint32_t>(v.push_back(i));
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        acc += *v.at(i);
    }
    v.clear();
    return static_cast<int>(acc);
#elif defined(SIZE_VECTOR_ETL)
    etl::vector<std::uint32_t, 64> v;
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        v.push_back(i);
        acc += i;
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        acc += v[i];
    }
    v.clear();
    return static_cast<int>(acc);
#elif defined(SIZE_QUEUE_MK)
    alignas(std::uint32_t) std::byte buf[64 * sizeof(std::uint32_t)];
    memkit::Queue<std::uint32_t> q;
    q.init(buf, bench_hide(64));
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        acc += static_cast<std::uint32_t>(q.push_back(i));
    }
    for (std::size_t i = 0; i < 64; ++i) {
        std::uint32_t out = 0;
        acc += static_cast<std::uint32_t>(q.pop_front(&out));
        acc += out;
    }
    return static_cast<int>(acc);
#elif defined(SIZE_QUEUE_ETL)
    etl::queue<std::uint32_t, 64> q;
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        q.push(i);
        acc += i;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        acc += q.front();
        q.pop();
    }
    return static_cast<int>(acc);
#elif defined(SIZE_RING_MK)
    alignas(std::uint32_t) std::byte buf[64 * sizeof(std::uint32_t)];
    memkit::Ring<std::uint32_t> r;
    r.init(buf, bench_hide(64));
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        acc += static_cast<std::uint32_t>(r.push_back(i));
    }
    for (std::size_t i = 0; i < 64; ++i) {
        std::uint32_t out = 0;
        acc += static_cast<std::uint32_t>(r.pop_front(&out));
        acc += out;
    }
    return static_cast<int>(acc);
#elif defined(SIZE_RING_ETL)
    etl::circular_buffer<std::uint32_t, 64> r;
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        r.push(i);
        acc += i;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        acc += r.front();
        r.pop();
    }
    return static_cast<int>(acc);
#elif defined(SIZE_HASH_MK)
    using Map = memkit::HashMap<std::uint32_t, std::uint32_t, SizeHash, SizeEq>;
    alignas(Map::open_slot) std::byte buf[64 * sizeof(Map::open_slot)];
    Map m;
    m.init(reinterpret_cast<Map::open_slot*>(buf), bench_hide(64));
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 32; ++i) {
        acc += static_cast<std::uint32_t>(m.put(i, i * 3u));
    }
    for (std::uint32_t i = 0; i < 32; ++i) {
        std::uint32_t out = 0;
        acc += static_cast<std::uint32_t>(m.get(i, out));
        acc += out;
    }
    return static_cast<int>(acc);
#elif defined(SIZE_HASH_ETL)
    etl::unordered_map<std::uint32_t, std::uint32_t, 32, 64, SizeHash, SizeEq> m;
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 32; ++i) {
        m.insert(etl::unordered_map<std::uint32_t, std::uint32_t, 32, 64, SizeHash, SizeEq>::value_type(i, i * 3u));
        acc += i;
    }
    for (std::uint32_t i = 0; i < 32; ++i) {
        auto it = m.find(i);
        if (it != m.end()) {
            acc += it->second;
        }
    }
    return static_cast<int>(acc);
#elif defined(SIZE_STACK_MK)
    alignas(std::uint32_t) std::byte buf[64 * sizeof(std::uint32_t)];
    memkit::Stack<std::uint32_t> s;
    s.init(buf, bench_hide(64));
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        acc += static_cast<std::uint32_t>(s.push(i));
    }
    for (std::size_t i = 0; i < 64; ++i) {
        std::uint32_t out = 0;
        acc += static_cast<std::uint32_t>(s.pop(&out));
        acc += out;
    }
    return static_cast<int>(acc);
#elif defined(SIZE_STACK_ETL)
    etl::stack<std::uint32_t, 64> s;
    std::uint32_t acc = 0;
    for (std::uint32_t i = 0; i < 64; ++i) {
        s.push(i);
        acc += i;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        acc += s.top();
        s.pop();
    }
    return static_cast<int>(acc);
#else
#error one SIZE_* macro is required
#endif
}
