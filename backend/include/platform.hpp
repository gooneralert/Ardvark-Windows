#pragma once
// Windows x64 platform prelude for ardvark-win.

#if !defined(_WIN32) || !defined(_M_X64)
#error "ardvark-win builds for Windows x64 only"
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>

// POSIX type names that the portable sources still use.
using pid_t = int32_t;
using cpu_type_t = int32_t;
inline constexpr cpu_type_t CPU_TYPE_X86_64 = 0x01000007;
