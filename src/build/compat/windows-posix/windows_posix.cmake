# Windows port: the POSIX shim (this directory) for a standalone CMake project of the game tree (the translators). Include on WIN32
# only, after project(); then thp8_windows_posix(<target>) gives a target the include path, the implementation and binmode.obj.
set(THP8_WINDOWS_POSIX_DIR "${CMAKE_CURRENT_LIST_DIR}")
add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
function(thp8_windows_posix target)
  target_include_directories(${target} BEFORE PRIVATE "${THP8_WINDOWS_POSIX_DIR}")
  target_sources(${target} PRIVATE "${THP8_WINDOWS_POSIX_DIR}/thp8_posix_win32.cpp")
  target_link_libraries(${target} PRIVATE synchronization bcrypt ws2_32)
  get_target_property(_type ${target} TYPE)
  if(_type STREQUAL "EXECUTABLE" AND DEFINED THP8_XWIN)
    target_link_options(${target} PRIVATE "${THP8_XWIN}/crt/lib/x86_64/binmode.obj")
  endif()
endfunction()
