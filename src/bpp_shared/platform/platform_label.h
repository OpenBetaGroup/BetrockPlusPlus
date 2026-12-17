/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once

// Platform
#if defined(_WIN32) || defined(_WIN64)
#define PLATFORM_NAME "Windows"
#elif defined(__APPLE__)
#define PLATFORM_NAME "macOS"
#elif defined(__ANDROID__)
#define PLATFORM_NAME "Android"
#elif defined(__HAIKU__)
#define PLATFORM_NAME "Haiku"
#elif defined(__linux__)
#define PLATFORM_NAME "Linux"
#elif defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#define PLATFORM_NAME "BSD"
#elif defined(__sun)
#define PLATFORM_NAME "Solaris"
#elif defined(__unix__) || defined(__unix)
#define PLATFORM_NAME "Unix"
#elif defined(__SWITCH__)
#define PLATFORM_NAME "Nintendo Switch"
#elif defined(__3DS__)
#define PLATFORM_NAME "Nintendo 3DS"
#elif defined(PS2)
#define PLATFORM_NAME "PlayStation 2"
#elif defined(PS3)
#define PLATFORM_NAME "PlayStation 3"
#elif defined(__serenity__)
#define PLATFORM_NAME "SerenityOS"
#else
#define PLATFORM_NAME "Unknown Platform"
#endif

// CPU Architecture
#if defined(__x86_64__) || defined(_M_X64)
#define ARCH_NAME "x86_64"
#elif defined(__i386__) || defined(_M_IX86)
#define ARCH_NAME "x86"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define ARCH_NAME "ARM64"
#elif defined(__arm__) || defined(_M_ARM)
#define ARCH_NAME "ARM"
#elif defined(__riscv)
#if defined(__riscv_xlen) && __riscv_xlen == 64
#define ARCH_NAME "RISC-V 64"
#elif defined(__riscv_xlen) && __riscv_xlen == 32
#define ARCH_NAME "RISC-V 32"
#else
#define ARCH_NAME "RISC-V"
#endif
#elif defined(__powerpc64__) || defined(__ppc64__)
#define ARCH_NAME "PowerPC64"
#elif defined(__powerpc__) || defined(__ppc__)
#define ARCH_NAME "PowerPC"
#elif defined(__mips64)
#define ARCH_NAME "MIPS64"
#elif defined(__mips__)
#define ARCH_NAME "MIPS"
#elif defined(__sparc_v9__)
#define ARCH_NAME "SPARC64"
#elif defined(__sparc__)
#define ARCH_NAME "SPARC"
#elif defined(__loongarch64)
#define ARCH_NAME "LoongArch64"
#elif defined(__m68k__)
#define ARCH_NAME "Motorola 68k"
#elif defined(__wasm64__)
#define ARCH_NAME "WebAssembly 64"
#elif defined(__wasm32__)
#define ARCH_NAME "WebAssembly 32"
#elif defined(__AVR__)
#define ARCH_NAME "AVR"
#else
#define ARCH_NAME "Unknown Arch"
#endif

// Build type
#ifdef NDEBUG
#define BUILD_MODE "Release"
#else
#define BUILD_MODE "Debug"
#endif