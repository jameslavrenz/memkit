#include "etl_profile.hpp"

#include <etl/circular_buffer.h>
#include <etl/unordered_map.h>
#include <etl/vector.h>

#include "memkit/containers/hashmap.hpp"
#include "memkit/containers/ring.hpp"
#include "memkit/containers/vector.hpp"

#include <cstddef>
#include <cstdint>

namespace {

std::size_t hide(std::size_t n)
{
    asm volatile("" : "+r"(n)::"memory");
    return n;
}

struct ProbeHash {
    std::size_t operator()(std::uint32_t k) const { return k * 0x9E3779B1u; }
};
struct ProbeEq {
    bool operator()(std::uint32_t a, std::uint32_t b) const { return a == b; }
};

} // namespace

extern "C" __attribute__((noinline)) int mk_ring_push(std::byte* storage, std::size_t cap, std::uint32_t v)
{
    memkit::Ring<std::uint32_t> ring;
    if (!memkit::ok(ring.init(storage, cap))) {
        return 1;
    }
    int acc = 0;
    for (std::size_t i = 0; i < cap; ++i) {
        acc |= static_cast<int>(ring.push_back(v));
        if (ring.full()) {
            std::uint32_t out = 0;
            acc |= static_cast<int>(ring.pop_front(&out));
        }
    }
    return acc;
}

extern "C" __attribute__((noinline)) int mk_ring_pop(std::byte* storage, std::size_t cap, std::uint32_t* out)
{
    memkit::Ring<std::uint32_t> ring;
    if (!memkit::ok(ring.init(storage, cap))) {
        return 1;
    }
    (void)ring.push_back(1u);
    return static_cast<int>(ring.pop_front(out));
}

extern "C" __attribute__((noinline)) int mk_vector_push(std::byte* storage, std::size_t cap, std::uint32_t v)
{
    memkit::Vector<std::uint32_t> vec;
    if (!memkit::ok(vec.init(storage, cap))) {
        return 1;
    }
    return static_cast<int>(vec.push_back(v));
}

extern "C" __attribute__((noinline)) int mk_hash_put(
    memkit::HashMap<std::uint32_t, std::uint32_t, ProbeHash, ProbeEq>::open_slot* slots,
    std::size_t cap,
    std::uint32_t key,
    std::uint32_t value
)
{
    memkit::HashMap<std::uint32_t, std::uint32_t, ProbeHash, ProbeEq> map;
    if (!memkit::ok(map.init(slots, cap))) {
        return 1;
    }
    return static_cast<int>(map.put(key, value));
}

extern "C" __attribute__((noinline)) int etl_ring_push(std::uint32_t v, int n)
{
    etl::circular_buffer<std::uint32_t, 64> ring;
    int acc = 0;
    for (int i = 0; i < n; ++i) {
        ring.push(v);
        acc += static_cast<int>(ring.front());
        if (ring.full()) {
            ring.pop();
        }
    }
    return acc;
}

extern "C" __attribute__((noinline)) int etl_vector_push(std::uint32_t v)
{
    etl::vector<std::uint32_t, 64> vec;
    vec.push_back(v);
    return static_cast<int>(vec[0]);
}

extern "C" __attribute__((noinline)) int etl_hash_put(std::uint32_t key, std::uint32_t value)
{
    etl::unordered_map<std::uint32_t, std::uint32_t, 64, 64, ProbeHash, ProbeEq> map;
    map.insert(decltype(map)::value_type(key, value));
    auto it = map.find(key);
    return it == map.end() ? 0 : static_cast<int>(it->second);
}

int main()
{
    alignas(std::uint32_t) std::byte buf[256];
    using Slot = memkit::HashMap<std::uint32_t, std::uint32_t, ProbeHash, ProbeEq>::open_slot;
    alignas(Slot) std::byte slots[sizeof(Slot) * 64];
    volatile std::uint32_t n = 64;
    volatile std::uint32_t v = 7;
    std::uint32_t out = 0;
    int acc = 0;
    acc += mk_ring_push(buf, hide(n), v);
    acc += mk_ring_pop(buf, hide(n), &out);
    acc += mk_vector_push(buf, hide(n), v);
    acc += mk_hash_put(reinterpret_cast<Slot*>(slots), hide(n), v, v);
    acc += etl_ring_push(v, static_cast<int>(n));
    acc += etl_vector_push(v);
    acc += etl_hash_put(v, v);
    acc += static_cast<int>(out);
    return acc == 0 ? 1 : 0;
}
