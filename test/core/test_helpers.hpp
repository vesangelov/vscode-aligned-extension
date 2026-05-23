#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <gtest/gtest.h>

// Helpers for platform-parameterized layout tests — ADR-0013.

inline FieldInfo makeField(const char* name,
                           PrimitiveType type,
                           TargetPlatform platform,
                           std::size_t original_index)
{
    return FieldInfo{ name, type, getTypeInfo(type, platform), original_index };
}

struct ExpectedLayout
{
    std::size_t total_size;
    std::size_t total_alignment;
    std::size_t total_padding;
};

// Pick the expected entry by platform. The caller passes one entry per
// supported platform; the function returns the matching one.
inline ExpectedLayout expectedFor(TargetPlatform p,
                                  ExpectedLayout linux_,
                                  ExpectedLayout windows_,
                                  ExpectedLayout x86_32_)
{
    switch (p)
    {
    case TargetPlatform::X86_64_LINUX:
        return linux_;
    case TargetPlatform::X86_64_WINDOWS:
        return windows_;
    case TargetPlatform::X86_32:
        return x86_32_;
    }
    ADD_FAILURE() << "Unknown TargetPlatform value";
    return {};
}
