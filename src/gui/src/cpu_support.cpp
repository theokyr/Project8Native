#include "cpu_support.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER) && !defined(__clang__)
#include <immintrin.h>
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define THPS_CPU_SUPPORT_X86 1
#endif

namespace thps {

namespace {

enum class Word { kLeaf1Ecx, kLeaf7Ebx, kExt1Ecx };

struct Feature {
  const char* name;
  Word word;
  int bit;
};

// x86-64-v3 = v2 + AVX, AVX2, BMI1, BMI2, F16C, FMA, LZCNT, MOVBE, XSAVE. v2 (SSE3 ... POPCNT, CX16, LAHF)
// is listed too: a CPU without it has no AVX2 either, and naming AVX2 is the useful answer.
constexpr Feature kFeatures[] = {
    {"AVX2", Word::kLeaf7Ebx, 5},  {"AVX", Word::kLeaf1Ecx, 28},    {"FMA", Word::kLeaf1Ecx, 12},
    {"BMI1", Word::kLeaf7Ebx, 3},  {"BMI2", Word::kLeaf7Ebx, 8},    {"F16C", Word::kLeaf1Ecx, 29},
    {"LZCNT", Word::kExt1Ecx, 5},  {"MOVBE", Word::kLeaf1Ecx, 22},  {"XSAVE", Word::kLeaf1Ecx, 26},
    {"SSE3", Word::kLeaf1Ecx, 0},  {"SSSE3", Word::kLeaf1Ecx, 9},   {"SSE4.1", Word::kLeaf1Ecx, 19},
    {"SSE4.2", Word::kLeaf1Ecx, 20}, {"POPCNT", Word::kLeaf1Ecx, 23}, {"CX16", Word::kLeaf1Ecx, 13},
    {"LAHF", Word::kExt1Ecx, 0},
};

bool SameName(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
      return false;
  }
  return true;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

void AddMissing(CpuSupport& support, const char* name) {
  if (std::find(support.missing.begin(), support.missing.end(), name) == support.missing.end())
    support.missing.emplace_back(name);
}

}  // namespace

CpuidWords ReadCpuid() {
  CpuidWords w;
#ifdef THPS_CPU_SUPPORT_X86
  w.x86 = true;
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 0);
  w.max_leaf = unsigned(r[0]);
  if (w.max_leaf >= 1) {
    __cpuid(r, 1);
    w.leaf1_ecx = unsigned(r[2]);
  }
  if (w.max_leaf >= 7) {
    __cpuidex(r, 7, 0);
    w.leaf7_ebx = unsigned(r[1]);
  }
  __cpuid(r, int(0x80000000u));
  w.max_ext_leaf = unsigned(r[0]);
  if (w.max_ext_leaf >= 0x80000001u) {
    __cpuid(r, int(0x80000001u));
    w.ext1_ecx = unsigned(r[2]);
  }
  if (w.leaf1_ecx & (1u << 27)) w.xcr0 = _xgetbv(0);
#else
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (__get_cpuid(0, &a, &b, &c, &d)) w.max_leaf = a;
  if (w.max_leaf >= 1 && __get_cpuid(1, &a, &b, &c, &d)) w.leaf1_ecx = c;
  if (w.max_leaf >= 7 && __get_cpuid_count(7, 0, &a, &b, &c, &d)) w.leaf7_ebx = b;
  w.max_ext_leaf = __get_cpuid_max(0x80000000u, nullptr);
  if (w.max_ext_leaf >= 0x80000001u && __get_cpuid(0x80000001u, &a, &b, &c, &d)) w.ext1_ecx = c;
  if (w.leaf1_ecx & (1u << 27)) {
    // xgetbv is an XSAVE instruction, run only when OSXSAVE says the OS enabled it. Written as asm so
    // no target attribute is needed.
    unsigned lo = 0, hi = 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    w.xcr0 = (std::uint64_t(hi) << 32) | lo;
  }
#endif
#endif
  return w;
}

CpuSupport EvaluateCpuSupport(const CpuidWords& words, std::string_view forced_missing) {
  CpuSupport support;
  if (!words.x86) return support;
  support.checked = true;
  // The OS must save the AVX (YMM) state, or AVX code faults like a missing instruction.
  const bool os_avx = (words.leaf1_ecx & (1u << 27)) && (words.xcr0 & 0x6) == 0x6;
  for (const Feature& f : kFeatures) {
    const std::uint32_t value = f.word == Word::kLeaf1Ecx   ? (words.max_leaf >= 1 ? words.leaf1_ecx : 0)
                                : f.word == Word::kLeaf7Ebx ? (words.max_leaf >= 7 ? words.leaf7_ebx : 0)
                                : (words.max_ext_leaf >= 0x80000001u ? words.ext1_ecx : 0);
    bool present = (value >> f.bit) & 1u;
    const std::string_view name(f.name);
    if ((name == "AVX" || name == "AVX2" || name == "FMA" || name == "F16C") && !os_avx) present = false;
    if (!present) AddMissing(support, f.name);
  }
  while (!forced_missing.empty()) {
    const std::size_t comma = forced_missing.find(',');
    const std::string_view item = Trim(forced_missing.substr(0, comma));
    forced_missing = comma == std::string_view::npos ? std::string_view{} : forced_missing.substr(comma + 1);
    for (const Feature& f : kFeatures) {
      if (SameName(item, f.name)) AddMissing(support, f.name);
    }
  }
  // AVX2 names the requirement for a player; keep it first.
  std::stable_partition(support.missing.begin(), support.missing.end(),
                        [](const std::string& n) { return n == "AVX2"; });
  return support;
}

CpuSupport DetectCpuSupport() {
  const char* forced = std::getenv("THPS_P8_CPU_MISSING");
  return EvaluateCpuSupport(ReadCpuid(), forced ? std::string_view(forced) : std::string_view{});
}

std::string CpuRefusalSentence(const CpuSupport& support) {
  if (support.ok()) return {};
  std::string list;
  if (support.missing.front() == "AVX2") {
    list = "AVX2";
  } else {
    for (std::size_t i = 0; i < support.missing.size(); ++i) {
      if (i) list += i + 1 == support.missing.size() ? " and " : ", ";
      list += support.missing[i];
    }
  }
  return "This CPU lacks " + list + ", which Project 8 Native requires.";
}

}  // namespace thps
