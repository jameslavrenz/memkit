#include <cassert>
#include <cstdint>
#include <new>

#include <memkit/memkit.hpp>

struct Tracked {
    static int constructed;
    static int destroyed;

    std::uint32_t id = 0;

    Tracked() { ++constructed; }
    explicit Tracked(std::uint32_t v) : id(v) { ++constructed; }
    Tracked(const Tracked& other) : id(other.id) { ++constructed; }
    Tracked(Tracked&& other) noexcept : id(other.id)
    {
        other.id = 0xFFFFFFFFu;
        ++constructed;
    }
    Tracked& operator=(const Tracked& other)
    {
        id = other.id;
        return *this;
    }
    ~Tracked() { ++destroyed; }
};

int Tracked::constructed = 0;
int Tracked::destroyed = 0;

struct packet {
    std::uint32_t id;
    std::uint8_t payload[8];
};

static void test_caller_owned_static()
{
    memkit::stl::array<packet, 4> storage{};

    memkit::Ring<packet> ring;
    assert(memkit::ok(ring.init(storage)));
    assert(ring.empty());
    assert(ring.capacity() == 4u);

    for (std::uint32_t i = 0u; i < 4u; ++i) {
        assert(memkit::ok(ring.push_back(packet{.id = i})));
    }

    assert(ring.full());
    assert(ring.size() == 4u);

    const memkit::stl::optional<packet> popped = ring.try_pop_front();
    assert(popped.has_value());
    assert(popped->id == 0u);
    assert(ring.size() == 3u);

    ring.clear();
    assert(ring.empty());
}

static void test_arena_owned_ring()
{
    memkit::stl::array<std::byte, 1024> arena_backing{};

    memkit::memory::fixed_buffer backing{arena_backing};
    memkit::memory::static_arena arena{backing};

    memkit::Ring<packet> ring;
    assert(memkit::ok(ring.init_from_arena(
        arena, 8u, memkit::ring_policy::overwrite_on_full)));

    for (std::uint32_t i = 0u; i < 12u; ++i) {
        assert(memkit::ok(ring.push_back(packet{.id = i})));
    }

    assert(ring.size() == 8u);

    const packet* rx_ptr = nullptr;
    const std::size_t rx_elems = ring.readable_contiguous(&rx_ptr);
    assert(rx_elems > 0u);
    assert(rx_ptr != nullptr);

    const memkit::stl::optional<packet> newest = ring.try_peek_back();
    assert(newest.has_value());
    assert(newest->id == 11u);
}

static void test_pop_destroys_source()
{
    constexpr std::size_t cap = 4u;
    alignas(Tracked) std::byte storage[sizeof(Tracked) * cap];
    Tracked::constructed = 0;
    Tracked::destroyed = 0;
    {
        memkit::Ring<Tracked> ring;
        assert(memkit::ok(ring.init(storage, cap)));
        for (std::uint32_t i = 0u; i < cap; ++i) {
            assert(memkit::ok(ring.push_back(Tracked(i))));
        }
        for (std::uint32_t i = 0u; i < cap; ++i) {
            alignas(Tracked) std::byte raw[sizeof(Tracked)];
            assert(memkit::ok(ring.pop_front(reinterpret_cast<Tracked*>(raw))));
            Tracked* const out = std::launder(reinterpret_cast<Tracked*>(raw));
            assert(out->id == i);
            out->~Tracked();
        }
        assert(ring.empty());
        ring.clear();
    }
    assert(Tracked::constructed == Tracked::destroyed);

    std::printf("ring pop lifetime: ok\n");
}

static void test_writable_contiguous_windows()
{
    constexpr std::size_t cap = 8u;
    alignas(std::uint32_t) std::byte storage[sizeof(std::uint32_t) * cap];

    memkit::Ring<std::uint32_t> ring;
    assert(memkit::ok(ring.init(storage, cap)));

    std::uint32_t* window = nullptr;
    assert(ring.writable_contiguous(&window) == cap);
    assert(window != nullptr);

    for (std::uint32_t i = 0u; i < cap; ++i) {
        assert(memkit::ok(ring.push_back(i)));
    }
    for (std::uint32_t i = 0u; i < cap / 2u; ++i) {
        std::uint32_t out = 0u;
        assert(memkit::ok(ring.pop_front(&out)));
    }
    window = nullptr;
    assert(ring.writable_contiguous(&window) == cap / 2u);
    assert(window == reinterpret_cast<std::uint32_t*>(storage));

    ring.clear();
    for (std::uint32_t i = 0u; i < cap / 2u; ++i) {
        assert(memkit::ok(ring.push_back(i)));
    }
    for (std::uint32_t i = 0u; i < cap / 4u; ++i) {
        std::uint32_t out = 0u;
        assert(memkit::ok(ring.pop_front(&out)));
    }
    window = nullptr;
    const std::size_t mid = ring.writable_contiguous(&window);
    assert(mid == cap - cap / 2u);
    assert(window == reinterpret_cast<std::uint32_t*>(storage) + cap / 2u);
    for (std::size_t i = 0u; i < mid; ++i) {
        window[i] = 100u + static_cast<std::uint32_t>(i);
    }
    ring.commit_write(mid);
    assert(ring.size() == cap / 4u + mid);
    assert(*ring.data_at(0) == 2u);
    assert(*ring.data_at(1) == 3u);
    assert(*ring.data_at(2) == 100u);
    assert(*ring.data_at(5) == 103u);

    ring.clear();
    for (std::uint32_t i = 0u; i < 3u; ++i) {
        assert(memkit::ok(ring.push_back(i)));
        std::uint32_t out = 0u;
        assert(memkit::ok(ring.pop_front(&out)));
    }
    assert(ring.empty());
    window = nullptr;
    assert(ring.writable_contiguous(&window) == cap - 3u);
    assert(window == reinterpret_cast<std::uint32_t*>(storage) + 3u);

    std::printf("ring writable window: ok\n");
}

int main()
{
    test_caller_owned_static();
    test_arena_owned_ring();
    test_pop_destroys_source();
    test_writable_contiguous_windows();
    return 0;
}
