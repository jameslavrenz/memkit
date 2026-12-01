#pragma once

#include "bench_runtime.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>

struct Pod16 {
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    friend bool operator==(const Pod16&, const Pod16&) = default;
};

struct Pod32 {
    std::uint64_t a[4]{};
    friend bool operator==(const Pod32& x, const Pod32& y)
    {
        for (int i = 0; i < 4; ++i) {
            if (x.a[i] != y.a[i]) {
                return false;
            }
        }
        return true;
    }
};

struct Pod64 {
    std::uint64_t a[8]{};
    friend bool operator==(const Pod64& x, const Pod64& y)
    {
        for (int i = 0; i < 8; ++i) {
            if (x.a[i] != y.a[i]) {
                return false;
            }
        }
        return true;
    }
};

struct NonTrivial {
    static inline int constructed = 0;
    static inline int destroyed = 0;

    std::uint32_t id = 0;
    std::uint32_t tag = 0;

    NonTrivial() { ++constructed; }

    explicit NonTrivial(std::uint32_t v)
        : id(v)
        , tag(v ^ 0xA5A5A5A5u)
    {
        ++constructed;
    }

    NonTrivial(const NonTrivial& o)
        : id(o.id)
        , tag(o.tag)
    {
        ++constructed;
    }

    NonTrivial(NonTrivial&& o) noexcept
        : id(o.id)
        , tag(o.tag)
    {
        o.id = 0xFFFFFFFFu;
        o.tag = 0;
        ++constructed;
    }

    NonTrivial& operator=(const NonTrivial& o)
    {
        id = o.id;
        tag = o.tag;
        return *this;
    }

    NonTrivial& operator=(NonTrivial&& o) noexcept
    {
        id = o.id;
        tag = o.tag;
        o.id = 0xFFFFFFFFu;
        o.tag = 0;
        return *this;
    }

    ~NonTrivial() { ++destroyed; }

    friend bool operator==(const NonTrivial&, const NonTrivial&) = default;
};

static_assert(sizeof(Pod16) == 16);
static_assert(sizeof(Pod32) == 32);
static_assert(sizeof(Pod64) == 64);
static_assert(std::is_trivially_copyable_v<Pod16>);
static_assert(std::is_trivially_copyable_v<Pod32>);
static_assert(std::is_trivially_copyable_v<Pod64>);
static_assert(std::is_trivially_copyable_v<std::uint32_t>);
static_assert(!std::is_trivially_copyable_v<NonTrivial>);

inline void reset_life()
{
    NonTrivial::constructed = 0;
    NonTrivial::destroyed = 0;
}

inline int life_balance()
{
    return NonTrivial::constructed - NonTrivial::destroyed;
}

template<class T>
const char* type_name();

template<>
inline const char* type_name<std::uint8_t>()
{
    return "uint8_t";
}
template<>
inline const char* type_name<std::uint32_t>()
{
    return "uint32_t";
}
template<>
inline const char* type_name<std::uint64_t>()
{
    return "uint64_t";
}
template<>
inline const char* type_name<Pod16>()
{
    return "Pod16";
}
template<>
inline const char* type_name<Pod32>()
{
    return "Pod32";
}
template<>
inline const char* type_name<Pod64>()
{
    return "Pod64";
}
template<>
inline const char* type_name<NonTrivial>()
{
    return "NonTrivial";
}

template<class T>
T make_value(std::uint32_t i)
{
    if constexpr (std::is_integral_v<T>) {
        return static_cast<T>(i * 17u + 3u);
    } else if constexpr (std::is_same_v<T, NonTrivial>) {
        return NonTrivial(i + 1u);
    } else {
        T t{};
        auto* words = reinterpret_cast<std::uint64_t*>(&t);
        for (std::size_t k = 0; k < sizeof(T) / sizeof(std::uint64_t); ++k) {
            words[k] = (static_cast<std::uint64_t>(i + 1u) << 32) ^
                       (0x9E3779B97F4A7C15ull * (k + 1u));
        }
        return t;
    }
}

template<class T>
bool same(const T& a, const T& b)
{
    return a == b;
}

template<class T>
std::uint64_t fingerprint(const T& v)
{
    std::uint64_t hash = 14695981039346656037ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(&v);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

template<class T, std::size_t N>
struct Prepared {
    T items[N]{};
    Prepared()
    {
        for (std::size_t i = 0; i < N; ++i) {
            items[i] = make_value<T>(static_cast<std::uint32_t>(i));
        }
    }
};

template<class T>
struct RawSlot {
    alignas(T) std::byte bytes[sizeof(T)];
    bool live = false;

    T* ptr() { return std::launder(reinterpret_cast<T*>(bytes)); }

    void mark() { live = true; }

    void release()
    {
        if (live) {
            ptr()->~T();
            live = false;
        }
    }

    ~RawSlot()
    {
        if (live) {
            ptr()->~T();
        }
    }
};

template<class T, std::size_t N>
struct ByteStore {
    static constexpr std::uint64_t kPre = 0xA5A5A5A5A5A5A5A5ull;
    static constexpr std::uint64_t kPost = 0x5A5A5A5A5A5A5A5Aull;
    std::uint64_t pre = kPre;
    alignas(T) std::byte bytes[sizeof(T) * N];
    std::uint64_t post = kPost;

    bool intact() const { return pre == kPre && post == kPost; }
};

inline constexpr std::size_t kCaps[] = {8, 16, 32, 64, 128, 256, 512, 1024, 15, 31, 63, 100};
inline constexpr int kOccupancy[] = {25, 50, 75, 90, 100};
inline constexpr int kLoads[] = {25, 50, 75, 90};

inline constexpr std::size_t buckets_for(std::size_t n, int load_pct)
{
    return (n * 100u + static_cast<std::size_t>(load_pct) - 1u) / static_cast<std::size_t>(load_pct);
}

inline bool focus_cap(std::size_t n)
{
    return n == 16 || n == 31 || n == 64 || n == 100 || n == 256 || n == 1024;
}

struct BenchHash {
    std::size_t operator()(std::uint32_t k) const noexcept
    {
        std::uint32_t x = k * 0x9E3779B1u;
        x ^= x >> 16;
        x *= 0x85EBCA6Bu;
        x ^= x >> 13;
        return x;
    }
};

struct BenchEq {
    bool operator()(std::uint32_t a, std::uint32_t b) const noexcept { return a == b; }
};

struct CollideHash {
    std::size_t operator()(std::uint32_t) const noexcept { return 1u; }
};

template<bool Hide>
std::size_t cap_of(std::size_t n)
{
    if constexpr (Hide) {
        return bench_hide(n);
    } else {
        return n;
    }
}
