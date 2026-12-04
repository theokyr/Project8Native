// std::from_chars for float / double, usable below macOS 26.
//
// Apple's libc++ ships the floating-point std::from_chars overloads only from macOS 26.0 on
// (availability-marked: a call is a compile error at a lower deployment target). The macOS
// package supports macOS 14 and later, so on Apple this parses with strtod_l / strtof_l in a
// "C" locale instead, after scanning exactly the grammar std::from_chars accepts
// (std::chars_format::general):
//
//   - no leading whitespace, no leading '+'; an optional '-'
//   - "inf" / "infinity" / "nan" / "nan(n-char-sequence)", case-insensitive
//   - otherwise digits with an optional '.', at least one digit; an exponent (e|E, optional sign,
//     at least one digit) only when it is complete ("1e" matches "1")
//   - no hexadecimal form: "0x1p3" matches "0", as std::from_chars does
//
// Result as Apple libc++'s std::from_chars (macOS 26, checked on the Mac by the test below): no match -> {first, invalid_argument},
// value untouched; a match that overflows to infinity or underflows to zero -> {end of match, result_out_of_range} with value set
// to that +-inf / +-0 (libstdc++ leaves value untouched there instead; callers check ec); otherwise {end of match, errc{}}.
// Subnormal results are values, not errors.
//
// Everywhere else (Linux, Windows) this is std::from_chars itself, unchanged. THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS=1 forces the
// portable path elsewhere too (recomp/tools/macos/tests/float_from_chars_test.cpp compares it with a library std::from_chars).
#pragma once

#if !defined(THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS)
#if defined(__APPLE__)
#define THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS 1
#else
#define THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS 0
#endif
#endif

#include <charconv>
#include <system_error>
#include <type_traits>

#if THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS
#include <cerrno>
#include <clocale>
#include <cstdlib>
#include <limits>
#include <string>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#endif

namespace thps::text {

#if THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS
namespace detail {

inline bool MatchFold(const char* p, const char* last, const char* word) {
  for (; *word; ++word, ++p) {
    if (p == last) return false;
    char c = *p;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != *word) return false;
  }
  return true;
}

inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

enum class Special { kNone, kInfinity, kNan };

// The end of the longest prefix of [first, last) in std::from_chars' general grammar, or first.
inline const char* ScanFloat(const char* first, const char* last, Special* special) {
  const char* p = first;
  *special = Special::kNone;
  if (p != last && *p == '-') ++p;
  if (MatchFold(p, last, "inf")) {
    *special = Special::kInfinity;
    p += 3;
    if (MatchFold(p, last, "inity")) p += 5;
    return p;
  }
  if (MatchFold(p, last, "nan")) {
    *special = Special::kNan;
    p += 3;
    if (p != last && *p == '(') {
      const char* q = p + 1;
      while (q != last && (IsDigit(*q) || *q == '_' || (*q >= 'a' && *q <= 'z') ||
                           (*q >= 'A' && *q <= 'Z')))
        ++q;
      if (q != last && *q == ')') p = q + 1;
    }
    return p;
  }
  int digits = 0;
  while (p != last && IsDigit(*p)) ++p, ++digits;
  if (p != last && *p == '.') {
    ++p;
    while (p != last && IsDigit(*p)) ++p, ++digits;
  }
  if (digits == 0) return first;
  if (p != last && (*p == 'e' || *p == 'E')) {
    const char* q = p + 1;
    if (q != last && (*q == '+' || *q == '-')) ++q;
    if (q != last && IsDigit(*q)) {
      while (q != last && IsDigit(*q)) ++q;
      p = q;
    }
  }
  return p;
}

inline locale_t CLocale() {
  static const locale_t c_locale = newlocale(LC_ALL_MASK, "C", nullptr);
  return c_locale;
}

}  // namespace detail
#endif

template <typename T>
inline std::from_chars_result FloatFromChars(const char* first, const char* last, T& value) {
  static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>,
                "FloatFromChars: float or double");
#if THPS_TEXT_PORTABLE_FLOAT_FROM_CHARS
  detail::Special special = detail::Special::kNone;
  const char* const end_of_match = detail::ScanFloat(first, last, &special);
  if (end_of_match == first) return {first, std::errc::invalid_argument};
  // inf / nan directly: strtod's nan(n-char-sequence) grammar is the C library's, not the standard's.
  if (special != detail::Special::kNone) {
    const T magnitude = special == detail::Special::kInfinity ? std::numeric_limits<T>::infinity()
                                                              : std::numeric_limits<T>::quiet_NaN();
    value = *first == '-' ? -magnitude : magnitude;
    return {end_of_match, std::errc{}};
  }
  const locale_t c_locale = detail::CLocale();
  if (!c_locale) return {first, std::errc::invalid_argument};
  // strtod needs a terminated string; the copy holds exactly the matched text, so strtod cannot
  // read further than std::from_chars would (no hex continuation, no trailing bytes).
  const std::string text(first, end_of_match);
  char* end = nullptr;
  const int saved_errno = errno;
  errno = 0;
  T parsed;
  if constexpr (std::is_same_v<T, float>) {
    parsed = strtof_l(text.c_str(), &end, c_locale);
  } else {
    parsed = strtod_l(text.c_str(), &end, c_locale);
  }
  const bool range_error = errno == ERANGE;
  errno = saved_errno;
  if (end != text.c_str() + text.size()) return {first, std::errc::invalid_argument};
  if (range_error && (parsed == T(0) || parsed > std::numeric_limits<T>::max() ||
                      parsed < -std::numeric_limits<T>::max())) {
    value = parsed;  // Apple libc++ stores the rounded result (+-inf, +-0) with result_out_of_range
    return {end_of_match, std::errc::result_out_of_range};
  }
  value = parsed;
  return {end_of_match, std::errc{}};
#else
  return std::from_chars(first, last, value);
#endif
}

}  // namespace thps::text
