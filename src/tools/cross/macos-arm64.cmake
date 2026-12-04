# Cross toolchain: macOS arm64 (Apple Silicon) from a Linux host with upstream LLVM (clang + ld64.lld + llvm-* tools).
#
# Inputs (environment, so try_compile projects see the same values):
#   THP8_MAC_SDK      macOS SDK copied from a Mac (/Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk)
#   THP8_MAC_RT       libclang_rt.osx.a (darwin compiler-rt builtins: ___isPlatformVersionAtLeast for @available, etc.;
#                     a Linux LLVM ships none, so it is copied from the Mac's Homebrew llvm)
#   THP8_MAC_PREFIX   optional: prefix of cross-built dependencies (SDL3, FreeType, Vulkan loader); searched for packages/libraries
#   THP8_MAC_MIN      optional: deployment target (default 14.0). Every language gets -Werror=unguarded-availability(-new): an API newer
#                     than the target is a compile error unless it is behind @available / __builtin_available.
#
# recomp/tools/cross/macos_build.sh sets all of them. Signing is not done here: ld64.lld writes an ad-hoc signature, any later
# install_name_tool/strip invalidates it, and the packager re-signs every Mach-O on a Mac (codesign --force --sign -) after its last mutation.
# The first configure records the inputs in the cache; a regeneration from a plain `ninja` (no environment) takes them from there and
# puts them back into this process's environment, which try_compile projects inherit.
foreach(_thp8_var THP8_MAC_SDK THP8_MAC_RT THP8_MAC_PREFIX THP8_MAC_MIN)
  if(DEFINED ENV{${_thp8_var}})
    set(${_thp8_var} "$ENV{${_thp8_var}}" CACHE STRING "macos-arm64.cmake input" FORCE)
  elseif(DEFINED ${_thp8_var})
    set(ENV{${_thp8_var}} "${${_thp8_var}}")
  endif()
endforeach()

set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_SYSTEM_PROCESSOR arm64)
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)

if(NOT DEFINED ENV{THP8_MAC_SDK} OR NOT IS_DIRECTORY "$ENV{THP8_MAC_SDK}")
  message(FATAL_ERROR "macos-arm64.cmake: set THP8_MAC_SDK to a macOS SDK directory (got '$ENV{THP8_MAC_SDK}')")
endif()
set(CMAKE_OSX_SYSROOT "$ENV{THP8_MAC_SDK}" CACHE PATH "" FORCE)
set(_thp8_mac_min "$ENV{THP8_MAC_MIN}")
if(NOT _thp8_mac_min)
  set(_thp8_mac_min 14.0)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET "${_thp8_mac_min}" CACHE STRING "Minimum macOS version" FORCE)

set(_thp8_target arm64-apple-macos${_thp8_mac_min})
foreach(lang C CXX OBJC OBJCXX ASM)
  set(CMAKE_${lang}_COMPILER_TARGET ${_thp8_target})
endforeach()
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_OBJC_COMPILER clang)
set(CMAKE_OBJCXX_COMPILER clang++)
set(CMAKE_ASM_COMPILER clang)

# The SDK's libc++ headers, not the host's: clang searches <clang dir>/../include/c++/v1 (Arch's libc++, a newer ABI with symbols
# the Mac's /usr/lib/libc++.1.dylib does not export, e.g. std::__1::__atomic_notify_all_global_table) ahead of the sysroot.
set(_thp8_availability "-Werror=unguarded-availability -Werror=unguarded-availability-new")
set(CMAKE_C_FLAGS_INIT "${_thp8_availability}")
set(CMAKE_OBJC_FLAGS_INIT "${_thp8_availability}")
set(CMAKE_CXX_FLAGS_INIT "-stdlib++-isystem $ENV{THP8_MAC_SDK}/usr/include/c++/v1 ${_thp8_availability}")
set(CMAKE_OBJCXX_FLAGS_INIT "-stdlib++-isystem $ENV{THP8_MAC_SDK}/usr/include/c++/v1 ${_thp8_availability}")

find_program(_thp8_ar llvm-ar REQUIRED)
find_program(_thp8_ranlib llvm-ranlib REQUIRED)
find_program(_thp8_int llvm-install-name-tool REQUIRED)
find_program(_thp8_otool llvm-otool REQUIRED)
find_program(_thp8_lipo llvm-lipo REQUIRED)
find_program(_thp8_strip llvm-strip REQUIRED)
find_program(_thp8_nm llvm-nm REQUIRED)
set(CMAKE_AR "${_thp8_ar}" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB "${_thp8_ranlib}" CACHE FILEPATH "" FORCE)
set(CMAKE_INSTALL_NAME_TOOL "${_thp8_int}" CACHE FILEPATH "" FORCE)
set(CMAKE_OTOOL "${_thp8_otool}" CACHE FILEPATH "" FORCE)
set(CMAKE_LIPO "${_thp8_lipo}" CACHE FILEPATH "" FORCE)
set(CMAKE_STRIP "${_thp8_strip}" CACHE FILEPATH "" FORCE)
set(CMAKE_NM "${_thp8_nm}" CACHE FILEPATH "" FORCE)

# ld64.lld through the clang driver. -platform_version comes from the target triple and the SDK.
set(_thp8_link "-fuse-ld=lld")
if(DEFINED ENV{THP8_MAC_RT} AND EXISTS "$ENV{THP8_MAC_RT}")
  string(APPEND _thp8_link " $ENV{THP8_MAC_RT}")
endif()
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_thp8_link}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_thp8_link}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_thp8_link}")

# Search the SDK and the cross dependency prefix for libraries / headers / packages, never for programs (those run on this host).
set(CMAKE_FIND_ROOT_PATH "$ENV{THP8_MAC_SDK}")
# THP8_MAC_PREFIX may be a colon-separated list (dependency prefix, SDK install prefix, ...). Everything a cross build links must be
# under one of these roots: ONLY below keeps the Linux host's /usr (its libz.a, its SDL3) out of every find_*.
if(DEFINED ENV{THP8_MAC_PREFIX})
  string(REPLACE ":" ";" _thp8_prefixes "$ENV{THP8_MAC_PREFIX}")
  foreach(_p IN LISTS _thp8_prefixes)
    if(IS_DIRECTORY "${_p}")
      list(APPEND CMAKE_FIND_ROOT_PATH "${_p}")
    endif()
  endforeach()
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_FRAMEWORK LAST)
