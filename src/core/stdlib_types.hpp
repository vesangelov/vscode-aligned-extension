#pragma once

#include "core/config.hpp"
#include "core/types.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// Stdlib heuristic table — ADR-0005 §"Stdlib heuristic table".
//
// Provides best-effort {size, alignment} for common stdlib types. Variant A
// uses this when a field's type token matches a known stdlib name. The
// result triggers a STDLIB_HEURISTIC warning (always, per ADR-0005 W3) so
// consumers know the value depends on which stdlib actually compiles the user's
// binary.
//
// Variant B (libclang) ignores this table entirely — it has the real
// `clang_Type_getSizeOf`.

namespace core
{

struct StdlibTypeEntry
{
    std::size_t size = 0;
    std::size_t alignment = 1;
    // Cross-stdlib variance is high (≥ 8 bytes between libstdc++/libc++/MSVC).
    // Emit a stronger warning when set.
    bool high_variance = false;
};

namespace detail
{

// Strip leading "std::" if present, returning the bare type name.
inline std::string_view stripStdPrefix(std::string_view s)
{
    constexpr std::string_view prefix = "std::";
    if (s.size() > prefix.size() && s.substr(0, prefix.size()) == prefix)
        return s.substr(prefix.size());
    return s;
}

} // namespace detail

// Look up a stdlib type by name. Recognizes both `std::string` and `string`
// forms. The pointer size used internally varies by platform; `platform` is
// passed for accuracy on x86_32 builds.
//
// `stdlib_impl` selects between libstdc++ / libc++ / MSVC-STL columns where
// the values differ. For v1.0 we ship libstdc++ values as canonical and
// approximate other stdlibs from them; high_variance is set for entries
// that are known to diverge by 8+ bytes across stdlibs.
inline std::optional<StdlibTypeEntry> lookupStdlibType(std::string_view raw_name,
                                                       TargetPlatform platform,
                                                       StdlibImpl stdlib_impl)
{
    const std::string_view name = detail::stripStdPrefix(raw_name);

    // Pointer size on this platform.
    const std::size_t ptr_size = (platform == TargetPlatform::X86_32) ? 4 : 8;
    const std::size_t ptr_align = ptr_size;

    auto entry = [&](std::size_t size, std::size_t align, bool hv = false) {
        return StdlibTypeEntry{ size, align, hv };
    };

    // string_view: ptr + size — uniform across all stdlibs.
    if (name == "string_view")
        return entry(2 * ptr_size, ptr_align);

    // string — high variance.
    if (name == "string")
    {
        // Three words (libc++) vs. pointer + size + 16-byte SSO buffer.
        if (stdlib_impl == StdlibImpl::Libcxx)
            return entry(3 * ptr_size, ptr_align, /*hv=*/true);
        return entry(2 * ptr_size + 16, ptr_align, /*hv=*/true);
    }

    // vector<T>: three pointers — T-independent for sizing.
    if (name == "vector")
        return entry(3 * ptr_size, ptr_align);

    // shared_ptr<T>: data ptr + control block ptr.
    if (name == "shared_ptr")
        return entry(2 * ptr_size, ptr_align);

    // weak_ptr<T>: same shape.
    if (name == "weak_ptr")
        return entry(2 * ptr_size, ptr_align);

    // unique_ptr<T>: single pointer (default deleter only).
    if (name == "unique_ptr")
        return entry(ptr_size, ptr_align);

    const bool msvc = stdlib_impl == StdlibImpl::MsvcStl;
    const bool libcxx = stdlib_impl == StdlibImpl::Libcxx;

    // list<T>: sentinel node ptr × 2 + size; MSVC keeps ptr + size.
    if (name == "list")
        return entry((msvc ? 2 : 3) * ptr_size, ptr_align);
    if (name == "forward_list")
        return entry(ptr_size, ptr_align);

    // map<K,V> / set<K>: red-black tree header — high variance.
    if (name == "map" || name == "set" || name == "multimap" || name == "multiset")
        return entry((msvc ? 2 : libcxx ? 3 : 6) * ptr_size, ptr_align, /*hv=*/true);

    // unordered_*: hashtable backbone — high variance.
    if (name == "unordered_map" || name == "unordered_set" || name == "unordered_multimap" ||
        name == "unordered_multiset")
        return entry((msvc ? 8 : libcxx ? 5 : 7) * ptr_size, ptr_align, /*hv=*/true);

    // function<R(Args)>: small-object buffer + invoker + manager fn ptrs.
    if (name == "function")
    {
        if (msvc)
            return entry(ptr_size == 8 ? 64 : 40, 8, /*hv=*/true);
        if (libcxx)
            return entry(ptr_size == 8 ? 48 : 24, ptr_size == 8 ? 16 : 8, /*hv=*/true);
        return entry(4 * ptr_size, ptr_align);
    }

    // deque<T> and its default adaptors: highly stdlib-specific.
    if (name == "deque" || name == "queue" || name == "stack")
        return entry((msvc ? 5 : libcxx ? 6 : 10) * ptr_size, ptr_align, /*hv=*/true);

    if (name == "initializer_list")
        return entry(2 * ptr_size, ptr_align);
    if (name == "reference_wrapper" || name == "exception_ptr")
        return entry(ptr_size, ptr_align);

    // Threading primitives (glibc / Microsoft STL), 64-bit only.
    if (ptr_size == 8)
    {
        if (name == "mutex" || name == "recursive_mutex")
            return entry(msvc ? 80 : 40, 8, /*hv=*/true);
        if (name == "condition_variable")
            return entry(msvc ? 72 : 48, 8, /*hv=*/true);
        if (name == "thread")
            return entry(msvc ? 16 : 8, 8, /*hv=*/true);
        if (name == "any")
            return msvc     ? entry(64, 8, /*hv=*/true)
                   : libcxx ? entry(32, 16, /*hv=*/true)
                            : entry(16, 8, /*hv=*/true);
    }

    // tuple<T...> / pair / array / optional / variant — these require
    // recursing into the type parameters, which only the TypeResolver can do.
    if (name == "tuple" || name == "pair" || name == "array" || name == "optional" ||
        name == "variant")
        return std::nullopt;

    return std::nullopt;
}

} // namespace core
