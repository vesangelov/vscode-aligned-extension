#pragma once

// Hint to the optimizer that this point is unreachable. Used after
// assert(false) in switch defaults / impossible-enum-value paths so release
// builds get tight codegen without UB warnings. Portable across GCC, Clang,
// and MSVC. See ADR-0007 §"Portable utilities".
//
// When the project migrates to C++23, replace with std::unreachable() and
// delete this macro.
#if defined(__GNUC__) || defined(__clang__)
    #define STRUCT_ALIGN_UNREACHABLE() __builtin_unreachable()
#elif defined(_MSC_VER)
    #define STRUCT_ALIGN_UNREACHABLE() __assume(0)
#else
    #define STRUCT_ALIGN_UNREACHABLE() ((void)0)
#endif
