// Does this CPU run the game? The game, its translator and its pipeline cook are built for x86-64-v3
// (AVX2, FMA, BMI1/2, F16C, LZCNT, MOVBE); on an older CPU they die on the first such instruction with
// SIGILL and no message. The launcher is built for baseline x86-64 and asks first, with cpuid, so the
// player gets one sentence instead and nothing that needs v3 is started.
//
// This file and cpu_support.cpp must stay free of any instruction above baseline x86-64: no -march flag
// for them, no intrinsics past cpuid/xgetbv (tests/test_cpu_support_isa.sh checks the object).
//
// THPS_P8_CPU_MISSING=<name>[,<name>...] (e.g. avx2) marks features missing for tests. It can only take
// features away, never supply one the CPU lacks.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// Raw cpuid/xgetbv words, so tests can feed any CPU.
struct CpuidWords {
  bool x86 = false;          // false: not an x86-64 CPU (nothing to check here)
  std::uint32_t max_leaf = 0;
  std::uint32_t max_ext_leaf = 0;
  std::uint32_t leaf1_ecx = 0;
  std::uint32_t leaf7_ebx = 0;
  std::uint32_t ext1_ecx = 0;
  std::uint64_t xcr0 = 0;     // 0 when OSXSAVE is clear
};

struct CpuSupport {
  bool checked = false;               // false on a CPU this check does not apply to
  std::vector<std::string> missing;   // feature names, AVX2 first when it is missing
  [[nodiscard]] bool ok() const { return missing.empty(); }
};

// Reads this CPU. Baseline instructions only.
[[nodiscard]] CpuidWords ReadCpuid();

// x86-64-v3 features absent from `words`, then the names in `forced_missing` (comma separated,
// case-insensitive; unknown names are ignored).
[[nodiscard]] CpuSupport EvaluateCpuSupport(const CpuidWords& words,
                                            std::string_view forced_missing = {});

// ReadCpuid + EvaluateCpuSupport with THPS_P8_CPU_MISSING.
[[nodiscard]] CpuSupport DetectCpuSupport();

// The one sentence the player sees: "This CPU lacks AVX2, which Project 8 Native requires." Empty when
// nothing is missing.
[[nodiscard]] std::string CpuRefusalSentence(const CpuSupport& support);

}  // namespace thps
