// The two rexglue SDK generations this project builds against (CMakeLists.txt, THPS_P8_SDK_GENERATION): small
// spelling differences in the guest register API that a hook writes by hand. Everything larger is in
// compat/rexglue-upstream (upstream only) or behind THPS_P8_SDK_UPSTREAM at its call site.
#pragma once

namespace thps::sdk {

// CRRegister::compare (fork) / Compare (upstream): set lt/gt/eq from an integer comparison and so from XER.
template <typename T, typename Cr, typename Xer>
inline void CrCompare(Cr& cr, T left, T right, const Xer& xer) {
#if defined(THPS_P8_SDK_UPSTREAM)
  cr.template Compare<T>(left, right, xer);
#else
  cr.template compare<T>(left, right, xer);
#endif
}

// FPSCRRegister::enableFlushMode (fork) / EnableFlushMode (upstream): the guest's non-IEEE (flush) mode, as a
// generated function leaves it.
template <typename Fpscr>
inline void FpscrEnableFlushMode(Fpscr& fpscr) {
#if defined(THPS_P8_SDK_UPSTREAM)
  fpscr.EnableFlushMode();
#else
  fpscr.enableFlushMode();
#endif
}

}  // namespace thps::sdk
