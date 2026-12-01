#include <cassert>
#include <cstdint>
#include <cstdio>

#include <memkit/config.hpp>
#include <memkit/memkit.hpp>

struct Collide {
    std::size_t operator()(std::uint32_t) const noexcept { return 1u; }
};

struct Tracked {
    static int constructed;
    static int destroyed;

    int value = 0;

    Tracked() { ++constructed; }
    explicit Tracked(int v) : value(v) { ++constructed; }
    Tracked(const Tracked& other) : value(other.value) { ++constructed; }
    Tracked& operator=(const Tracked& other)
    {
        value = other.value;
        return *this;
    }
    ~Tracked() { ++destroyed; }
};

int Tracked::constructed = 0;
int Tracked::destroyed = 0;

static void test_strategy(memkit::hashmap_strategy strategy, const char* name)
{
    memkit::stl::array<std::byte, 16384> arena_backing{};
    memkit::memory::fixed_buffer backing{arena_backing};
    memkit::memory::static_arena arena{backing};

    memkit::HashMap<std::uint32_t, std::int32_t> map;
    assert(memkit::ok(map.init_from_arena(arena, 4u, strategy, memkit::hashmap_policy::growable)));

    for (std::uint32_t i = 0u; i < 32u; ++i) {
        assert(memkit::ok(map.put(i, static_cast<std::int32_t>(i * 10))));
    }

    assert(map.size() == 32u);
    assert(map.bucket_count() >= 4u);

    for (std::uint32_t i = 0u; i < 32u; ++i) {
        assert(map.contains(i));
        std::int32_t out = 0;
        assert(memkit::ok(map.get(i, out)));
        assert(out == static_cast<std::int32_t>(i * 10));
    }

    assert(!map.contains(999u));
    std::int32_t missing = 0;
    assert(map.get(999u, missing) == memkit::status::not_found);

    for (std::uint32_t i = 0u; i < 16u; ++i) {
        assert(memkit::ok(map.remove(i)));
    }

    assert(map.size() == 16u);
    assert(!map.contains(0u));
    assert(memkit::ok(map.put(16u, -1)));

    std::int32_t got = 0;
    assert(memkit::ok(map.get(16u, got)));
    assert(got == -1);

    std::size_t visited = 0u;
    assert(memkit::ok(map.foreach([&visited](std::uint32_t, std::int32_t) {
        ++visited;
        return memkit::status::ok;
    })));
    assert(visited == 16u);

    std::printf("hashmap %s: ok\n", name);
}

static void test_caller_owned_open_addressing()
{
    enum { bucket_count = 8u };
    memkit::HashMap<std::uint32_t, std::int32_t>::open_slot slots[bucket_count]{};

    memkit::HashMap<std::uint32_t, std::int32_t> map;
    assert(memkit::ok(map.init(slots, bucket_count)));

    for (std::uint32_t i = 0u; i < bucket_count; ++i) {
        assert(memkit::ok(map.put(i, static_cast<std::int32_t>(i))));
    }

    assert(map.size() == bucket_count);
    assert(map.put(99u, 99) == memkit::status::full);
}

static void test_caller_owned_chaining()
{
    memkit::stl::array<std::byte, 4096> arena_backing{};
    memkit::memory::fixed_buffer backing{arena_backing};
    memkit::memory::static_arena arena{backing};

    memkit::HashMap<std::uint32_t, std::int32_t> map;
    assert(memkit::ok(map.init_from_arena(arena, 8u, memkit::hashmap_strategy::chaining)));

    for (std::uint32_t i = 0u; i < 10u; ++i) {
        assert(memkit::ok(map.put(i, static_cast<std::int32_t>(i))));
    }

    assert(map.size() == 10u);
}

static void test_open_full_table_miss_and_tombstone()
{
    enum { bucket_count = 4u };
    using Map = memkit::HashMap<std::uint32_t, std::int32_t, Collide>;
    Map::open_slot slots[bucket_count]{};

    Map map;
    assert(memkit::ok(map.init(slots, bucket_count)));

    const std::uint32_t keys[] = {10u, 20u, 30u, 40u};
    for (std::uint32_t key : keys) {
        assert(memkit::ok(map.put(key, static_cast<std::int32_t>(key))));
    }
    assert(map.size() == bucket_count);
    assert(!map.contains(99u));
    assert(map.remove(99u) == memkit::status::not_found);
    assert(map.size() == bucket_count);
    for (std::uint32_t key : keys) {
        std::int32_t out = 0;
        assert(map.contains(key));
        assert(memkit::ok(map.get(key, out)));
        assert(out == static_cast<std::int32_t>(key));
    }

    assert(memkit::ok(map.remove(20u)));
    assert(map.size() == bucket_count - 1u);
    assert(!map.contains(20u));
    assert(!map.contains(99u));
    assert(map.contains(10u));
    assert(map.contains(30u));
    assert(map.contains(40u));

    assert(memkit::ok(map.put(99u, 7)));
    assert(map.size() == bucket_count);
    std::int32_t reused = 0;
    assert(memkit::ok(map.get(99u, reused)));
    assert(reused == 7);
    assert(map.put(50u, 1) == memkit::status::full);

    std::printf("hashmap full-table probe: ok\n");
}

static void test_open_value_assign_lifetime()
{
    enum { bucket_count = 4u };
    using Map = memkit::HashMap<std::uint32_t, Tracked>;
    alignas(Map::open_slot) std::byte bytes[sizeof(Map::open_slot) * bucket_count];

    Tracked::constructed = 0;
    Tracked::destroyed = 0;
    {
        Map map;
        assert(memkit::ok(map.init(reinterpret_cast<Map::open_slot*>(bytes), bucket_count)));
        Tracked src(1);
        assert(memkit::ok(map.put(1u, src)));

        Tracked dest(2);
        const int after_dest = Tracked::constructed;
        assert(memkit::ok(map.get(1u, dest)));
        assert(Tracked::constructed - after_dest == 0);
        assert(dest.value == 1);

        Tracked repl(4);
        const int before_update = Tracked::constructed;
        assert(memkit::ok(map.put(1u, repl)));
        assert(Tracked::constructed - before_update == 1);
        Tracked updated(0);
        assert(memkit::ok(map.get(1u, updated)));
        assert(updated.value == 4);
    }
    assert(Tracked::constructed == Tracked::destroyed);

    std::printf("hashmap value assign: ok\n");
}

int main()
{
    test_strategy(memkit::hashmap_strategy::chaining, "chaining");
    test_strategy(memkit::hashmap_strategy::open_addressing, "open addressing");
    test_caller_owned_open_addressing();
    test_caller_owned_chaining();
    test_open_full_table_miss_and_tombstone();
    test_open_value_assign_lifetime();
    return 0;
}
