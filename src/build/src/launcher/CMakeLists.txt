# thps_p8_launch - the process supervisor, as a standalone project.
#
# It is also built as a target of the game's CMakeLists, which is convenient
# when you have an SDK and a dump. This file exists because the supervisor's
# whole design property is that it must still build and run when the game does
# not - that is precisely when it is most needed - and a build that can only be
# configured alongside the game does not hold that property in practice.
#
# It links no SDK. The shared settings parser/projection remains standard
# library only and is compiled here so restart refresh uses the same schema as
# the GUI and title adapter.
#
#   cmake -S src/game/src/launcher -B build/supervisor -G Ninja

cmake_minimum_required(VERSION 3.24)
project(thps_p8_launch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# A console application on Windows, deliberately: it is a CLI wrapper and
# --check --json writes to stdout.
add_executable(thps_p8_launch
  main.cpp
  shader_selection.cpp
  shader_profile_capture.cpp
  owned_process.cpp
  shader_prelaunch_prepare.cpp
  stage_arguments.cpp
  ../../../gui/src/native_translation_set.cpp
  platform.h
  platform_linux.inc
  platform_windows.inc
  platform_apple.inc
  platform_generic.inc
  ../../../gui/src/profile_catalog.cpp
  ../../../gui/src/program_version.cpp
  ../../../gui/src/profile_paths.cpp
  ../../../gui/src/launcher_settings_model.cpp
  ../../../gui/src/setting_schema.cpp
  ../../../gui/src/settings.cpp
  ../../../gui/src/settings_authority.cpp
  ../../../gui/src/settings_evidence_ledger.cpp
  ../../../gui/src/settings_menu_session.cpp
  ../../../gui/src/settings_store.cpp
  ../../../gui/src/settings_transaction.cpp
  ../../../gui/src/runtime_launch_settings.cpp)
target_include_directories(thps_p8_launch PRIVATE ../../../gui/src)

include(CTest)
if(BUILD_TESTING AND UNIX)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME launcher_restart_supervisor
    COMMAND Python3::Interpreter
      ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/launcher_restart_supervisor_test.py
      $<TARGET_FILE:thps_p8_launch>)
  add_test(NAME launcher_stage_arguments_supervisor
    COMMAND Python3::Interpreter
      ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/launcher_stage_arguments_supervisor_test.py
      $<TARGET_FILE:thps_p8_launch>)
  add_test(NAME launcher_native_translation_preflight
    COMMAND Python3::Interpreter
      ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/launcher_native_translation_preflight_test.py
      $<TARGET_FILE:thps_p8_launch>)
  add_test(NAME launcher_shader_selection_supervisor
    COMMAND Python3::Interpreter
      ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/launcher_shader_selection_supervisor_test.py
      $<TARGET_FILE:thps_p8_launch>)
endif()
if(BUILD_TESTING)
  add_executable(thps_p8_launcher_shader_selection_test
    ../../tests/launcher_shader_selection_test.cpp shader_selection.cpp)
  target_include_directories(thps_p8_launcher_shader_selection_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(thps_p8_launcher_shader_selection_test PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
  add_test(NAME launcher_shader_selection COMMAND thps_p8_launcher_shader_selection_test)
  add_executable(thps_p8_launcher_shader_profile_capture_test
    ../../tests/launcher_shader_profile_capture_test.cpp shader_profile_capture.cpp owned_process.cpp)
  target_include_directories(thps_p8_launcher_shader_profile_capture_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(thps_p8_launcher_shader_profile_capture_test PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
  add_test(NAME launcher_shader_profile_capture COMMAND thps_p8_launcher_shader_profile_capture_test)
  add_executable(thps_p8_launcher_owned_process_test
    ../../tests/owned_process_test.cpp owned_process.cpp)
  add_test(NAME launcher_owned_process COMMAND thps_p8_launcher_owned_process_test)
  add_executable(thps_p8_launcher_shader_prelaunch_prepare_test
    ../../tests/launcher_shader_prelaunch_prepare_test.cpp shader_prelaunch_prepare.cpp
    shader_selection.cpp owned_process.cpp)
  target_include_directories(thps_p8_launcher_shader_prelaunch_prepare_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(thps_p8_launcher_shader_prelaunch_prepare_test PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
  add_test(NAME launcher_shader_prelaunch_prepare COMMAND thps_p8_launcher_shader_prelaunch_prepare_test)
endif()

# Keep the builder's home directory out of the binary: __FILE__ bakes absolute
# paths into string literals that stripping does not remove. clang-cl ignores
# the GNU spelling with only a warning, so Windows needs the passthrough.
if(MSVC)
  target_compile_options(thps_p8_launch PRIVATE "/clang:-ffile-prefix-map=$ENV{HOME}=.")
  target_link_options(thps_p8_launch PRIVATE "/PDBALTPATH:%_PDB%")
else()
  target_compile_options(thps_p8_launch PRIVATE "-ffile-prefix-map=$ENV{HOME}=.")
endif()
