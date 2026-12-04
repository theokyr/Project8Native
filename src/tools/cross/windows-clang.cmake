# Cross-compile to Windows x86-64 (MSVC ABI) with clang's GNU driver and lld-link, against an xwin sysroot.
# windows-msvc.cmake (clang-cl, from v0.3.0)
# stays for reference: clang-cl ignores the GNU flags the SDK relies on (-ffp-model=strict among them).
#
# The compilers are the wrappers in bin/ (they set INCLUDE / LIB for the sysroot). -DTHP8_XWIN=<dir> or the
# THP8_XWIN environment variable selects the sysroot; the wrappers read the environment, so keep them equal.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

get_filename_component(_thp8_cross_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
if(NOT DEFINED THP8_XWIN)
  if(DEFINED ENV{THP8_XWIN})
    set(THP8_XWIN "$ENV{THP8_XWIN}")
  else()
    message(FATAL_ERROR "Set -DTHP8_XWIN=<sysroot> or the THP8_XWIN environment variable (setup_windows_sysroot.sh makes one)")
  endif()
endif()
if(NOT EXISTS "${THP8_XWIN}/crt/include/vcruntime.h")
  message(FATAL_ERROR "No Windows sysroot at ${THP8_XWIN} (recomp/tools/cross/setup_windows_sysroot.sh)")
endif()

set(CMAKE_C_COMPILER "${_thp8_cross_dir}/bin/clang-win")
set(CMAKE_CXX_COMPILER "${_thp8_cross_dir}/bin/clang++-win")
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_MT llvm-mt)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_LINKER lld-link)

# The release DLL CRT for everything (xwin ships no debug CRT); the package carries msvcp140 / vcruntime140 app-local.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
# 128-bit division helpers (__udivti3 etc.): no Windows compiler-rt on a Linux host. setup_windows_sysroot.sh builds it.
# Named on the link line of every linked target (the platform module overwrites CMAKE_<LANG>_STANDARD_LIBRARIES_INIT).
if(EXISTS "${THP8_XWIN}/lib/thps_msvc_compat.lib")
  set(CMAKE_EXE_LINKER_FLAGS_INIT "${THP8_XWIN}/lib/thps_msvc_compat.lib")
  set(CMAKE_SHARED_LINKER_FLAGS_INIT "${THP8_XWIN}/lib/thps_msvc_compat.lib")
  set(CMAKE_MODULE_LINKER_FLAGS_INIT "${THP8_XWIN}/lib/thps_msvc_compat.lib")
endif()

# THP8_WIN_DEPS: the cross-built third-party prefix (SDL3, FreeType, RmlUi, zlib); the sysroot carries vulkan/ (headers + import lib).
set(CMAKE_FIND_ROOT_PATH "${THP8_XWIN}" "${THP8_XWIN}/vulkan" ${THP8_WIN_DEPS})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
