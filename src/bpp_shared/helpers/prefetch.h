/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once

#if defined(_MSC_VER) && !defined(__clang__)
#if defined(_M_ARM64) || defined(_M_ARM)
#include <intrin.h>
#else
#include <xmmintrin.h>
#endif
#endif

// Hint the CPU to start loading the cache line holding _p
inline void Prefetch(const void* _p) {
#if defined(_MSC_VER) && !defined(__clang__)
#if defined(_M_ARM64) || defined(_M_ARM)
	__prefetch(_p); // MSVC on ARM
#else
	_mm_prefetch(static_cast<const char*>(_p), _MM_HINT_T0); // MSVC on x86 / x64
#endif
#elif defined(__GNUC__) || defined(__clang__)
	__builtin_prefetch(_p, 0, 3); // GCC, Clang, clang-cl
#else
	(void)_p; // unknown compiler: no-op
#endif
}