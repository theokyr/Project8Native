#pragma once
// The x86 intrinsics the player and renderer hot paths use (SSE2 loads / non-temporal stores / sfence, rdtsc, pause), for every host.
//
// x86-64 (Linux, Windows): exactly the headers the sources included before; nothing changes there.
// arm64 (macOS Apple Silicon): the handful the non-x86-guarded code uses, on NEON and the arm64 system registers:
//   __m128i, _mm_load(u)_si128, _mm_setzero_si128   a 16-byte NEON vector and its plain loads
//   _mm_stream_si128                                 a plain store (no write-combining memory on this path)
//   _mm_sfence / __builtin_ia32_sfence               DMB ISHST (stores before the publish)
//   __rdtsc / __builtin_ia32_rdtscp                  the generic timer CNTVCT_EL0 (24 MHz on Apple Silicon; every caller calibrates
//                                                    ticks against steady_clock or only compares them, never assumes a frequency)
//   __builtin_ia32_pause                             YIELD (the spin-wait hint)
//   __builtin_ia32_lfence                            ISB (orders the timer read like LFENCE orders RDTSC)
// Also force-included on Apple (recomp/build/CMakeLists.txt), so files that call the builtins without an include get them too.
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#include <x86intrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#include <cstdint>
typedef uint8x16_t __m128i;
static inline __m128i _mm_loadu_si128(const __m128i* p) noexcept { return vld1q_u8(reinterpret_cast<const std::uint8_t*>(p)); }
static inline __m128i _mm_load_si128(const __m128i* p) noexcept { return vld1q_u8(reinterpret_cast<const std::uint8_t*>(p)); }
static inline __m128i _mm_setzero_si128() noexcept { return vdupq_n_u8(0); }
static inline void _mm_stream_si128(__m128i* p, __m128i v) noexcept { vst1q_u8(reinterpret_cast<std::uint8_t*>(p), v); }
typedef uint8x16x2_t __m256i;
static inline __m256i _mm256_loadu_si256(const __m256i* p) noexcept { return vld1q_u8_x2(reinterpret_cast<const std::uint8_t*>(p)); }
static inline void _mm256_stream_si256(__m256i* p, __m256i v) noexcept { vst1q_u8_x2(reinterpret_cast<std::uint8_t*>(p), v); }
static inline void _mm_sfence() noexcept { __builtin_arm_dmb(0xA); }
static inline std::uint64_t __rdtsc() noexcept {
  std::uint64_t ticks;
  asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
  return ticks;
}
static inline std::uint64_t thps_arm64_rdtscp(unsigned int* aux) noexcept {
  if (aux) *aux = 0;
  __builtin_arm_isb(15);
  return __rdtsc();
}
#define __builtin_ia32_pause() __builtin_arm_yield()
#define __builtin_ia32_lfence() __builtin_arm_isb(15)
#define __builtin_ia32_sfence() __builtin_arm_dmb(0xA)
#define __builtin_ia32_rdtscp(aux) thps_arm64_rdtscp(aux)
#else
#error "host_arch_compat.h: unsupported host architecture"
#endif
