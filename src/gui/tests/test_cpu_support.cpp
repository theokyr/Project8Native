#include "../src/cpu_support.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "cpu_support_test: " << message << '\n';
    ++failures;
  }
}

using namespace thps;

constexpr std::uint32_t Bit(int n) { return 1u << n; }

// A Zen 2 / Haswell-class CPU with the OS saving AVX state: everything x86-64-v3 needs.
CpuidWords V3Cpu() {
  CpuidWords w;
  w.x86 = true;
  w.max_leaf = 0x10;
  w.max_ext_leaf = 0x80000008u;
  w.leaf1_ecx = Bit(0) | Bit(9) | Bit(12) | Bit(13) | Bit(19) | Bit(20) | Bit(22) | Bit(23) | Bit(26) | Bit(27) |
                Bit(28) | Bit(29);
  w.leaf7_ebx = Bit(3) | Bit(5) | Bit(8);
  w.ext1_ecx = Bit(0) | Bit(5);
  w.xcr0 = 0x7;
  return w;
}

}  // namespace

int main() {
  const std::string kAvx2 = "This CPU lacks AVX2, which Project 8 Native requires.";

  {
    const CpuSupport s = EvaluateCpuSupport(V3Cpu());
    Check(s.checked && s.ok(), "a v3 CPU passes");
    Check(CpuRefusalSentence(s).empty(), "no sentence for a v3 CPU");
  }
  {
    // Sandy/Ivy Bridge: AVX, no AVX2/FMA/BMI/LZCNT/MOVBE.
    CpuidWords w = V3Cpu();
    w.leaf7_ebx = 0;
    w.leaf1_ecx &= ~(Bit(12) | Bit(22));
    w.ext1_ecx &= ~Bit(5);
    const CpuSupport s = EvaluateCpuSupport(w);
    Check(!s.ok() && s.missing.front() == "AVX2", "an AVX-only CPU is missing AVX2 first");
    Check(CpuRefusalSentence(s) == kAvx2, "an AVX-only CPU gets the AVX2 sentence");
  }
  {
    // A CPU with max leaf below 7 (no structured extended features at all).
    CpuidWords w = V3Cpu();
    w.max_leaf = 6;
    Check(CpuRefusalSentence(EvaluateCpuSupport(w)) == kAvx2, "max leaf 6 means no AVX2");
  }
  {
    // AVX2 in cpuid, but the OS does not save YMM state.
    CpuidWords w = V3Cpu();
    w.xcr0 = 0x3;
    Check(CpuRefusalSentence(EvaluateCpuSupport(w)) == kAvx2, "AVX state off in XCR0 means no AVX2");
    w = V3Cpu();
    w.leaf1_ecx &= ~Bit(27);
    w.xcr0 = 0;
    Check(CpuRefusalSentence(EvaluateCpuSupport(w)) == kAvx2, "OSXSAVE clear means no AVX2");
  }
  {
    // AVX2 present, MOVBE and LZCNT missing: those are named.
    CpuidWords w = V3Cpu();
    w.leaf1_ecx &= ~Bit(22);
    w.ext1_ecx &= ~Bit(5);
    const std::string sentence = CpuRefusalSentence(EvaluateCpuSupport(w));
    Check(sentence == "This CPU lacks LZCNT and MOVBE, which Project 8 Native requires.", "names the missing v3 features: " + sentence);
  }
  {
    // The test override: forces the missing branch on a v3 CPU, case-insensitive, unknown names ignored.
    const CpuSupport s = EvaluateCpuSupport(V3Cpu(), " avx2 ,bogus");
    Check(!s.ok() && s.missing.size() == 1 && s.missing.front() == "AVX2", "THPS_P8_CPU_MISSING=avx2 forces AVX2 missing");
    Check(CpuRefusalSentence(s) == kAvx2, "the forced branch gives the AVX2 sentence");
    Check(EvaluateCpuSupport(V3Cpu(), "bogus").ok(), "an unknown name forces nothing");
  }
  {
    // Not an x86 CPU (an arm64 build): nothing to check, nothing refused.
    const CpuSupport s = EvaluateCpuSupport(CpuidWords{}, "avx2");
    Check(!s.checked && s.ok(), "a non-x86 build is not refused");
  }
  {
    // This machine: the check runs and says something consistent.
    const CpuSupport s = EvaluateCpuSupport(ReadCpuid());
#if defined(__x86_64__) || defined(_M_X64)
    Check(s.checked, "this x86-64 machine is checked");
#endif
    std::cout << "cpu_support_test: this CPU " << (s.ok() ? "has x86-64-v3" : CpuRefusalSentence(s)) << '\n';
  }
  if (failures) return 1;
  std::cout << "cpu_support_test: ok\n";
  return 0;
}
