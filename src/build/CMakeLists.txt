# thps_p8 - ReXGlue Recompiled Project
#
# SDK boilerplate: ../config/generated/rexglue.cmake (fork SDK) or rexglue_project (upstream SDK), see below.

cmake_minimum_required(VERSION 3.25)
project(thps_p8 LANGUAGES CXX)

option(THPS_NATIVE_REPLACEMENT
       "Compile the native replacement draw path (R-C hook and guest-output probe) independently of
       the diagnostics" ON)
option(THPS_PERF_DIAGNOSTICS
       "Compile invasive title/backend performance census hooks" OFF)
option(THPS_TITLE_STATE_DIAGNOSTICS
       "Compile the evidence-bound title-state trace hook" OFF)
option(THPS_UI_GEOMETRY_DIAGNOSTICS
       "Compile bounded read-only retail UI event snapshots (not player input)" OFF)
option(THPS_FIXED_ITERATION_EXPERIMENT
       "Compile opt-in natural Main-loop pacing and phase experiments" OFF)
option(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS
       "Compile bounded job/resource retirement event journal for crash diagnosis" OFF)
if(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
    if(THPS_FIXED_ITERATION_EXPERIMENT OR THPS_PERF_DIAGNOSTICS)
        message(FATAL_ERROR "Resource retirement diagnosis needs its own build; fixed-iteration/perf hooks own the same worker functions")
    endif()
    set_property(SOURCE src/main.cpp src/title_state_product_bridge.cpp
                 src/title_state_link_override.cpp APPEND PROPERTY
                 COMPILE_DEFINITIONS THPS_RESOURCE_RETIREMENT_DIAGNOSTICS=1)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Windows port: compat/windows-posix stands in for the Linux headers the shared sources include
# (unistd.h, sched.h, sys/resource.h, ...) and implements them on Win32; it is on the include path and linked into every target of this
# directory on WIN32 only, so the Linux build is untouched. binmode.obj makes the CRT's default file mode binary, as POSIX I/O is.
if(WIN32)
    include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/compat/windows-posix")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    add_library(thps_p8_win_posix STATIC compat/windows-posix/thp8_posix_win32.cpp)
    target_compile_features(thps_p8_win_posix PRIVATE cxx_std_20)
    target_link_libraries(thps_p8_win_posix PUBLIC synchronization bcrypt ws2_32)
    link_libraries(thps_p8_win_posix)
    add_link_options("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${THP8_XWIN}/crt/lib/x86_64/binmode.obj>")
endif()

option(THPS_NATIVE_RENDERER_ONLY "Build independent native replay without guest or SDK" OFF)
if(THPS_NATIVE_RENDERER_ONLY)
    include(cmake/native_renderer.cmake)
    return()
endif()

# The title build needs the renderer's persistent window and swapchain owner once the native path is
# expected to own presentation: with no GPU plugin loaded there is nothing else to present the frame,
# and the presenter lives in the native renderer library (`WindowPresenter`), not in the title tree.
# Off by default, and deliberately explicit: pulling it in brings the whole native renderer - and
# Plume with it - into a guest build, so it is a separate decision rather than a side effect of
# enabling the replacement itself. THPS_PLUME_SOURCE_DIR must be set when this is ON.
option(THPS_NATIVE_PRESENTER
       "Link the native renderer (WindowPresenter + Plume) into the title build" OFF)

# Two SDK generations build this project, selected by the prefix on CMAKE_PREFIX_PATH (build.sh: REXGLUE_SDK or the
# cache's sdk-prefix.txt):
#   fork      thp8-main-bd833a2-portable and its siblings: the codegen-written ../config/generated/rexglue.cmake (cvars,
#             rex::runtime, thps_p8_recomp). The product on the Deck is built this way.
#   upstream  thp8-upstream-*-portable (rexglue upstream development + the THP8 port): find_package +
#             rexglue_project. rexglue.cmake is
#             deprecated there and not read; codegen writes ../generated/upstream, so ../generated/default (the
#             fork's) is left as it is.
# THPS_P8_SDK_GENERATION forces one (empty = detect: upstream when the package defines rexglue_project).
set(THPS_P8_SDK_GENERATION "" CACHE STRING "rexglue SDK generation: empty (detect), fork or upstream")
if(NOT THPS_P8_SDK_GENERATION STREQUAL "fork")
    find_package(rexglue CONFIG QUIET)
endif()
if(THPS_P8_SDK_GENERATION STREQUAL "")
    if(rexglue_FOUND AND COMMAND rexglue_project)
        set(THPS_P8_SDK_GENERATION upstream)
    else()
        set(THPS_P8_SDK_GENERATION fork)
    endif()
endif()
message(STATUS "thps_p8: rexglue SDK generation ${THPS_P8_SDK_GENERATION}")
if(THPS_P8_SDK_GENERATION STREQUAL "upstream")
    if(NOT rexglue_FOUND OR NOT COMMAND rexglue_project)
        message(FATAL_ERROR "THPS_P8_SDK_GENERATION=upstream needs an upstream-generation rexglue package on CMAKE_PREFIX_PATH")
    endif()
    # rexglue_project reads <MANIFEST_DIR>/thps_p8_manifest.toml; the committed one is the REPLACE_ME template and the
    # local render is the ignored thps_p8_manifest.local.toml. Render that into the build tree with the output folder
    # made absolute (the manifest names it relative to itself); configure re-runs when the local manifest changes.
    set(_thps_manifest_src "${CMAKE_CURRENT_SOURCE_DIR}/../config/thps_p8_manifest.local.toml")
    if(NOT EXISTS "${_thps_manifest_src}")
        message(FATAL_ERROR "missing ${_thps_manifest_src} (render src/config/thps_p8_manifest.toml with your dump paths)")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_thps_manifest_src}")
    get_filename_component(_thps_generated_dir "${CMAKE_CURRENT_SOURCE_DIR}/../generated/upstream" ABSOLUTE)
    file(READ "${_thps_manifest_src}" _thps_manifest)
    string(REGEX REPLACE "\nout_directory_path = \"[^\"]*\"" "\nout_directory_path = \"${_thps_generated_dir}\""
           _thps_manifest "${_thps_manifest}")
    # Upstream-only manifest additions: the probe at the four accesses the fork dispatched as MMIO and upstream emits as
    # plain memory. The fork's codegen never sees them.
    set(_thps_manifest_upstream_extra "${CMAKE_CURRENT_SOURCE_DIR}/../config/upstream-mmio-site-probe.toml")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_thps_manifest_upstream_extra}")
    file(READ "${_thps_manifest_upstream_extra}" _thps_manifest_extra)
    string(APPEND _thps_manifest "\n${_thps_manifest_extra}")
    set(_thps_manifest_dir "${CMAKE_CURRENT_BINARY_DIR}/codegen-manifest")
    file(CONFIGURE OUTPUT "${_thps_manifest_dir}/thps_p8_manifest.toml" CONTENT "${_thps_manifest}" @ONLY)
    rexglue_project(thps_p8 OUTPUT_DIR ../generated/upstream MANIFEST_DIR "${_thps_manifest_dir}")
    # The fork's names, so the rest of this file (and the tests) stay generation-neutral.
    # compat/rexglue-upstream: the fork SDK's header names the game includes, implemented on the upstream
    # SDK (rex/cvar.h on rex::Setting with flat aliases, ...). Only this generation sees the directory.
    file(GLOB _thps_upstream_compat_sources CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/compat/rexglue-upstream/*.cpp")
    add_library(thps_p8_upstream_compat STATIC ${_thps_upstream_compat_sources})
    target_include_directories(thps_p8_upstream_compat PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/compat/rexglue-upstream")
    # The game calls SDL itself (window hints, displays, the script's pad-yield check); the fork's rex::runtime linked
    # SDL3 publicly, upstream's modules load it at run time and the executable must name it.
    target_link_libraries(thps_p8_upstream_compat PUBLIC rex::sdk SDL3::SDL3-shared)
    target_compile_features(thps_p8_upstream_compat PUBLIC cxx_std_23)
    target_compile_definitions(thps_p8_upstream_compat PUBLIC THPS_P8_SDK_UPSTREAM=1)
    if(NOT TARGET rex::runtime)
        add_library(rex::runtime INTERFACE IMPORTED)
        target_link_libraries(rex::runtime INTERFACE thps_p8_upstream_compat rex::sdk)
    endif()
    set(THPS_P8_RECOMP_TARGET thps_p8_recompiled)
else()
    include(../config/generated/rexglue.cmake)
    set(THPS_P8_RECOMP_TARGET thps_p8_recomp)
endif()

if(THPS_NATIVE_PRESENTER)
    if(NOT THPS_PLUME_SOURCE_DIR)
        message(FATAL_ERROR
            "THPS_NATIVE_PRESENTER needs -DTHPS_PLUME_SOURCE_DIR=<pinned Plume checkout>")
    endif()
    include(cmake/native_presenter.cmake)
endif()

# Generate privacy-safe runtime metadata without sampling repository state.
# Build-input identity remains external until its receipt has a canonical rule
# for this generated translation unit; embedding that digest here would make
# the input closure self-referential.
set(THPS_P8_BUILD_QUALIFICATION "unqualified")

if(DEFINED REXGLUE_VERSION_STRING AND NOT REXGLUE_VERSION_STRING STREQUAL "")
    set(THPS_P8_SDK_IDENTITY "rexglue-${REXGLUE_VERSION_STRING}")
elseif(DEFINED REXSDK_VERSION AND NOT REXSDK_VERSION STREQUAL "")
    set(THPS_P8_SDK_IDENTITY "rexglue-${REXSDK_VERSION}")
else()
    set(THPS_P8_SDK_IDENTITY "unknown")
endif()

set(THPS_P8_BUILD_PLATFORM "${CMAKE_SYSTEM_NAME}")
set(THPS_P8_BUILD_ARCHITECTURE "${CMAKE_SYSTEM_PROCESSOR}")
set(THPS_P8_BUILD_COMPILER
    "${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
set(THPS_P8_FEATURE_SCHEMA "1")
set(THPS_P8_SOURCE_DATE_EPOCH "$ENV{SOURCE_DATE_EPOCH}")
if(NOT THPS_P8_SOURCE_DATE_EPOCH STREQUAL "" AND
   NOT THPS_P8_SOURCE_DATE_EPOCH MATCHES "^[0-9]+$")
    message(FATAL_ERROR "SOURCE_DATE_EPOCH must be an integer Unix timestamp")
endif()

configure_file(
    src/build_identity.cpp.in
    generated/build_identity.cpp
    @ONLY)

add_library(thps_p8_build_identity STATIC
    "${CMAKE_CURRENT_BINARY_DIR}/generated/build_identity.cpp"
    src/build_identity.h)
target_include_directories(thps_p8_build_identity PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_build_identity PUBLIC cxx_std_23)
target_compile_definitions(thps_p8_build_identity PRIVATE
    THPS_P8_BUILD_CONFIGURATION="$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,unspecified>")

add_library(thps_p8_runtime_graphics_record STATIC
    ../common/runtime_graphics_record.cpp
    ../common/runtime_graphics_record.h)
target_include_directories(thps_p8_runtime_graphics_record PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_features(thps_p8_runtime_graphics_record PUBLIC cxx_std_23)
if(WIN32)
    target_link_libraries(thps_p8_runtime_graphics_record PUBLIC advapi32)
endif()

# SDK-independent semantic title-state contract. Guest hook adapters remain a
# later, evidence-gated layer; keeping this core independent makes its ordering,
# reset and backpressure behavior directly unit-testable.
add_library(thps_p8_title_state STATIC
    src/title_state_source.cpp
    src/title_state_source.h
    src/title_state_spine.cpp
    src/title_state_spine.h
    src/title_state_trace.cpp
    src/title_state_trace.h
    src/title_state_types.h)
target_include_directories(thps_p8_title_state PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_title_state PUBLIC cxx_std_23)

add_library(thps_p8_seed_guest_load STATIC
    src/thp8_seed_guest_load.cpp
    src/thp8_seed_guest_load.h)
target_include_directories(thps_p8_seed_guest_load PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_seed_guest_load PUBLIC cxx_std_23)

add_library(thps_p8_guest_command STATIC
    src/clock_domains.h
    src/guest_command_queue.cpp
    src/guest_command_queue.h
    src/guest_command_types.h
    src/presentation_completion.h)
target_include_directories(thps_p8_guest_command PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_guest_command PUBLIC cxx_std_23)
target_link_libraries(thps_p8_guest_command PUBLIC
    thps_p8_seed_guest_load)

# SDK-independent Wave 2 timing and input foundations. Both remain shadow-only:
# they model deterministic decisions and snapshots without changing the retail
# coordinator, polling, rendering, or presentation paths.
add_library(thps_p8_fixed_scheduler STATIC
    src/fixed_scheduler.cpp
    src/fixed_scheduler.h)
target_include_directories(thps_p8_fixed_scheduler PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_fixed_scheduler PUBLIC cxx_std_23)

add_library(thps_p8_fixed_tick_coordinator STATIC
    src/fixed_tick_coordinator.cpp src/fixed_tick_coordinator.h)
target_link_libraries(thps_p8_fixed_tick_coordinator PUBLIC thps_p8_fixed_scheduler)
target_include_directories(thps_p8_fixed_tick_coordinator PUBLIC src)
target_compile_features(thps_p8_fixed_tick_coordinator PUBLIC cxx_std_23)

add_library(thps_p8_input_epoch STATIC
    src/input_epoch.cpp
    src/input_epoch.h)
target_include_directories(thps_p8_input_epoch PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_input_epoch PUBLIC cxx_std_23)

add_library(thps_p8_input_surface_ledger STATIC
    src/input_surface_ledger.cpp
    src/input_surface_ledger.h)
target_include_directories(thps_p8_input_surface_ledger PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_input_surface_ledger PUBLIC cxx_std_23)
target_link_libraries(thps_p8_input_surface_ledger PUBLIC
    thps_p8_input_epoch)

add_library(thps_p8_frame_geometry STATIC
    src/frame_geometry.cpp
    src/frame_geometry.h)
target_include_directories(thps_p8_frame_geometry PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_frame_geometry PUBLIC cxx_std_23)

add_library(thps_p8_frontend_state_reader STATIC
    src/frontend_state_reader.cpp
    src/frontend_state_reader.h)
target_include_directories(thps_p8_frontend_state_reader PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_frontend_state_reader PUBLIC cxx_std_23)

add_library(thps_p8_frontend_readiness_witness_capture STATIC
    src/frontend_readiness_witness_capture.cpp
    src/frontend_readiness_witness_capture.h)
target_include_directories(thps_p8_frontend_readiness_witness_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_frontend_readiness_witness_capture PUBLIC
    cxx_std_23)

add_library(thps_p8_frontend_readiness_witness_ingress STATIC
    src/frontend_readiness_witness_ingress.cpp
    src/frontend_readiness_witness_ingress.h)
target_include_directories(thps_p8_frontend_readiness_witness_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_frontend_readiness_witness_ingress PUBLIC
    cxx_std_23)
target_link_libraries(thps_p8_frontend_readiness_witness_ingress PUBLIC
    thps_p8_frontend_readiness_witness_capture)

add_library(thps_p8_pause_state_reader STATIC
    src/pause_state_reader.cpp
    src/pause_state_reader.h)
target_include_directories(thps_p8_pause_state_reader PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_pause_state_reader PUBLIC cxx_std_23)

add_library(thps_p8_pause_transition_ingress STATIC
    src/pause_transition_ingress.cpp
    src/pause_transition_ingress.h)
target_include_directories(thps_p8_pause_transition_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_pause_transition_ingress PUBLIC cxx_std_23)

add_library(thps_p8_movie_transition_ingress STATIC
    src/movie_transition_ingress.cpp
    src/movie_transition_ingress.h)
target_include_directories(thps_p8_movie_transition_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_movie_transition_ingress PUBLIC cxx_std_23)

add_library(thps_p8_loading_screen_transition_ingress STATIC
    src/loading_screen_transition_ingress.cpp
    src/loading_screen_transition_ingress.h)
target_include_directories(thps_p8_loading_screen_transition_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_loading_screen_transition_ingress PUBLIC
    cxx_std_23)

add_library(thps_p8_loading_screen_boundary_normalizer STATIC
    src/loading_screen_boundary_normalizer.cpp
    src/loading_screen_boundary_normalizer.h)
target_include_directories(thps_p8_loading_screen_boundary_normalizer PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_loading_screen_boundary_normalizer PUBLIC
    cxx_std_23)
target_link_libraries(thps_p8_loading_screen_boundary_normalizer PUBLIC
    thps_p8_loading_screen_transition_ingress)

add_library(thps_p8_loading_screen_prebind_fifo STATIC
    src/loading_screen_prebind_fifo.cpp
    src/loading_screen_prebind_fifo.h)
target_include_directories(thps_p8_loading_screen_prebind_fifo PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_loading_screen_prebind_fifo PUBLIC cxx_std_23)
target_link_libraries(thps_p8_loading_screen_prebind_fifo PUBLIC
    thps_p8_loading_screen_transition_ingress)

add_library(thps_p8_camera_assignment_ingress STATIC
    src/camera_assignment_ingress.cpp
    src/camera_assignment_ingress.h)
target_include_directories(thps_p8_camera_assignment_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_assignment_ingress PUBLIC cxx_std_23)

add_library(thps_p8_main_handoff_capture STATIC
    src/main_handoff_capture.cpp
    src/main_handoff_capture.h)
target_include_directories(thps_p8_main_handoff_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_main_handoff_capture PUBLIC cxx_std_23)

add_library(thps_p8_main_tail_task_visit_capture STATIC
    src/main_tail_task_visit_capture.cpp
    src/main_tail_task_visit_capture.h)
target_include_directories(thps_p8_main_tail_task_visit_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_main_tail_task_visit_capture PUBLIC cxx_std_23)

add_library(thps_p8_main_loop_lifetime_capture STATIC
    src/main_loop_lifetime_capture.cpp
    src/main_loop_lifetime_capture.h)
target_include_directories(thps_p8_main_loop_lifetime_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_main_loop_lifetime_capture PUBLIC cxx_std_23)

add_library(thps_p8_camera_lifecycle_composition STATIC
    src/camera_lifecycle_composition.cpp src/camera_lifecycle_composition.h)
target_include_directories(thps_p8_camera_lifecycle_composition PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_lifecycle_composition PUBLIC cxx_std_23)
add_library(thps_p8_camera_continuity_ingress STATIC
    src/camera_continuity_ingress.cpp src/camera_continuity_ingress.h)
target_include_directories(thps_p8_camera_continuity_ingress PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_continuity_ingress PUBLIC cxx_std_23)
target_link_libraries(thps_p8_camera_continuity_ingress PUBLIC thps_p8_camera_lifecycle_composition)
add_library(thps_p8_camera_lifecycle_capture STATIC
    src/camera_lifecycle_capture.cpp src/camera_lifecycle_capture.h)
target_include_directories(thps_p8_camera_lifecycle_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_lifecycle_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_camera_lifecycle_capture PUBLIC
    thps_p8_camera_continuity_ingress)

add_library(thps_p8_camera_registry_producer_capture STATIC
    src/camera_registry_producer_capture.cpp
    src/camera_registry_producer_capture.h)
target_include_directories(thps_p8_camera_registry_producer_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_registry_producer_capture PUBLIC
    cxx_std_23)

add_library(thps_p8_camera_collector_capture STATIC
    src/camera_collector_capture.cpp src/camera_collector_capture.h)
target_include_directories(thps_p8_camera_collector_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_collector_capture PUBLIC cxx_std_23)

add_library(thps_p8_producer_gate STATIC
    src/producer_gate.cpp
    src/producer_gate.h)
target_include_directories(thps_p8_producer_gate PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_producer_gate PUBLIC cxx_std_23)

add_library(thps_p8_movie_updater_capture STATIC
    src/movie_updater_capture.cpp
    src/movie_updater_capture.h)
target_include_directories(thps_p8_movie_updater_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_movie_updater_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_movie_updater_capture PUBLIC
    thps_p8_movie_transition_ingress)

add_library(thps_p8_loading_screen_transition_capture STATIC
    src/loading_screen_transition_capture.cpp
    src/loading_screen_transition_capture.h)
target_include_directories(thps_p8_loading_screen_transition_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_loading_screen_transition_capture PUBLIC
    cxx_std_23)
target_link_libraries(thps_p8_loading_screen_transition_capture PUBLIC
    thps_p8_loading_screen_transition_ingress)

add_library(thps_p8_camera_assignment_capture STATIC
    src/camera_assignment_capture.cpp
    src/camera_assignment_capture.h)
target_include_directories(thps_p8_camera_assignment_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_camera_assignment_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_camera_assignment_capture PUBLIC
    thps_p8_camera_assignment_ingress)

add_library(thps_p8_skater_lifetime_ingress STATIC
    src/skater_lifetime_ingress.cpp
    src/skater_lifetime_ingress.h)
target_include_directories(thps_p8_skater_lifetime_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_skater_lifetime_ingress PUBLIC cxx_std_23)

add_library(thps_p8_skater_lifetime_capture STATIC
    src/skater_lifetime_capture.cpp
    src/skater_lifetime_capture.h)
target_include_directories(thps_p8_skater_lifetime_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_skater_lifetime_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_skater_lifetime_capture PUBLIC
    thps_p8_skater_lifetime_ingress)

add_library(thps_p8_level_launch_ingress STATIC
    src/level_launch_ingress.cpp
    src/level_launch_ingress.h)
target_include_directories(thps_p8_level_launch_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_ingress PUBLIC cxx_std_23)

add_library(thps_p8_level_launch_prebind_fifo STATIC
    src/level_launch_prebind_fifo.cpp
    src/level_launch_prebind_fifo.h)
target_include_directories(thps_p8_level_launch_prebind_fifo PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_prebind_fifo PUBLIC cxx_std_23)
target_link_libraries(thps_p8_level_launch_prebind_fifo PUBLIC
    thps_p8_level_launch_ingress)

add_library(thps_p8_level_launch_capture STATIC
    src/level_launch_capture.cpp
    src/level_launch_capture.h)
target_include_directories(thps_p8_level_launch_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_level_launch_capture PUBLIC
    thps_p8_level_launch_ingress)

add_library(thps_p8_level_launch_followup_ingress STATIC
    src/level_launch_followup_ingress.cpp
    src/level_launch_followup_ingress.h)
target_include_directories(thps_p8_level_launch_followup_ingress PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_followup_ingress PUBLIC cxx_std_23)

add_library(thps_p8_level_launch_followup_prebind_fifo STATIC
    src/level_launch_followup_prebind_fifo.cpp
    src/level_launch_followup_prebind_fifo.h)
target_include_directories(thps_p8_level_launch_followup_prebind_fifo PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_followup_prebind_fifo PUBLIC cxx_std_23)
target_link_libraries(thps_p8_level_launch_followup_prebind_fifo PUBLIC
    thps_p8_level_launch_followup_ingress)

add_library(thps_p8_level_launch_followup_capture STATIC
    src/level_launch_followup_capture.cpp
    src/level_launch_followup_capture.h)
target_include_directories(thps_p8_level_launch_followup_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_followup_capture PUBLIC cxx_std_23)

add_library(thps_p8_level_launch_core_ingress STATIC
    src/level_launch_core_ingress.cpp
    src/level_launch_core_ingress.h)
target_include_directories(thps_p8_level_launch_core_ingress PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(thps_p8_level_launch_core_ingress PUBLIC cxx_std_23)

add_library(thps_p8_level_launch_core_prebind_fifo STATIC
    src/level_launch_core_prebind_fifo.cpp
    src/level_launch_core_prebind_fifo.h)
target_include_directories(thps_p8_level_launch_core_prebind_fifo PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(thps_p8_level_launch_core_prebind_fifo PUBLIC cxx_std_23)
target_link_libraries(thps_p8_level_launch_core_prebind_fifo PUBLIC
    thps_p8_level_launch_core_ingress)

add_library(thps_p8_level_launch_core_capture STATIC
    src/level_launch_core_capture.cpp
    src/level_launch_core_capture.h)
target_include_directories(thps_p8_level_launch_core_capture PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(thps_p8_level_launch_core_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_level_launch_core_capture PUBLIC
    thps_p8_level_launch_core_ingress)

add_library(thps_p8_level_launch_v55_branch STATIC
    src/level_launch_v55_branch_capture.cpp
    src/level_launch_v55_branch_capture.h
    src/level_launch_v55_branch_transport.cpp
    src/level_launch_v55_branch_transport.h)
target_include_directories(thps_p8_level_launch_v55_branch PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_level_launch_v55_branch PUBLIC cxx_std_23)

add_library(thps_p8_manager_slot_transfer_v56 STATIC
    src/manager_slot_transfer_v56.cpp
    src/manager_slot_transfer_v56.h)
target_include_directories(thps_p8_manager_slot_transfer_v56 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_manager_slot_transfer_v56 PUBLIC cxx_std_23)

add_library(thps_p8_restart_level_v57_request STATIC
    src/restart_level_v57_request.cpp
    src/restart_level_v57_request.h)
target_include_directories(thps_p8_restart_level_v57_request PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_restart_level_v57_request PUBLIC cxx_std_23)

add_library(thps_p8_dispatch_window_v73_probe STATIC
    src/dispatch_window_v73_probe.cpp
    src/dispatch_window_v73_probe.h)
target_include_directories(thps_p8_dispatch_window_v73_probe PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_dispatch_window_v73_probe PUBLIC cxx_std_23)

add_library(thps_p8_notify_bail_done_v58_capture STATIC
    src/notify_bail_done_v58_capture.cpp
    src/notify_bail_done_v58_capture.h)
target_include_directories(thps_p8_notify_bail_done_v58_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_notify_bail_done_v58_capture PUBLIC cxx_std_23)

add_library(thps_p8_viewport_registry_membership_v59 STATIC
    src/viewport_registry_membership_v59.cpp
    src/viewport_registry_membership_v59.h)
target_include_directories(thps_p8_viewport_registry_membership_v59 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_viewport_registry_membership_v59 PUBLIC cxx_std_23)

add_library(thps_p8_viewport_registry_membership_ingress_v59 STATIC
    src/viewport_registry_membership_ingress_v59.cpp
    src/viewport_registry_membership_ingress_v59.h)
target_include_directories(thps_p8_viewport_registry_membership_ingress_v59 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_viewport_registry_membership_ingress_v59 PUBLIC cxx_std_23)

add_library(thps_p8_viewport_registry_membership_prebind_v59 STATIC
    src/viewport_registry_membership_prebind_v59.cpp
    src/viewport_registry_membership_prebind_v59.h)
target_include_directories(thps_p8_viewport_registry_membership_prebind_v59 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_viewport_registry_membership_prebind_v59 PUBLIC cxx_std_23)
target_link_libraries(thps_p8_viewport_registry_membership_prebind_v59 PUBLIC
    thps_p8_viewport_registry_membership_ingress_v59)

add_library(thps_p8_allocator_reuse_sidecar_v63 STATIC
    src/allocator_reuse_sidecar_v63.cpp
    src/allocator_reuse_sidecar_v63.h)
target_include_directories(thps_p8_allocator_reuse_sidecar_v63 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_allocator_reuse_sidecar_v63 PUBLIC cxx_std_23)

add_library(thps_p8_producer_allocator_capture_v63 STATIC
    src/producer_allocator_capture_v63.cpp
    src/producer_allocator_capture_v63.h)
target_include_directories(thps_p8_producer_allocator_capture_v63 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_producer_allocator_capture_v63 PUBLIC cxx_std_23)

add_library(thps_p8_pause_setter_capture STATIC
    src/pause_setter_capture.cpp
    src/pause_setter_capture.h)
target_include_directories(thps_p8_pause_setter_capture PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_pause_setter_capture PUBLIC cxx_std_23)
target_link_libraries(thps_p8_pause_setter_capture PUBLIC
    thps_p8_pause_transition_ingress)

# Closed host-side admission for THP8-authored synthetic seed bundles. The
# descriptor owns every path and identity; the launch root is the only runtime
# authority supplied by the title adapter.
add_library(thps_p8_seed_preflight STATIC
    src/thp8_seed_preflight.cpp
    src/thp8_seed_preflight.h)
target_include_directories(thps_p8_seed_preflight PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_seed_preflight PUBLIC cxx_std_23)
target_link_libraries(thps_p8_seed_preflight PUBLIC rex::runtime)

# The in-game Settings draft uses the same schema, store, and transaction
# implementation as the standalone launcher. This neutral library owns those
# shared sources once; the title adapter adds no parallel settings model.
add_library(thps_p8_runtime_settings STATIC
    ../gui/src/launcher_settings_model.cpp
    ../gui/src/setting_schema.cpp
    ../gui/src/settings.cpp
    ../gui/src/settings_authority.cpp
    ../gui/src/settings_evidence_ledger.cpp
    ../gui/src/settings_menu_session.cpp
    ../gui/src/settings_store.cpp
    ../gui/src/settings_transaction.cpp
    ../gui/src/runtime_launch_settings.cpp)
target_include_directories(thps_p8_runtime_settings PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../gui/src")
target_compile_features(thps_p8_runtime_settings PUBLIC cxx_std_23)

add_library(thps_p8_restart_request STATIC
    src/restart_request.cpp
    src/restart_request.h)
target_include_directories(thps_p8_restart_request PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_restart_request PUBLIC cxx_std_23)

# The native exit's host logic (src/native_exit.h); its guest half (native_exit_guest.cpp) is in the executable.
add_library(thps_p8_native_exit STATIC
    src/native_exit.cpp
    src/native_exit.h
    src/native_exit_qb.h)
target_include_directories(thps_p8_native_exit PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_native_exit PUBLIC cxx_std_23)

# SDK-facing adapter for the first evidence-bound guest frame hook. Keeping it
# separate from the executable lets the hook/table/lifecycle contract be tested
# without activating the hook in a game run.
add_library(thps_p8_title_state_bridge_policy STATIC
    src/title_state_bridge_policy.cpp
    src/title_state_bridge_policy.h)
target_include_directories(thps_p8_title_state_bridge_policy PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_title_state_bridge_policy PUBLIC cxx_std_23)

add_library(thps_p8_title_state_hooks STATIC
    src/title_state_hook_trace.cpp
    src/title_state_hook_trace.h
    src/title_state_hooks.cpp
    src/title_state_hooks.h)
target_include_directories(thps_p8_title_state_hooks PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(thps_p8_title_state_hooks PUBLIC cxx_std_23)
target_link_libraries(thps_p8_title_state_hooks PUBLIC
    thps_p8_input_surface_ledger
    thps_p8_title_state_bridge_policy
    thps_p8_title_state
    thps_p8_guest_command
    thps_p8_frontend_state_reader
    thps_p8_frontend_readiness_witness_ingress
    thps_p8_pause_state_reader
    thps_p8_pause_transition_ingress
    thps_p8_movie_transition_ingress
    thps_p8_loading_screen_transition_ingress
    thps_p8_loading_screen_boundary_normalizer
    thps_p8_loading_screen_prebind_fifo
    thps_p8_level_launch_ingress
    thps_p8_level_launch_prebind_fifo
    thps_p8_level_launch_capture
    thps_p8_level_launch_followup_ingress
    thps_p8_level_launch_followup_prebind_fifo
    thps_p8_level_launch_followup_capture
    thps_p8_level_launch_core_ingress
    thps_p8_level_launch_core_prebind_fifo
    thps_p8_level_launch_core_capture
    thps_p8_level_launch_v55_branch
    thps_p8_manager_slot_transfer_v56
    thps_p8_restart_level_v57_request
    thps_p8_dispatch_window_v73_probe
    thps_p8_notify_bail_done_v58_capture
    thps_p8_viewport_registry_membership_v59
    thps_p8_viewport_registry_membership_ingress_v59
    thps_p8_viewport_registry_membership_prebind_v59
    thps_p8_allocator_reuse_sidecar_v63
    thps_p8_producer_allocator_capture_v63
    thps_p8_camera_assignment_ingress
    thps_p8_main_handoff_capture
    thps_p8_main_tail_task_visit_capture
    thps_p8_camera_continuity_ingress
    thps_p8_camera_collector_capture
    thps_p8_skater_lifetime_ingress
    thps_p8_producer_gate
    thps_p8_seed_preflight
    thps_p8_runtime_settings
    rex::runtime)

# A cross-built SDK contains target runtime libraries, but its rexglue command
# is a target-platform executable that cannot run during a host-side build.
# Point the imported command target at a native tool without changing which SDK
# libraries the game links. Passing the path is preferred; PATH discovery keeps
# ordinary developer cross builds convenient.
set(THPS_P8_REXGLUE_HOST_EXECUTABLE "" CACHE FILEPATH
    "Native rexglue executable used for codegen while cross-compiling")
if(CMAKE_CROSSCOMPILING)
    if(NOT THPS_P8_REXGLUE_HOST_EXECUTABLE)
        find_program(_thps_p8_rexglue_host
            NAMES rexglue NO_CMAKE_FIND_ROOT_PATH)
        if(_thps_p8_rexglue_host)
            set(THPS_P8_REXGLUE_HOST_EXECUTABLE
                "${_thps_p8_rexglue_host}" CACHE FILEPATH
                "Native rexglue executable used for codegen while cross-compiling"
                FORCE)
        endif()
    endif()
    if(NOT THPS_P8_REXGLUE_HOST_EXECUTABLE OR
       NOT EXISTS "${THPS_P8_REXGLUE_HOST_EXECUTABLE}")
        message(FATAL_ERROR
            "Cross-compiling requires -DTHPS_P8_REXGLUE_HOST_EXECUTABLE="
            "/path/to/native/rexglue")
    endif()
    set_target_properties(rex::rexglue PROPERTIES
        IMPORTED_LOCATION "${THPS_P8_REXGLUE_HOST_EXECUTABLE}"
        IMPORTED_LOCATION_DEBUG "${THPS_P8_REXGLUE_HOST_EXECUTABLE}"
        IMPORTED_LOCATION_RELEASE "${THPS_P8_REXGLUE_HOST_EXECUTABLE}"
        IMPORTED_LOCATION_RELWITHDEBINFO "${THPS_P8_REXGLUE_HOST_EXECUTABLE}"
        IMPORTED_LOCATION_MINSIZEREL "${THPS_P8_REXGLUE_HOST_EXECUTABLE}")
endif()

# Sources
set(THPSP8_SOURCES
    src/main.cpp
)

if(THPS_NATIVE_REPLACEMENT)
    # The title's render entry points for the native replacement path. The bridge defines the same two
    # addresses for the diagnostic build; its copies are guarded by this same option, so exactly one
    # definition of each exists either way.
    list(APPEND THPSP8_SOURCES src/title_replacement_hooks.cpp src/native_scene_draw.cpp)
endif()

# The completion path (interrupt registration, the DPC delivery thread, queued present, the render gate) and the UI
# text path are core: they are compiled into the player build too. The evidence hooks stay in the diagnostics unit.
list(APPEND THPSP8_SOURCES src/native_runtime_core.cpp)
if(THPS_TITLE_STATE_DIAGNOSTICS)
    list(APPEND THPSP8_SOURCES src/title_state_link_override.cpp)
else()
    # The player build carries only the exact seed/settings seams. The much
    # wider evidence-capture override remains a diagnostics-only TU.
    list(APPEND THPSP8_SOURCES src/title_state_product_bridge.cpp)
endif()

# Windows only. Supplies the C23 math functions the UCRT lacks but that clang
# emits calls to from SIMDe's builtins - see the file for the exact chain. Inert
# everywhere else; the whole translation unit is behind #if defined(_WIN32).
if(WIN32)
    list(APPEND THPSP8_SOURCES src/win_math_compat.cpp)
endif()

# Header-only app modules. Ninja discovers these through the compiler depfile
# either way; listing them is so they show up in IDE/tooling project views
# alongside the one translation unit that pulls them all in.
set(THPSP8_HEADERS
    src/clock_domains.h
    src/presentation_completion.h
    src/thps_p8_app.h
    src/console_input_guard.h
    src/debug_panel.h
    src/dev_cheats.h
    src/dev_console.h
    src/guest_call.h
    src/guest_native_draw_queue.h
    src/guest_probe.h
    src/dump_gate.h
    src/guest_ring_wait.h
    src/guest_render_workload.h
    src/flight_recorder.h
    src/flight_hooks.h
    src/guest_swap_wait.h
    src/title_state_hooks.h
    src/title_state_bridge_policy.h
    src/title_state_product_bridge.h
    src/guest_u8x4_unpack.h
    src/guest_vertex_unpack.h
    ../common/supported_dumps.h
    src/native_indicator.h
    src/parity_capture.h
    src/rexglue_script_input.h
    src/rexglue_input_record.h
)

if(WIN32)
    add_executable(thps_p8 WIN32 ${THPSP8_SOURCES} ${THPSP8_HEADERS})
else()
    add_executable(thps_p8 ${THPSP8_SOURCES} ${THPSP8_HEADERS})
endif()

rexglue_setup_target(thps_p8)
if(THPS_P8_SDK_GENERATION STREQUAL "upstream")
    # Upstream's operator new / delete forwarders (rexglue_host_alloc_stub.cpp, added by rexglue_configure_target) route
    # every allocation of the process through rex::memory's counted host allocator: ten process-wide atomic RMWs a
    # new/delete pair, several times slower than malloc / free alone and far slower with threads allocating at once.
    # The player uses plain malloc / free, as on the fork.
    # Windows: OFF. A PE executable's operator new does not replace the one each SDK DLL links (no ELF interposition), so blocks would
    # cross allocators (allocated by a DLL's rex::memory header allocator, freed here by free()); the stub keeps one allocator process-wide.
    # macOS: OFF. Darwin's two-level namespace does not let the executable's operator new/delete replace librexbase's own (its
    # rexglue_host_alloc_stub, a headered block allocator) for the dylib's references, so blocks from one were freed by the other
    # ("pointer being freed was not allocated" in rex::CLIArgList::Parse at startup). With the stub in the executable as well, every
    # image agrees on the SDK's allocator.
    if(WIN32 OR APPLE)
        set(_thps_plain_alloc_default OFF)
    else()
        set(_thps_plain_alloc_default ON)
    endif()
    option(THPS_P8_UPSTREAM_PLAIN_HOST_ALLOC "Upstream SDK: thps_p8 defines operator new/delete over malloc/free" ${_thps_plain_alloc_default})
    if(THPS_P8_UPSTREAM_PLAIN_HOST_ALLOC)
        get_target_property(_thps_p8_sources thps_p8 SOURCES)
        list(FILTER _thps_p8_sources EXCLUDE REGEX "rexglue_host_alloc_stub\\.cpp$")
        set_property(TARGET thps_p8 PROPERTY SOURCES ${_thps_p8_sources})
        target_sources(thps_p8 PRIVATE compat/rexglue-upstream/host_alloc/thps_p8_host_alloc.cpp)
    endif()
endif()
if(THPS_NATIVE_PRESENTER)
    # The presenter owns the window and swapchain once there is no emulated GPU plugin to own them.
    target_link_libraries(thps_p8 PRIVATE thps_p8_native_renderer)
    target_sources(thps_p8 PRIVATE src/native_presenter_lifetime.cpp src/native_cpu_profile.cpp src/report_pack.cpp)
    # The UI batch snapshot's state, in exactly one translation unit: header-defined function-local statics already
    # cost this slice twice, with a counter incremented in the draw hook reading zero from the presenter.
    target_sources(thps_p8 PRIVATE src/ui_batch_snapshot.cpp src/ui_state_probe.cpp)
    # On the target, not on the sources: a source-level COMPILE_DEFINITIONS property is global to that
    # file, so it would also reach the polish test that compiles native_presenter_lifetime.cpp to
    # check the inert branch, and drag the renderer into a test that deliberately does not link it.
    target_compile_definitions(thps_p8 PRIVATE THPS_NATIVE_PRESENTER=1)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # A library's exit() while the title runs (libX11 when the display goes away) ends the run without static
    # destructors (src/unplanned_exit_guard.h). The executable defines exit(); exporting it explicitly makes every
    # library, dlopen'd ones included, bind to it.
    find_package(X11 REQUIRED)
    target_sources(thps_p8 PRIVATE src/unplanned_exit_guard.cpp)
    set_property(SOURCE src/unplanned_exit_guard.cpp APPEND PROPERTY COMPILE_DEFINITIONS THPS_UNPLANNED_EXIT_XLIB=1)
    target_link_libraries(thps_p8 PRIVATE X11::X11 ${CMAKE_DL_LIBS})
    target_link_options(thps_p8 PRIVATE "LINKER:--export-dynamic-symbol=exit")
endif()
target_link_libraries(thps_p8 PRIVATE thps_p8_build_identity)
target_link_libraries(thps_p8 PRIVATE thps_p8_title_state)
target_link_libraries(thps_p8 PRIVATE thps_p8_guest_command)
target_link_libraries(thps_p8 PRIVATE thps_p8_title_state_hooks)
target_link_libraries(thps_p8 PRIVATE thps_p8_title_state_bridge_policy)
target_link_libraries(thps_p8 PRIVATE thps_p8_pause_setter_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_movie_updater_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_loading_screen_transition_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_level_launch_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_level_launch_followup_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_level_launch_core_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_camera_assignment_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_camera_lifecycle_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_camera_registry_producer_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_skater_lifetime_capture)
target_link_libraries(thps_p8 PRIVATE thps_p8_restart_request)
target_link_libraries(thps_p8 PRIVATE thps_p8_native_exit)
target_sources(thps_p8 PRIVATE src/native_exit_guest.cpp)
target_link_libraries(thps_p8 PRIVATE thps_p8_runtime_graphics_record)

# The title's raw-deflate inflate natively (guest_native_inflate, title_replacement_hooks.cpp): zlib's raw inflate plus the guards that keep
# the title's output. zlib is linked statically (the container's libz.a) so the stage needs nothing new on the Deck.
if(WIN32)
    # Windows: the cross-built zlib 1.3.1 (src/tools/cross/build_windows_deps.sh), static.
    find_library(THPS_P8_ZLIB_STATIC NAMES zlibstatic REQUIRED)
    find_path(THPS_P8_ZLIB_INCLUDE_DIR zlib.h REQUIRED)
else()
find_library(THPS_P8_ZLIB_STATIC NAMES libz.a REQUIRED)
endif()
add_library(thps_p8_native_inflate STATIC src/native_inflate.cpp)
target_include_directories(thps_p8_native_inflate PUBLIC src)
target_compile_features(thps_p8_native_inflate PUBLIC cxx_std_20)
set_target_properties(thps_p8_native_inflate PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(thps_p8_native_inflate PUBLIC "${THPS_P8_ZLIB_STATIC}")
if(WIN32)
    target_include_directories(thps_p8_native_inflate PRIVATE "${THPS_P8_ZLIB_INCLUDE_DIR}")
endif()
target_link_libraries(thps_p8 PRIVATE thps_p8_native_inflate)

# The per-user translated-shader set's search directory and the miss path's ps_param_gen table (native_translation_dir; M4 of the
# first-launch translation plan). No SDK dependency, so its unit test runs without the game.
add_library(thps_p8_native_translation STATIC src/native_translation_dir.cpp)
target_include_directories(thps_p8_native_translation PUBLIC src)
target_compile_features(thps_p8_native_translation PUBLIC cxx_std_20)
set_target_properties(thps_p8_native_translation PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(thps_p8 PRIVATE thps_p8_native_translation)

target_sources(thps_p8 PRIVATE src/retired_material_dispatch.cpp)
if(THPS_PERF_DIAGNOSTICS)
    target_compile_definitions(thps_p8 PRIVATE THPS_PERF_DIAGNOSTICS=1)
endif()
if(THPS_NATIVE_REPLACEMENT)
    # The native draw path is the product, not a diagnostic: it is defined whenever the option is on,
    # so a build with every diagnostic off still installs the R-C hook and the guest-output probe.
    target_compile_definitions(thps_p8 PRIVATE THPS_NATIVE_REPLACEMENT=1)
endif()
if(THPS_TITLE_STATE_DIAGNOSTICS)
    target_compile_definitions(thps_p8 PRIVATE THPS_TITLE_STATE_DIAGNOSTICS=1)
    target_link_libraries(thps_p8 PRIVATE thps_p8_main_loop_lifetime_capture)
endif()
if(THPS_FIXED_ITERATION_EXPERIMENT)
    set_property(SOURCE src/main.cpp src/title_state_product_bridge.cpp src/title_state_link_override.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS THPS_FIXED_ITERATION_EXPERIMENT=1)
    target_link_libraries(thps_p8 PRIVATE thps_p8_fixed_tick_coordinator)
endif()

add_library(thps_p8_retail_ui_probe STATIC src/retail_ui_probe.cpp src/retail_ui_draw_capture.cpp
    src/retail_ui_shader_state.cpp)
target_include_directories(thps_p8_retail_ui_probe PUBLIC src)
if(THPS_UI_GEOMETRY_DIAGNOSTICS)
    target_sources(thps_p8 PRIVATE src/retail_ui_draw_bridge.cpp src/retail_ui_command_bridge.cpp src/title_shader_capture.cpp
        src/title_constant_order_bridge.cpp src/native_renderer/title_shader_constants.cpp
        src/native_renderer/title_texture.cpp src/native_renderer/title_raster_state.cpp
        src/native_renderer/title_ui_state.cpp src/native_renderer/title_gamma.cpp
        src/native_renderer/title_ui_geometry.cpp src/native_renderer/title_ui_shaders.cpp
        src/native_renderer/title_shader_source.cpp src/native_renderer/title_scene_shaders.cpp src/native_renderer/title_shader_resources.cpp
        src/native_renderer/title_clear_inputs.cpp src/native_renderer/title_postfx_inputs.cpp src/native_renderer/title_postfx_packet.cpp src/native_renderer/title_indexed_constants.cpp src/native_renderer/title_scene_inputs.cpp src/native_renderer/title_scene_archive.cpp src/native_renderer/title_scene_raster.cpp src/native_renderer/title_viewport.cpp
        src/native_renderer/title_indexed_geometry.cpp src/native_renderer/title_scene_indices.cpp src/native_renderer/title_scene_positions.cpp src/native_renderer/title_scene_attributes.cpp src/native_renderer/title_scene_vertex_feed.cpp src/native_renderer/scene_vertex_image_capture.cpp src/native_renderer/scene_translated_capture.cpp src/native_renderer/title_scene_packet.cpp
        src/native_renderer/draw_packet.cpp src/native_renderer/packet_identity.cpp src/native_renderer/title_cpu_frame.cpp src/native_renderer/title_packet_io.cpp
        src/native_renderer/capture_loader.cpp src/native_renderer/packet_fd_transport.cpp
        src/native_renderer/postfx_capture_adapter.cpp
        src/native_renderer/scene_color_capture_adapter.cpp
        src/native_renderer/ground_material_capture.cpp src/native_renderer/scene_shadow_layered_capture.cpp)
    # No diagnostic override, polling, or probe linkage in the player build.
    # Limit recompilation to the authored event boundary, never generated PPC.
    set_property(SOURCE src/main.cpp src/retail_ui_draw_bridge.cpp src/title_state_product_bridge.cpp
        src/title_state_link_override.cpp src/title_state_hooks.cpp APPEND
        PROPERTY COMPILE_DEFINITIONS THPS_UI_GEOMETRY_DIAGNOSTICS=1)
    target_link_libraries(thps_p8 PRIVATE thps_p8_retail_ui_probe)
endif()

# Keep the machine that built this out of the binary.
#
# __FILE__ expands to whatever absolute path the compiler was handed, so asserts
# and log macros bake the builder's home directory and directory layout into
# every shipped executable. Stripping debug info does not remove them: they are
# string literals in .rodata, not debug records.
#
# clang-cl ignores the GNU spelling silently - it warns and carries on - so the
# Windows build needs the /clang: passthrough or it quietly keeps leaking.
function(thps_p8_anonymise_paths target)
    # Resolve `..` before passing the mapping to Clang. The compiler compares
    # path spellings literally, so `${CMAKE_CURRENT_SOURCE_DIR}/..` does not
    # match the canonical path it writes into __FILE__ strings.
    get_filename_component(_thps_source_root
        "${CMAKE_CURRENT_SOURCE_DIR}/.." REALPATH)
    get_filename_component(_thps_binary_root
        "${CMAKE_CURRENT_BINARY_DIR}" REALPATH)

    set(_thps_path_roots
        "${_thps_source_root}=."
        "${_thps_binary_root}=./build")

    # Headers and the installed entrypoint sources also contribute __FILE__
    # strings. Cover either supported SDK mode: an in-tree SDK for Windows, or
    # an installed prefix for portable Linux builds.
    if(REXSDK_DIR)
        get_filename_component(_thps_sdk_root "${REXSDK_DIR}" REALPATH)
        list(APPEND _thps_path_roots "${_thps_sdk_root}=./sdk")
    elseif(rexglue_DIR)
        get_filename_component(_thps_sdk_root
            "${rexglue_DIR}/../../.." REALPATH)
        list(APPEND _thps_path_roots "${_thps_sdk_root}=./sdk")
    endif()

    set(_thps_path_options)
    foreach(_thps_mapping IN LISTS _thps_path_roots)
        if(MSVC)
            list(APPEND _thps_path_options
                "/clang:-ffile-prefix-map=${_thps_mapping}")
        else()
            list(APPEND _thps_path_options
                "-ffile-prefix-map=${_thps_mapping}")
        endif()
    endforeach()

    if(MSVC)
        target_compile_options(${target} PRIVATE ${_thps_path_options})
        # A PE debug directory otherwise records the absolute build-tree path
        # to the external PDB even though the PDB itself is not distributed.
        target_link_options(${target} PRIVATE "/PDBALTPATH:%_PDB%")
    else()
        target_compile_options(${target} PRIVATE ${_thps_path_options})
    endif()
endfunction()

thps_p8_anonymise_paths(thps_p8)
thps_p8_anonymise_paths(thps_p8_build_identity)
thps_p8_anonymise_paths(thps_p8_runtime_graphics_record)
thps_p8_anonymise_paths(thps_p8_title_state)
thps_p8_anonymise_paths(thps_p8_guest_command)
thps_p8_anonymise_paths(thps_p8_fixed_scheduler)
thps_p8_anonymise_paths(thps_p8_fixed_tick_coordinator)
thps_p8_anonymise_paths(thps_p8_input_epoch)
thps_p8_anonymise_paths(thps_p8_frame_geometry)
thps_p8_anonymise_paths(thps_p8_frontend_state_reader)
thps_p8_anonymise_paths(thps_p8_frontend_readiness_witness_capture)
thps_p8_anonymise_paths(thps_p8_frontend_readiness_witness_ingress)
thps_p8_anonymise_paths(thps_p8_pause_state_reader)
thps_p8_anonymise_paths(thps_p8_pause_transition_ingress)
thps_p8_anonymise_paths(thps_p8_movie_transition_ingress)
thps_p8_anonymise_paths(thps_p8_loading_screen_transition_ingress)
thps_p8_anonymise_paths(thps_p8_loading_screen_boundary_normalizer)
thps_p8_anonymise_paths(thps_p8_loading_screen_prebind_fifo)
thps_p8_anonymise_paths(thps_p8_camera_assignment_ingress)
thps_p8_anonymise_paths(thps_p8_main_handoff_capture)
thps_p8_anonymise_paths(thps_p8_main_tail_task_visit_capture)
thps_p8_anonymise_paths(thps_p8_main_loop_lifetime_capture)
thps_p8_anonymise_paths(thps_p8_camera_lifecycle_composition)
thps_p8_anonymise_paths(thps_p8_camera_continuity_ingress)
thps_p8_anonymise_paths(thps_p8_camera_lifecycle_capture)
thps_p8_anonymise_paths(thps_p8_camera_registry_producer_capture)
thps_p8_anonymise_paths(thps_p8_camera_collector_capture)
thps_p8_anonymise_paths(thps_p8_producer_gate)
thps_p8_anonymise_paths(thps_p8_movie_updater_capture)
thps_p8_anonymise_paths(thps_p8_loading_screen_transition_capture)
thps_p8_anonymise_paths(thps_p8_camera_assignment_capture)
thps_p8_anonymise_paths(thps_p8_skater_lifetime_ingress)
thps_p8_anonymise_paths(thps_p8_skater_lifetime_capture)
thps_p8_anonymise_paths(thps_p8_level_launch_ingress)
thps_p8_anonymise_paths(thps_p8_level_launch_prebind_fifo)
thps_p8_anonymise_paths(thps_p8_level_launch_capture)
thps_p8_anonymise_paths(thps_p8_level_launch_followup_ingress)
thps_p8_anonymise_paths(thps_p8_level_launch_followup_prebind_fifo)
thps_p8_anonymise_paths(thps_p8_level_launch_followup_capture)
thps_p8_anonymise_paths(thps_p8_level_launch_core_ingress)
thps_p8_anonymise_paths(thps_p8_level_launch_core_prebind_fifo)
thps_p8_anonymise_paths(thps_p8_level_launch_core_capture)
thps_p8_anonymise_paths(thps_p8_pause_setter_capture)
thps_p8_anonymise_paths(thps_p8_title_state_hooks)
thps_p8_anonymise_paths(thps_p8_retail_ui_probe)
thps_p8_anonymise_paths(thps_p8_title_state_bridge_policy)
thps_p8_anonymise_paths(thps_p8_runtime_settings)
thps_p8_anonymise_paths(thps_p8_restart_request)
thps_p8_anonymise_paths(thps_p8_native_exit)

# rexglue_setup_target creates a separate generated-code target. Its precompiled
# header expands assertion and logging __FILE__ strings before the final game
# target sees them, so the mapping must cover that target too. Otherwise one
# absolute path survives stripping inside thps_p8_pch.h.
if(TARGET ${THPS_P8_RECOMP_TARGET})
    thps_p8_anonymise_paths(${THPS_P8_RECOMP_TARGET})
endif()

# ReXGlue conservatively compiles every Linux x86-64 recompilation with the
# large code model. THP8's generated text is only about 27 MiB, so keep a
# title-scoped experiment knob that may override the inherited model on the
# generated guest target only. Empty preserves the SDK setting exactly.
# Defaults for the three codegen knobs below: on Linux x86-64 the
# player and the guest code build with the small code model and x86-64-v3 (+ -ffp-contract=off). Set any of them to "large" / "" to get
# the SDK's settings back. Other platforms keep the SDK's defaults.
set(_thps_cm_default "")
set(_thps_isa_default "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(_thps_cm_default small)
    set(_thps_isa_default x86-64-v3)
endif()
set(THPS_P8_GUEST_CODE_MODEL "${_thps_cm_default}" CACHE STRING
    "Override the generated guest code model (empty, small, medium, or large)")
set_property(CACHE THPS_P8_GUEST_CODE_MODEL PROPERTY STRINGS "" small medium large)
if(THPS_P8_GUEST_CODE_MODEL)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
       NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        message(FATAL_ERROR
            "THPS_P8_GUEST_CODE_MODEL is a Linux x86-64 experiment only")
    endif()
    if(NOT THPS_P8_GUEST_CODE_MODEL MATCHES "^(small|medium|large)$")
        message(FATAL_ERROR
            "THPS_P8_GUEST_CODE_MODEL must be small, medium, large, or empty")
    endif()
    if(TARGET ${THPS_P8_RECOMP_TARGET})   # absent until the first build has run codegen
        target_compile_options(${THPS_P8_RECOMP_TARGET} PRIVATE
            "-mcmodel=${THPS_P8_GUEST_CODE_MODEL}")
    endif()
endif()

# The same override for the player's own objects (the thps_p8 target: the draw hooks, the capture, the converter pool, the walk-ahead).
# rexglue_apply_target_settings gives it -mcmodel=large too, so every call and every global / static / cvar read in our hook code is a
# movabs plus an indirect call or load through the GOT base (small cuts the instruction count in native_scene_draw.cpp
# measurably). The image is ~70 MB of text and data, far inside small's 2 GB. Codegen only: no semantic change. Empty / large keeps the SDK's.
set(THPS_P8_HOST_CODE_MODEL "${_thps_cm_default}" CACHE STRING
    "Override the player target's code model (empty, small, medium, or large)")
set_property(CACHE THPS_P8_HOST_CODE_MODEL PROPERTY STRINGS "" small medium large)
if(THPS_P8_HOST_CODE_MODEL)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
       NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        message(FATAL_ERROR "THPS_P8_HOST_CODE_MODEL is Linux x86-64 only")
    endif()
    if(NOT THPS_P8_HOST_CODE_MODEL MATCHES "^(small|medium|large)$")
        message(FATAL_ERROR
            "THPS_P8_HOST_CODE_MODEL must be small, medium, large, or empty")
    endif()
    target_compile_options(thps_p8 PRIVATE "-mcmodel=${THPS_P8_HOST_CODE_MODEL}")
endif()

# Target ISA for the player, its generated guest code and the native renderer library (e.g. x86-64-v3: the Deck's Zen 2 has it). It adds
# -march=<isa> -mtune=znver2 and always -ffp-contract=off, so no FMA contraction appears that the baseline (no FMA at all) could not
# produce: float results stay bit-identical; guest loads / stores become movbe. A binary built with it needs a CPU with that ISA (AVX2:
# the Deck and any x86 desktop since ~2015). Empty keeps the SDK's x86-64 + SSE4.1.
set(THPS_P8_ISA "${_thps_isa_default}" CACHE STRING "Target ISA for the player, guest and renderer objects (empty or e.g. x86-64-v3)")
if(THPS_P8_ISA)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        message(FATAL_ERROR "THPS_P8_ISA is x86-64 only")
    endif()
    foreach(_thps_isa_target thps_p8 ${THPS_P8_RECOMP_TARGET} thps_p8_native_renderer)
        if(TARGET ${_thps_isa_target})
            target_compile_options(${_thps_isa_target} PRIVATE "-march=${THPS_P8_ISA}" -mtune=znver2 -ffp-contract=off)
        endif()
    endforeach()
endif()

# Whole-program codegen knobs. Both are codegen only: the
# compiler's decisions (inlining, block layout, hot / cold splitting, register allocation) change, the program's semantics do not, and
# -ffp-contract=off (THPS_P8_ISA) still holds. They apply to the objects the Deck's frame runs: the player (hooks, capture, converter
# pool), the generated guest code, the native renderer library and plume.
#
# Defaults: on Linux x86-64 THPS_P8_LTO=thin-all, and THPS_P8_PGO=auto, which means
# "use" when THPS_P8_PGO_PROFILE exists and no PGO (with a STATUS line) when it does not - the profile is derived from running the title,
# so it lives in a build cache, not in git. Set
# THPS_P8_PGO / THPS_P8_LTO to empty to get the plain build.
#
# THPS_P8_PGO=generate builds an IR-instrumented player (-fprofile-generate): it writes its counters when THPS_P8_PGO_DUMP_AT=<seconds>
# has passed since start (src/pgo_dump.cpp; a Deck run ends in SIGKILL, so the at-exit write never happens) to LLVM_PROFILE_FILE.
# THPS_P8_PGO=use rebuilds with -fprofile-use=THPS_P8_PGO_PROFILE (a merged .profdata).
set(_thps_pgo_default "")
set(_thps_lto_default "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(_thps_pgo_default auto)
    set(_thps_lto_default thin-all)
endif()
set(THPS_P8_PGO "${_thps_pgo_default}" CACHE STRING "Profile-guided optimisation: empty, auto, generate, or use")
set_property(CACHE THPS_P8_PGO PROPERTY STRINGS "" auto generate use)
# The build container mounts the cache at /cache; the profile is from a heavy route of warps.
set(THPS_P8_PGO_PROFILE "/cache/sdk-prefix-repro-scratch/pgo/thp8-5c2101b-pg504.profdata" CACHE FILEPATH
    "The merged .profdata that THPS_P8_PGO=use / auto reads")
set(_thps_wp_targets thps_p8 ${THPS_P8_RECOMP_TARGET} thps_p8_native_renderer plume)
set(_thps_pgo_mode "${THPS_P8_PGO}")
if(_thps_pgo_mode STREQUAL "auto")
    if(EXISTS "${THPS_P8_PGO_PROFILE}")
        set(_thps_pgo_mode use)
    else()
        message(STATUS "THPS_P8_PGO=auto: no profile at '${THPS_P8_PGO_PROFILE}', building without PGO")
        set(_thps_pgo_mode "")
    endif()
endif()
if(_thps_pgo_mode STREQUAL "generate")
    foreach(_thps_wp_target ${_thps_wp_targets})
        if(TARGET ${_thps_wp_target})
            target_compile_options(${_thps_wp_target} PRIVATE -fprofile-generate)
        endif()
    endforeach()
    target_link_options(thps_p8 PRIVATE -fprofile-generate)
    target_sources(thps_p8 PRIVATE src/pgo_dump.cpp)
    # The pipeline cook links the instrumented renderer library, so it needs the profile runtime too (an instrumented build only).
    if(TARGET thps_p8_pipeline_cook)
        target_link_options(thps_p8_pipeline_cook PRIVATE -fprofile-generate)
    endif()
elseif(_thps_pgo_mode STREQUAL "use")
    if(NOT EXISTS "${THPS_P8_PGO_PROFILE}")
        message(FATAL_ERROR "THPS_P8_PGO=use needs THPS_P8_PGO_PROFILE (a merged .profdata); got '${THPS_P8_PGO_PROFILE}'")
    endif()
    foreach(_thps_wp_target ${_thps_wp_targets})
        if(TARGET ${_thps_wp_target})
            target_compile_options(${_thps_wp_target} PRIVATE "-fprofile-use=${THPS_P8_PGO_PROFILE}"
                -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-profile-instr-missing -Wno-backend-plugin)
        endif()
    endforeach()
elseif(_thps_pgo_mode)
    message(FATAL_ERROR "THPS_P8_PGO must be empty, auto, generate, or use")
endif()

# THPS_P8_LTO=thin: ThinLTO over the player, the renderer library and plume (linked with lld); thin-all adds the generated guest code
# (cross-partition guest calls and guest -> hook calls become inlinable).
set(THPS_P8_LTO "${_thps_lto_default}" CACHE STRING "Link-time optimisation: empty, thin, or thin-all (with the generated guest code)")
set_property(CACHE THPS_P8_LTO PROPERTY STRINGS "" thin thin-all)
if(THPS_P8_LTO)
    if(NOT THPS_P8_LTO MATCHES "^(thin|thin-all)$")
        message(FATAL_ERROR "THPS_P8_LTO must be empty, thin, or thin-all")
    endif()
    set(_thps_lto_targets thps_p8 thps_p8_native_renderer plume)
    if(THPS_P8_LTO STREQUAL "thin-all")
        list(APPEND _thps_lto_targets ${THPS_P8_RECOMP_TARGET})
    endif()
    foreach(_thps_lto_target ${_thps_lto_targets})
        if(TARGET ${_thps_lto_target})
            # The IPO property also makes CMake archive the static libraries with llvm-ar (bitcode members need its symbol table).
            set_property(TARGET ${_thps_lto_target} PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
            target_compile_options(${_thps_lto_target} PRIVATE -flto=thin)
        endif()
    endforeach()
    target_link_options(thps_p8 PRIVATE -fuse-ld=lld -flto=thin "-Wl,--thinlto-jobs=4")
    # The pipeline cook links the same (bitcode) renderer library and plume.
    if(TARGET thps_p8_pipeline_cook)
        target_link_options(thps_p8_pipeline_cook PRIVATE -fuse-ld=lld -flto=thin "-Wl,--thinlto-jobs=4")
    endif()
endif()

# Measurement knob: extra compile options for the generated guest target only (e.g. "-O3;-march=x86-64-v3"), appended after the SDK's,
# so a codegen arm differs from its control in the guest code alone. Empty (the default) changes nothing. The Deck's render walk is the
# title's own code plus the draw hook, CPU-bound, which makes guest codegen worth measuring.
set(THPS_P8_GUEST_COMPILE_OPTIONS "" CACHE STRING
    "Extra compile options for the generated guest target (a ;-list), for codegen measurements")
if(THPS_P8_GUEST_COMPILE_OPTIONS AND TARGET ${THPS_P8_RECOMP_TARGET})
    target_compile_options(${THPS_P8_RECOMP_TARGET} PRIVATE ${THPS_P8_GUEST_COMPILE_OPTIONS})
endif()

# `..` so the shared dump table is reached as "common/supported_dumps.h" - the
# same spelling thps_p8_identify uses, because it is the same file. Two gates,
# one table (dump_gate.h).
target_include_directories(thps_p8 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# debug_panel.h includes <imgui.h>. A prebuilt SDK prefix has that header in its
# own include/ and this is a no-op; a from-source SDK (REXSDK_DIR, which is how
# a build gets the runtime patches compiled in) builds imgui as an OBJECT
# library whose include directory does not reach us on its own.
if(TARGET imgui)
    get_target_property(_thps_imgui_inc imgui INTERFACE_INCLUDE_DIRECTORIES)
    if(_thps_imgui_inc)
        target_include_directories(thps_p8 PRIVATE ${_thps_imgui_inc})
    elseif(REXSDK_DIR)
        target_include_directories(thps_p8 PRIVATE "${REXSDK_DIR}/thirdparty/imgui")
    endif()
endif()

# The launcher. Runs the game as a child and reclaims what its teardown could
# not - see src/launcher/platform.h for why that cannot live in the game.
# Links nothing from the SDK on purpose: it must still build and run when the
# game does not, which is when it is most needed. A console app on Windows too
# (no WIN32 flag) - it is a CLI wrapper and needs its stdio.
add_executable(thps_p8_launch
    src/launcher/main.cpp
    src/launcher/shader_selection.cpp
    src/launcher/shader_profile_capture.cpp
    src/launcher/owned_process.cpp
    src/launcher/shader_prelaunch_prepare.cpp
    src/launcher/stage_arguments.cpp
    ../gui/src/native_translation_set.cpp
    ../gui/src/native_pipeline_cook.cpp
    ../gui/src/profile_catalog.cpp
    ../gui/src/program_version.cpp
    ../gui/src/profile_paths.cpp
    src/launcher/platform.h
    src/launcher/platform_linux.inc
    src/launcher/platform_windows.inc
    src/launcher/platform_apple.inc
    src/launcher/platform_generic.inc
)
target_compile_features(thps_p8_launch PRIVATE cxx_std_23)
target_include_directories(thps_p8_launch PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../gui/src")
target_link_libraries(thps_p8_launch PRIVATE thps_p8_runtime_settings ${CMAKE_DL_LIBS})
if(APPLE)
    # Darwin stand-ins for the Linux thread diagnostics and the x86 intrinsics (src/host_posix_compat.h): forced in, Apple only.
    target_compile_options(thps_p8 PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/host_posix_compat.h>")
    target_compile_options(thps_p8_launch PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/host_posix_compat.h>")
    # Stand-in Linux headers (sys/prctl.h) for the Apple build only.
    target_include_directories(thps_p8 BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/compat/darwin")
    target_include_directories(thps_p8_launch BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/compat/darwin")
endif()
thps_p8_anonymise_paths(thps_p8_launch)

include(CTest)
if(BUILD_TESTING)
    if(UNIX)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME launcher_restart_supervisor
            COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/launcher_restart_supervisor_test.py"
                "$<TARGET_FILE:thps_p8_launch>")
        add_test(NAME launcher_stage_arguments_supervisor
            COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/launcher_stage_arguments_supervisor_test.py"
                "$<TARGET_FILE:thps_p8_launch>")
        add_test(NAME launcher_native_translation_preflight
            COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/launcher_native_translation_preflight_test.py"
                "$<TARGET_FILE:thps_p8_launch>")
        add_test(NAME launcher_shader_selection_supervisor
            COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/launcher_shader_selection_supervisor_test.py"
                "$<TARGET_FILE:thps_p8_launch>")
    endif()
    if(THPS_P8_SDK_GENERATION STREQUAL "upstream")
        add_executable(thps_p8_upstream_cvar_shim_test tests/upstream_cvar_shim_test.cpp)
        target_link_libraries(thps_p8_upstream_cvar_shim_test PRIVATE thps_p8_upstream_compat)
        add_test(NAME upstream_cvar_shim COMMAND thps_p8_upstream_cvar_shim_test)
        # The SDK's F3/Backtick/F4/F7 overlay binds: no key on the player path, the SDK's keys with --thps_dev_surfaces.
        add_executable(thps_p8_dev_overlay_keys_test tests/dev_overlay_keys_test.cpp)
        target_link_libraries(thps_p8_dev_overlay_keys_test PRIVATE thps_p8_upstream_compat)
        add_test(NAME dev_overlay_keys COMMAND thps_p8_dev_overlay_keys_test)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(thps_p8_unplanned_exit_guard_test tests/unplanned_exit_guard_test.cpp src/unplanned_exit_guard.cpp)
        target_include_directories(thps_p8_unplanned_exit_guard_test PRIVATE src)
        target_link_libraries(thps_p8_unplanned_exit_guard_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
        target_link_options(thps_p8_unplanned_exit_guard_test PRIVATE "LINKER:--export-dynamic-symbol=exit")
        target_compile_options(thps_p8_unplanned_exit_guard_test PRIVATE -UNDEBUG)
        add_test(NAME unplanned_exit_guard COMMAND thps_p8_unplanned_exit_guard_test)
    endif()
    add_executable(thps_p8_launcher_shader_selection_test
        tests/launcher_shader_selection_test.cpp src/launcher/shader_selection.cpp)
    target_include_directories(thps_p8_launcher_shader_selection_test PRIVATE src/launcher)
    target_compile_options(thps_p8_launcher_shader_selection_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME launcher_shader_selection COMMAND thps_p8_launcher_shader_selection_test)
    add_executable(thps_p8_launcher_shader_profile_capture_test
        tests/launcher_shader_profile_capture_test.cpp src/launcher/shader_profile_capture.cpp
        src/launcher/owned_process.cpp)
    target_include_directories(thps_p8_launcher_shader_profile_capture_test PRIVATE src/launcher)
    target_compile_options(thps_p8_launcher_shader_profile_capture_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME launcher_shader_profile_capture COMMAND thps_p8_launcher_shader_profile_capture_test)
    add_executable(thps_p8_launcher_stage_arguments_test
        tests/launcher_stage_arguments_test.cpp src/launcher/stage_arguments.cpp)
    target_include_directories(thps_p8_launcher_stage_arguments_test PRIVATE src/launcher)
    target_compile_options(thps_p8_launcher_stage_arguments_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME launcher_stage_arguments COMMAND thps_p8_launcher_stage_arguments_test)
    add_executable(thps_p8_launcher_owned_process_test
        tests/owned_process_test.cpp src/launcher/owned_process.cpp)
    add_test(NAME launcher_owned_process COMMAND thps_p8_launcher_owned_process_test)
    add_executable(thps_p8_launcher_shader_prelaunch_prepare_test
        tests/launcher_shader_prelaunch_prepare_test.cpp src/launcher/shader_prelaunch_prepare.cpp
        src/launcher/shader_selection.cpp src/launcher/owned_process.cpp)
    target_include_directories(thps_p8_launcher_shader_prelaunch_prepare_test PRIVATE src/launcher)
    target_compile_options(thps_p8_launcher_shader_prelaunch_prepare_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME launcher_shader_prelaunch_prepare COMMAND thps_p8_launcher_shader_prelaunch_prepare_test)
    add_executable(thps_p8_seed_guest_load_test
        tests/thp8_seed_guest_load_test.cpp)
    target_link_libraries(thps_p8_seed_guest_load_test PRIVATE
        thps_p8_seed_guest_load)
    add_test(NAME thp8_seed_guest_load
        COMMAND thps_p8_seed_guest_load_test)

    add_executable(thps_p8_seed_preflight_test
        tests/thp8_seed_preflight_test.cpp)
    target_link_libraries(thps_p8_seed_preflight_test PRIVATE
        thps_p8_seed_preflight)
    add_test(NAME thp8_seed_preflight
        COMMAND thps_p8_seed_preflight_test
            "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/thp8_assets/expected/recomp_ui_seed")

    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    # guest_native_inflate's decoder against zlib / libdeflate reference streams and the title's gzip 1.2.4 table sizes.
    add_executable(thps_p8_native_inflate_test tests/native_inflate_test.cpp)
    target_link_libraries(thps_p8_native_inflate_test PRIVATE thps_p8_native_inflate)
    find_library(THPS_P8_LIBDEFLATE_STATIC NAMES libdeflate.a)
    if(THPS_P8_LIBDEFLATE_STATIC)
        target_link_libraries(thps_p8_native_inflate_test PRIVATE "${THPS_P8_LIBDEFLATE_STATIC}")
        target_compile_definitions(thps_p8_native_inflate_test PRIVATE THPS_TEST_LIBDEFLATE=1)
    endif()
    add_test(NAME native_inflate COMMAND thps_p8_native_inflate_test)

    add_executable(thps_p8_native_translation_dir_test tests/native_translation_dir_test.cpp)
    target_link_libraries(thps_p8_native_translation_dir_test PRIVATE thps_p8_native_translation)
    target_compile_options(thps_p8_native_translation_dir_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    # argv[1] (optional): a thps_p8_translate output directory; argv[2] (optional): the pair recipe. Both given: the census runs.
    add_test(NAME native_translation_dir COMMAND thps_p8_native_translation_dir_test)

    # Self-recorded first-view seed: trimmer, key / validator, atomic write. Game-free; --trim / --stream IN OUT MIN KEEP
    # match the reference trimmer byte for byte.
    add_executable(thps_p8_native_seed_selfrecord_test tests/native_seed_selfrecord_test.cpp)
    target_include_directories(thps_p8_native_seed_selfrecord_test PRIVATE src)
    target_compile_options(thps_p8_native_seed_selfrecord_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME native_seed_selfrecord COMMAND thps_p8_native_seed_selfrecord_test)

    add_executable(thps_p8_build_identity_test
        tests/build_identity_test.cpp)
    target_link_libraries(thps_p8_build_identity_test PRIVATE
        thps_p8_build_identity)
    add_test(NAME build_identity COMMAND thps_p8_build_identity_test)

    add_executable(thps_p8_runtime_graphics_record_test
        tests/runtime_graphics_record_test.cpp)
    target_link_libraries(thps_p8_runtime_graphics_record_test PRIVATE
        thps_p8_runtime_graphics_record)
    add_test(NAME runtime_graphics_record
        COMMAND thps_p8_runtime_graphics_record_test)

    add_executable(thps_p8_title_state_test
        tests/title_state_spine_test.cpp)
    target_link_libraries(thps_p8_title_state_test PRIVATE
        thps_p8_title_state)
    add_test(NAME title_state COMMAND thps_p8_title_state_test)

    add_executable(thps_p8_title_state_bridge_policy_test
        tests/title_state_bridge_policy_test.cpp)
    target_link_libraries(thps_p8_title_state_bridge_policy_test PRIVATE
        thps_p8_title_state_bridge_policy)
    add_test(NAME title_state_bridge_policy
        COMMAND thps_p8_title_state_bridge_policy_test)

    add_executable(thps_p8_title_state_source_test
        tests/title_state_source_test.cpp)
    target_link_libraries(thps_p8_title_state_source_test PRIVATE
        thps_p8_title_state)
    add_test(NAME title_state_source COMMAND thps_p8_title_state_source_test)

    add_executable(thps_p8_title_state_trace_test
        tests/title_state_trace_test.cpp)
    target_link_libraries(thps_p8_title_state_trace_test PRIVATE
        thps_p8_title_state)
    add_test(NAME title_state_trace COMMAND thps_p8_title_state_trace_test)
    add_test(NAME title_state_trace_ledger_parity
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/../tests/title_state_trace_ledger_parity.py
            --serializer $<TARGET_FILE:thps_p8_title_state_trace_test>
            --tool ${CMAKE_CURRENT_SOURCE_DIR}/../tools/title_state_trace_to_ledger.py)

    add_executable(thps_p8_guest_command_test
        tests/guest_command_queue_test.cpp)
    target_link_libraries(thps_p8_guest_command_test PRIVATE
        thps_p8_guest_command)
    add_test(NAME guest_command COMMAND thps_p8_guest_command_test)

    add_executable(thps_p8_clock_domains_test
        tests/clock_domains_test.cpp)
    target_link_libraries(thps_p8_clock_domains_test PRIVATE
        thps_p8_guest_command)
    add_test(NAME clock_domains COMMAND thps_p8_clock_domains_test)

    add_executable(thps_p8_fixed_scheduler_test
        tests/fixed_scheduler_test.cpp)
    target_link_libraries(thps_p8_fixed_scheduler_test PRIVATE
        thps_p8_fixed_scheduler)
    add_test(NAME fixed_scheduler COMMAND thps_p8_fixed_scheduler_test)

    add_executable(thps_p8_fixed_tick_coordinator_test
        tests/fixed_tick_coordinator_test.cpp)
    target_link_libraries(thps_p8_fixed_tick_coordinator_test PRIVATE thps_p8_fixed_tick_coordinator)
    target_compile_options(thps_p8_fixed_tick_coordinator_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_tick_coordinator COMMAND thps_p8_fixed_tick_coordinator_test)

    add_executable(thps_p8_fixed_tick_coordinator_observation_test
        tests/fixed_tick_coordinator_observation_test.cpp)
    target_link_libraries(thps_p8_fixed_tick_coordinator_observation_test PRIVATE thps_p8_fixed_tick_coordinator)
    target_compile_options(thps_p8_fixed_tick_coordinator_observation_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_tick_coordinator_observation COMMAND thps_p8_fixed_tick_coordinator_observation_test)

    add_executable(thps_p8_fixed_iteration_yield_regression_test
        tests/fixed_iteration_yield_regression_test.cpp)
    target_link_libraries(thps_p8_fixed_iteration_yield_regression_test PRIVATE thps_p8_fixed_tick_coordinator)
    target_compile_options(thps_p8_fixed_iteration_yield_regression_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_iteration_yield_regression COMMAND thps_p8_fixed_iteration_yield_regression_test)

    add_executable(thps_p8_fixed_tick_coordinator_edge_test
        tests/fixed_tick_coordinator_edge_test.cpp)
    target_link_libraries(thps_p8_fixed_tick_coordinator_edge_test PRIVATE thps_p8_fixed_tick_coordinator)
    target_compile_options(thps_p8_fixed_tick_coordinator_edge_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_tick_coordinator_edge COMMAND thps_p8_fixed_tick_coordinator_edge_test)

    add_executable(thps_p8_script_replay_clock_test
        tests/script_replay_clock_test.cpp)
    target_include_directories(thps_p8_script_replay_clock_test PRIVATE src)
    target_link_libraries(thps_p8_script_replay_clock_test PRIVATE Threads::Threads)
    target_compile_options(thps_p8_script_replay_clock_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME script_replay_clock COMMAND thps_p8_script_replay_clock_test)

    add_executable(thps_p8_script_input_sequence_test
        tests/script_input_sequence_test.cpp)
    target_include_directories(thps_p8_script_input_sequence_test PRIVATE src)
    target_compile_options(thps_p8_script_input_sequence_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME script_input_sequence COMMAND thps_p8_script_input_sequence_test)

    add_executable(thps_p8_gpu_mmio_recipient_test tests/gpu_mmio_recipient_test.cpp)
    target_include_directories(thps_p8_gpu_mmio_recipient_test PRIVATE src)
    add_test(NAME gpu_mmio_recipient COMMAND thps_p8_gpu_mmio_recipient_test)

    add_executable(thps_p8_capture_pose_gate_test tests/capture_pose_gate_test.cpp)
    target_include_directories(thps_p8_capture_pose_gate_test PRIVATE src)
    target_compile_options(thps_p8_capture_pose_gate_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME capture_pose_gate COMMAND thps_p8_capture_pose_gate_test)

    # The fork SDK presenter's guest-output identity (rex/ui/presenter.h); upstream has no such presenter.
    if(NOT THPS_P8_SDK_GENERATION STREQUAL "upstream")
    add_executable(thps_p8_native_guest_output_identity_test
        tests/native_guest_output_identity_test.cpp)
    target_link_libraries(thps_p8_native_guest_output_identity_test PRIVATE
        rex::runtime Threads::Threads)
    add_test(NAME native_guest_output_identity
        COMMAND thps_p8_native_guest_output_identity_test)
    set_tests_properties(native_guest_output_identity PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 30)
    endif()

    add_executable(thps_p8_retail_capture_ui_test tests/retail_capture_ui_test.cpp)
    target_include_directories(thps_p8_retail_capture_ui_test PRIVATE src)
    add_test(NAME retail_capture_ui COMMAND thps_p8_retail_capture_ui_test)

    add_executable(thps_p8_fixed_iteration_input_cache_test
        tests/fixed_iteration_input_cache_test.cpp)
    target_include_directories(thps_p8_fixed_iteration_input_cache_test PRIVATE src)
    target_compile_options(thps_p8_fixed_iteration_input_cache_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_iteration_input_cache COMMAND thps_p8_fixed_iteration_input_cache_test)

    add_executable(thps_p8_fixed_iteration_input_replay_test
        tests/fixed_iteration_input_replay_test.cpp)
    target_include_directories(thps_p8_fixed_iteration_input_replay_test PRIVATE src)
    target_compile_options(thps_p8_fixed_iteration_input_replay_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME fixed_iteration_input_replay COMMAND thps_p8_fixed_iteration_input_replay_test)

    add_executable(thps_p8_task_dispatch_census_test tests/task_dispatch_census_test.cpp)
    target_include_directories(thps_p8_task_dispatch_census_test PRIVATE src)
    target_compile_options(thps_p8_task_dispatch_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME task_dispatch_census COMMAND thps_p8_task_dispatch_census_test)

    add_executable(thps_p8_main_owner_callback_census_test tests/main_owner_callback_census_test.cpp)
    target_include_directories(thps_p8_main_owner_callback_census_test PRIVATE src)
    target_compile_options(thps_p8_main_owner_callback_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME main_owner_callback_census COMMAND thps_p8_main_owner_callback_census_test)

    add_executable(thps_p8_main_owner_message_census_test tests/main_owner_message_census_test.cpp)
    target_include_directories(thps_p8_main_owner_message_census_test PRIVATE src)
    target_compile_options(thps_p8_main_owner_message_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME main_owner_message_census COMMAND thps_p8_main_owner_message_census_test)

    add_executable(thps_p8_render_job_range_census_test tests/render_job_range_census_test.cpp)
    target_include_directories(thps_p8_render_job_range_census_test PRIVATE src)
    target_compile_options(thps_p8_render_job_range_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME render_job_range_census COMMAND thps_p8_render_job_range_census_test)

    add_executable(thps_p8_resource_retirement_barrier_test tests/resource_retirement_barrier_test.cpp)
    target_include_directories(thps_p8_resource_retirement_barrier_test PRIVATE src)
    add_test(NAME resource_retirement_barrier COMMAND thps_p8_resource_retirement_barrier_test)
    add_executable(thps_p8_resource_job_region_scan_test tests/resource_job_region_scan_test.cpp)
    target_include_directories(thps_p8_resource_job_region_scan_test PRIVATE src)
    add_test(NAME resource_job_region_scan COMMAND thps_p8_resource_job_region_scan_test)
    # With the native presenter linked, these renderer test targets are defined by
    # cmake/native_renderer.cmake, and defining them here as well collides on both the target and
    # the test name. The presenter build is not the default configuration, and it gains the
    # renderer's full test set instead of this subset.
    if(NOT THPS_NATIVE_PRESENTER)
    add_executable(thps_p8_native_suppression_frame_test tests/native_suppression_frame_test.cpp)
    target_include_directories(thps_p8_native_suppression_frame_test PRIVATE src)
    add_test(NAME native_suppression_frame COMMAND thps_p8_native_suppression_frame_test)

    add_executable(thps_p8_native_stream_measurement_test tests/native_stream_measurement_test.cpp)
    target_include_directories(thps_p8_native_stream_measurement_test PRIVATE src)
    add_test(NAME native_stream_measurement COMMAND thps_p8_native_stream_measurement_test)

    add_executable(thps_p8_native_title_frame_identity_test tests/native_title_frame_identity_test.cpp)
    target_include_directories(thps_p8_native_title_frame_identity_test PRIVATE src)
    add_test(NAME native_title_frame_identity COMMAND thps_p8_native_title_frame_identity_test)

    add_executable(thps_p8_native_title_clear_inputs_test tests/native_title_clear_inputs_test.cpp
        src/native_renderer/title_clear_inputs.cpp src/native_renderer/title_raster_state.cpp src/native_renderer/title_viewport.cpp)
    target_include_directories(thps_p8_native_title_clear_inputs_test PRIVATE src)
    add_test(NAME native_title_clear_inputs COMMAND thps_p8_native_title_clear_inputs_test)

    add_executable(thps_p8_native_title_postfx_inputs_test tests/native_title_postfx_inputs_test.cpp
        src/native_renderer/title_postfx_inputs.cpp src/native_renderer/title_shader_constants.cpp src/native_renderer/title_texture.cpp
        src/native_renderer/title_raster_state.cpp src/native_renderer/title_viewport.cpp
        src/native_renderer/title_shader_source.cpp src/native_renderer/title_shader_resources.cpp)
    target_include_directories(thps_p8_native_title_postfx_inputs_test PRIVATE src)
    add_test(NAME native_title_postfx_inputs COMMAND thps_p8_native_title_postfx_inputs_test)

    add_executable(thps_p8_native_title_allocation_order_test tests/native_title_allocation_order_test.cpp)
    target_include_directories(thps_p8_native_title_allocation_order_test PRIVATE src)
    add_test(NAME native_title_allocation_order COMMAND thps_p8_native_title_allocation_order_test)

    add_executable(thps_p8_native_title_resolve_inputs_test tests/native_title_resolve_inputs_test.cpp src/native_renderer/title_raster_state.cpp)
    target_include_directories(thps_p8_native_title_resolve_inputs_test PRIVATE src)
    add_test(NAME native_title_resolve_inputs COMMAND thps_p8_native_title_resolve_inputs_test)

    add_executable(thps_p8_native_title_operation_stream_test tests/native_title_operation_stream_test.cpp)
    target_include_directories(thps_p8_native_title_operation_stream_test PRIVATE src)
    add_test(NAME native_title_operation_stream COMMAND thps_p8_native_title_operation_stream_test)

    add_executable(thps_p8_native_title_frame_close_test tests/native_title_frame_close_test.cpp)
    target_include_directories(thps_p8_native_title_frame_close_test PRIVATE src)
    add_test(NAME native_title_frame_close COMMAND thps_p8_native_title_frame_close_test)
    add_executable(thps_p8_native_title_cpu_frame_test tests/native_title_cpu_frame_test.cpp
        src/native_renderer/title_cpu_frame.cpp src/native_renderer/packet_identity.cpp
        src/native_renderer/packet_fd_transport.cpp src/native_renderer/draw_packet.cpp)
    target_include_directories(thps_p8_native_title_cpu_frame_test PRIVATE src)
    add_test(NAME native_title_cpu_frame COMMAND thps_p8_native_title_cpu_frame_test)
    endif()

    # Deliberately outside the guard above and deliberately compiled against the inert branch of
    # native_presenter_lifetime.cpp: this checks the policy that decides whether the process opens a
    # window at all, and it has to be able to fail in every build rather than only in the one that
    # links the renderer.
    add_executable(thps_p8_native_presenter_policy_test tests/native_presenter_policy_test.cpp
        src/native_presenter_lifetime.cpp)
    target_include_directories(thps_p8_native_presenter_policy_test PRIVATE src)
    # The file includes the runtime's headers outside its presenter guard (memory, cvars, the scene draw hooks' declarations).
    target_link_libraries(thps_p8_native_presenter_policy_test PRIVATE rex::runtime)
    add_test(NAME native_presenter_policy COMMAND thps_p8_native_presenter_policy_test)

    add_executable(thps_p8_render_handoff_census_test tests/render_handoff_census_test.cpp)
    target_include_directories(thps_p8_render_handoff_census_test PRIVATE src)
    target_compile_options(thps_p8_render_handoff_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME render_handoff_census COMMAND thps_p8_render_handoff_census_test)

    find_package(Threads REQUIRED)
    add_executable(thps_p8_render_job_range_reducer_test tests/render_job_range_reducer_test.cpp)
    target_include_directories(thps_p8_render_job_range_reducer_test PRIVATE src)
    target_link_libraries(thps_p8_render_job_range_reducer_test PRIVATE Threads::Threads)
    add_test(NAME render_job_range_reducer COMMAND thps_p8_render_job_range_reducer_test)
    set_tests_properties(render_job_range_reducer PROPERTIES TIMEOUT 10)

    add_executable(thps_p8_render_handoff_capture_journal_test tests/render_handoff_capture_journal_test.cpp)
    target_include_directories(thps_p8_render_handoff_capture_journal_test PRIVATE src)
    target_link_libraries(thps_p8_render_handoff_capture_journal_test PRIVATE Threads::Threads)
    add_test(NAME render_handoff_capture_journal COMMAND thps_p8_render_handoff_capture_journal_test)
    set_tests_properties(render_handoff_capture_journal PROPERTIES TIMEOUT 10)

    add_executable(thps_p8_render_handoff_capture_reducer_test tests/render_handoff_capture_reducer_test.cpp)
    target_include_directories(thps_p8_render_handoff_capture_reducer_test PRIVATE src)
    target_link_libraries(thps_p8_render_handoff_capture_reducer_test PRIVATE Threads::Threads)
    target_compile_options(thps_p8_render_handoff_capture_reducer_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME render_handoff_capture_reducer COMMAND thps_p8_render_handoff_capture_reducer_test)
    set_tests_properties(render_handoff_capture_reducer PROPERTIES TIMEOUT 10)

    add_executable(thps_p8_core_physics_clock_test tests/core_physics_clock_test.cpp)
    target_include_directories(thps_p8_core_physics_clock_test PRIVATE src)
    target_compile_options(thps_p8_core_physics_clock_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME core_physics_clock COMMAND thps_p8_core_physics_clock_test)

    add_executable(thps_p8_core_displacement_census_test tests/core_displacement_census_test.cpp)
    target_include_directories(thps_p8_core_displacement_census_test PRIVATE src)
    target_compile_options(thps_p8_core_displacement_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME core_displacement_census COMMAND thps_p8_core_displacement_census_test)
    add_executable(thps_p8_collision_query_census_test tests/collision_query_census_test.cpp)
    target_include_directories(thps_p8_collision_query_census_test PRIVATE src)
    target_compile_options(thps_p8_collision_query_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME collision_query_census COMMAND thps_p8_collision_query_census_test)

    add_executable(thps_p8_triangle_primitive_census_test tests/triangle_primitive_census_test.cpp)
    target_include_directories(thps_p8_triangle_primitive_census_test PRIVATE src)
    target_compile_options(thps_p8_triangle_primitive_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME triangle_primitive_census COMMAND thps_p8_triangle_primitive_census_test)

    add_executable(thps_p8_collector_publication_census_test tests/collector_publication_census_test.cpp)
    target_include_directories(thps_p8_collector_publication_census_test PRIVATE src)
    target_compile_options(thps_p8_collector_publication_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME collector_publication_census COMMAND thps_p8_collector_publication_census_test)

    add_executable(thps_p8_physics_sibling_clock_test tests/physics_sibling_clock_test.cpp)
    target_include_directories(thps_p8_physics_sibling_clock_test PRIVATE src)
    target_compile_options(thps_p8_physics_sibling_clock_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME physics_sibling_clock COMMAND thps_p8_physics_sibling_clock_test)

    add_executable(thps_p8_deterministic_guest_delta_test tests/deterministic_guest_delta_test.cpp)
    target_include_directories(thps_p8_deterministic_guest_delta_test PRIVATE src)
    target_compile_options(thps_p8_deterministic_guest_delta_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME deterministic_guest_delta COMMAND thps_p8_deterministic_guest_delta_test)

    add_executable(thps_p8_rotation_matrix_census_test tests/rotation_matrix_census_test.cpp)
    target_include_directories(thps_p8_rotation_matrix_census_test PRIVATE src)
    target_compile_options(thps_p8_rotation_matrix_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME rotation_matrix_census COMMAND thps_p8_rotation_matrix_census_test)

    add_executable(thps_p8_finalizer_matrix_census_test tests/finalizer_matrix_census_test.cpp)
    target_include_directories(thps_p8_finalizer_matrix_census_test PRIVATE src)
    target_compile_options(thps_p8_finalizer_matrix_census_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME finalizer_matrix_census COMMAND thps_p8_finalizer_matrix_census_test)

    add_executable(thps_p8_retired_material_dispatch_test tests/retired_material_dispatch_test.cpp)
    target_include_directories(thps_p8_retired_material_dispatch_test PRIVATE src)
    add_test(NAME retired_material_dispatch COMMAND thps_p8_retired_material_dispatch_test)

    add_executable(thps_p8_query_consumption_census_test tests/query_consumption_census_test.cpp)
    target_include_directories(thps_p8_query_consumption_census_test PRIVATE src)
    target_compile_options(thps_p8_query_consumption_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME query_consumption_census COMMAND thps_p8_query_consumption_census_test)

    add_executable(thps_p8_core_reconstruction_census_test tests/core_reconstruction_census_test.cpp)
    target_include_directories(thps_p8_core_reconstruction_census_test PRIVATE src)
    target_compile_options(thps_p8_core_reconstruction_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME core_reconstruction_census COMMAND thps_p8_core_reconstruction_census_test)

    add_executable(thps_p8_collector_writer_census_test tests/collector_writer_census_test.cpp)
    target_include_directories(thps_p8_collector_writer_census_test PRIVATE src)
    target_compile_options(thps_p8_collector_writer_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME collector_writer_census COMMAND thps_p8_collector_writer_census_test)

    add_executable(thps_p8_collector_orientation_census_test tests/collector_orientation_census_test.cpp)
    target_include_directories(thps_p8_collector_orientation_census_test PRIVATE src)
    target_compile_options(thps_p8_collector_orientation_census_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME collector_orientation_census COMMAND thps_p8_collector_orientation_census_test)

    add_executable(thps_p8_matrix_writer_window_test tests/matrix_writer_window_test.cpp)
    target_include_directories(thps_p8_matrix_writer_window_test PRIVATE src)
    target_compile_options(thps_p8_matrix_writer_window_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>)
    add_test(NAME matrix_writer_window COMMAND thps_p8_matrix_writer_window_test)

    add_executable(thps_p8_main_iteration_termination_test
        tests/main_iteration_termination_test.cpp)
    target_include_directories(thps_p8_main_iteration_termination_test PRIVATE src)
    target_compile_options(thps_p8_main_iteration_termination_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME main_iteration_termination COMMAND thps_p8_main_iteration_termination_test)

    add_executable(thps_p8_native_retail_clear_test tests/native_retail_clear_test.cpp)
    target_include_directories(thps_p8_native_retail_clear_test PRIVATE src)
    target_compile_options(thps_p8_native_retail_clear_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME native_retail_clear COMMAND thps_p8_native_retail_clear_test)

    add_executable(thps_p8_retail_clear_payload_cache_test
        tests/retail_clear_payload_cache_test.cpp)
    target_include_directories(thps_p8_retail_clear_payload_cache_test PRIVATE src)
    target_compile_options(thps_p8_retail_clear_payload_cache_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME retail_clear_payload_cache COMMAND thps_p8_retail_clear_payload_cache_test)

    add_executable(thps_p8_input_epoch_test
        tests/input_epoch_test.cpp)
    target_link_libraries(thps_p8_input_epoch_test PRIVATE
        thps_p8_input_epoch)
    add_test(NAME input_epoch COMMAND thps_p8_input_epoch_test)

    add_executable(thps_p8_input_surface_ledger_test
        tests/input_surface_ledger_test.cpp)
    target_link_libraries(thps_p8_input_surface_ledger_test PRIVATE
        thps_p8_input_surface_ledger)
    add_test(NAME input_surface_ledger
        COMMAND thps_p8_input_surface_ledger_test)

    add_executable(thps_p8_frame_geometry_test
        tests/frame_geometry_test.cpp)
    target_link_libraries(thps_p8_frame_geometry_test PRIVATE
        thps_p8_frame_geometry)
    add_test(NAME frame_geometry COMMAND thps_p8_frame_geometry_test)

    add_executable(thps_p8_presented_pointer_test tests/presented_pointer_test.cpp)
    target_link_libraries(thps_p8_presented_pointer_test PRIVATE thps_p8_frame_geometry)
    add_test(NAME presented_pointer COMMAND thps_p8_presented_pointer_test)
    add_executable(thps_p8_observed_output_test tests/observed_output_test.cpp)
    target_link_libraries(thps_p8_observed_output_test PRIVATE thps_p8_frame_geometry)
    add_test(NAME observed_output COMMAND thps_p8_observed_output_test)

    # The parity harness reads the fork SDK presenter's guest output; on the upstream generation it is a stub
    # (parity_capture.h), so its writer tests are fork-only.
    if(NOT THPS_P8_SDK_GENERATION STREQUAL "upstream")
    add_executable(thps_p8_parity_guest_identity_writer_test tests/parity_guest_identity_writer_test.cpp)
    target_include_directories(thps_p8_parity_guest_identity_writer_test PRIVATE src)
    target_link_libraries(thps_p8_parity_guest_identity_writer_test PRIVATE rex::runtime)
    add_test(NAME parity_guest_identity_writer COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/parity_guest_identity_writer_test.py"
        "$<TARGET_FILE:thps_p8_parity_guest_identity_writer_test>")
    set_tests_properties(parity_guest_identity_writer PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 40)

    add_executable(thps_p8_parity_published_capture_test tests/parity_published_capture_test.cpp)
    target_include_directories(thps_p8_parity_published_capture_test PRIVATE src)
    target_link_libraries(thps_p8_parity_published_capture_test PRIVATE rex::runtime)
    add_test(NAME parity_published_capture COMMAND thps_p8_parity_published_capture_test)
    set_tests_properties(parity_published_capture PROPERTIES TIMEOUT 20)
    endif()

    add_executable(thps_p8_retail_ui_probe_test tests/retail_ui_probe_test.cpp)
    target_link_libraries(thps_p8_retail_ui_probe_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_probe COMMAND thps_p8_retail_ui_probe_test)

    add_executable(thps_p8_retail_ui_draw_capture_test tests/retail_ui_draw_capture_test.cpp)
    target_link_libraries(thps_p8_retail_ui_draw_capture_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_draw_capture COMMAND thps_p8_retail_ui_draw_capture_test)

    add_executable(thps_p8_retail_ui_shader_state_test tests/retail_ui_shader_state_test.cpp)
    target_link_libraries(thps_p8_retail_ui_shader_state_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_shader_state COMMAND thps_p8_retail_ui_shader_state_test)

    add_executable(thps_p8_native_guest_vertex_state_contract_test
        tests/native_guest_vertex_state_contract_test.cpp)
    target_include_directories(thps_p8_native_guest_vertex_state_contract_test PRIVATE
        $<TARGET_PROPERTY:rex::runtime,INTERFACE_INCLUDE_DIRECTORIES>)
    add_test(NAME native_guest_vertex_state_contract
        COMMAND thps_p8_native_guest_vertex_state_contract_test)
    set_tests_properties(native_guest_vertex_state_contract PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(thps_p8_staged_payload_witness_test tests/staged_payload_witness_test.cpp)
    target_include_directories(thps_p8_staged_payload_witness_test PRIVATE
        $<TARGET_PROPERTY:rex::runtime,INTERFACE_INCLUDE_DIRECTORIES>)
    add_test(NAME staged_payload_witness COMMAND thps_p8_staged_payload_witness_test)
    set_tests_properties(staged_payload_witness PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(thps_p8_retail_ui_gpu_sample_budget_test
        tests/retail_ui_gpu_sample_budget_test.cpp)
    target_include_directories(thps_p8_retail_ui_gpu_sample_budget_test PRIVATE src)
    target_link_libraries(thps_p8_retail_ui_gpu_sample_budget_test PRIVATE Threads::Threads)
    add_test(NAME retail_ui_gpu_sample_budget COMMAND thps_p8_retail_ui_gpu_sample_budget_test)

    add_executable(thps_p8_retail_ui_text_batch_test tests/retail_ui_text_batch_test.cpp)
    target_link_libraries(thps_p8_retail_ui_text_batch_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_text_batch COMMAND thps_p8_retail_ui_text_batch_test)

    add_executable(thps_p8_retail_ui_membership_test tests/retail_ui_membership_test.cpp)
    target_link_libraries(thps_p8_retail_ui_membership_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_membership COMMAND thps_p8_retail_ui_membership_test)

    add_executable(thps_p8_retail_ui_command_epoch_test tests/retail_ui_command_epoch_test.cpp)
    target_link_libraries(thps_p8_retail_ui_command_epoch_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_command_epoch COMMAND thps_p8_retail_ui_command_epoch_test)

    add_executable(thps_p8_retail_ui_geometry_packet_test tests/retail_ui_geometry_packet_test.cpp)
    target_link_libraries(thps_p8_retail_ui_geometry_packet_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_geometry_packet COMMAND thps_p8_retail_ui_geometry_packet_test)

    add_executable(thps_p8_retail_ui_cpu_clip_test tests/retail_ui_cpu_clip_test.cpp)
    target_link_libraries(thps_p8_retail_ui_cpu_clip_test PRIVATE thps_p8_retail_ui_probe)
    add_test(NAME retail_ui_cpu_clip COMMAND thps_p8_retail_ui_cpu_clip_test)

    add_executable(thps_p8_frontend_state_reader_test
        tests/frontend_state_reader_test.cpp)
    target_link_libraries(thps_p8_frontend_state_reader_test PRIVATE
        thps_p8_frontend_state_reader)
    add_test(NAME frontend_state_reader
        COMMAND thps_p8_frontend_state_reader_test)

    add_executable(thps_p8_frontend_readiness_witness_capture_test
        tests/frontend_readiness_witness_capture_test.cpp)
    target_link_libraries(thps_p8_frontend_readiness_witness_capture_test PRIVATE
        thps_p8_frontend_readiness_witness_capture)
    add_test(NAME frontend_readiness_witness_capture
        COMMAND thps_p8_frontend_readiness_witness_capture_test)

    add_executable(thps_p8_frontend_readiness_witness_ingress_test
        tests/frontend_readiness_witness_ingress_test.cpp)
    target_link_libraries(thps_p8_frontend_readiness_witness_ingress_test PRIVATE
        thps_p8_frontend_readiness_witness_ingress)
    add_test(NAME frontend_readiness_witness_ingress
        COMMAND thps_p8_frontend_readiness_witness_ingress_test)

    add_executable(thps_p8_pause_state_reader_test
        tests/pause_state_reader_test.cpp)
    target_link_libraries(thps_p8_pause_state_reader_test PRIVATE
        thps_p8_pause_state_reader)
    add_test(NAME pause_state_reader
        COMMAND thps_p8_pause_state_reader_test)

    add_executable(thps_p8_pause_transition_ingress_test
        tests/pause_transition_ingress_test.cpp)
    target_link_libraries(thps_p8_pause_transition_ingress_test PRIVATE
        thps_p8_pause_transition_ingress)
    add_test(NAME pause_transition_ingress
        COMMAND thps_p8_pause_transition_ingress_test)

    add_executable(thps_p8_movie_transition_ingress_test
        tests/movie_transition_ingress_test.cpp)
    target_link_libraries(thps_p8_movie_transition_ingress_test PRIVATE
        thps_p8_movie_transition_ingress)
    add_test(NAME movie_transition_ingress
        COMMAND thps_p8_movie_transition_ingress_test)

    add_executable(thps_p8_movie_updater_capture_test
        tests/movie_updater_capture_test.cpp)
    target_link_libraries(thps_p8_movie_updater_capture_test PRIVATE
        thps_p8_movie_updater_capture)
    add_test(NAME movie_updater_capture
        COMMAND thps_p8_movie_updater_capture_test)

    add_executable(thps_p8_loading_screen_transition_ingress_test
        tests/loading_screen_transition_ingress_test.cpp)
    target_link_libraries(thps_p8_loading_screen_transition_ingress_test PRIVATE
        thps_p8_loading_screen_transition_ingress)
    add_test(NAME loading_screen_transition_ingress
        COMMAND thps_p8_loading_screen_transition_ingress_test)

    add_executable(thps_p8_loading_screen_boundary_normalizer_test
        tests/loading_screen_boundary_normalizer_test.cpp)
    target_link_libraries(thps_p8_loading_screen_boundary_normalizer_test PRIVATE
        thps_p8_loading_screen_boundary_normalizer)
    add_test(NAME loading_screen_boundary_normalizer
        COMMAND thps_p8_loading_screen_boundary_normalizer_test)

    add_executable(thps_p8_loading_screen_prebind_fifo_test
        tests/loading_screen_prebind_fifo_test.cpp)
    target_link_libraries(thps_p8_loading_screen_prebind_fifo_test PRIVATE
        thps_p8_loading_screen_prebind_fifo)
    add_test(NAME loading_screen_prebind_fifo
        COMMAND thps_p8_loading_screen_prebind_fifo_test)

    add_executable(thps_p8_loading_screen_transition_capture_test
        tests/loading_screen_transition_capture_test.cpp)
    target_link_libraries(thps_p8_loading_screen_transition_capture_test PRIVATE
        thps_p8_loading_screen_transition_capture)
    add_test(NAME loading_screen_transition_capture
        COMMAND thps_p8_loading_screen_transition_capture_test)

    add_executable(thps_p8_camera_assignment_ingress_test
        tests/camera_assignment_ingress_test.cpp)
    target_link_libraries(thps_p8_camera_assignment_ingress_test PRIVATE
        thps_p8_camera_assignment_ingress)
    add_test(NAME camera_assignment_ingress
        COMMAND thps_p8_camera_assignment_ingress_test)

    add_executable(thps_p8_main_handoff_capture_test
        tests/main_handoff_capture_test.cpp)
    target_link_libraries(thps_p8_main_handoff_capture_test PRIVATE
        thps_p8_main_handoff_capture)
    add_test(NAME main_handoff_capture
        COMMAND thps_p8_main_handoff_capture_test)

    add_executable(thps_p8_main_tail_task_visit_capture_test
        tests/main_tail_task_visit_capture_test.cpp)
    target_link_libraries(thps_p8_main_tail_task_visit_capture_test PRIVATE
        thps_p8_main_tail_task_visit_capture)
    add_test(NAME main_tail_task_visit_capture
        COMMAND thps_p8_main_tail_task_visit_capture_test)

    add_executable(thps_p8_main_loop_lifetime_capture_test
        tests/main_loop_lifetime_capture_test.cpp)
    target_link_libraries(thps_p8_main_loop_lifetime_capture_test PRIVATE
        thps_p8_main_loop_lifetime_capture)
    add_test(NAME main_loop_lifetime_capture
        COMMAND thps_p8_main_loop_lifetime_capture_test)

    add_executable(thps_p8_camera_assignment_capture_test
        tests/camera_assignment_capture_test.cpp)
    target_link_libraries(thps_p8_camera_assignment_capture_test PRIVATE
        thps_p8_camera_assignment_capture)
    add_test(NAME camera_assignment_capture
        COMMAND thps_p8_camera_assignment_capture_test)

    add_executable(thps_p8_camera_lifecycle_composition_test tests/camera_lifecycle_composition_test.cpp)
    target_link_libraries(thps_p8_camera_lifecycle_composition_test PRIVATE thps_p8_camera_lifecycle_composition)
    add_test(NAME camera_lifecycle_composition COMMAND thps_p8_camera_lifecycle_composition_test)
    add_executable(thps_p8_camera_continuity_ingress_test tests/camera_continuity_ingress_test.cpp)
    target_link_libraries(thps_p8_camera_continuity_ingress_test PRIVATE thps_p8_camera_continuity_ingress)
    add_test(NAME camera_continuity_ingress COMMAND thps_p8_camera_continuity_ingress_test)
    add_executable(thps_p8_camera_lifecycle_capture_test
        tests/camera_lifecycle_capture_test.cpp)
    target_link_libraries(thps_p8_camera_lifecycle_capture_test PRIVATE
        thps_p8_camera_lifecycle_capture)
    add_test(NAME camera_lifecycle_capture
        COMMAND thps_p8_camera_lifecycle_capture_test)

    add_executable(thps_p8_camera_registry_producer_capture_test
        tests/camera_registry_producer_capture_test.cpp)
    target_link_libraries(thps_p8_camera_registry_producer_capture_test PRIVATE
        thps_p8_camera_registry_producer_capture)
    add_test(NAME camera_registry_producer_capture
        COMMAND thps_p8_camera_registry_producer_capture_test)

    add_executable(thps_p8_camera_collector_capture_test
        tests/camera_collector_capture_test.cpp)
    target_link_libraries(thps_p8_camera_collector_capture_test PRIVATE
        thps_p8_camera_collector_capture)
    add_test(NAME camera_collector_capture
        COMMAND thps_p8_camera_collector_capture_test)

    add_executable(thps_p8_skater_lifetime_ingress_test
        tests/skater_lifetime_ingress_test.cpp)
    target_link_libraries(thps_p8_skater_lifetime_ingress_test PRIVATE
        thps_p8_skater_lifetime_ingress)
    add_test(NAME skater_lifetime_ingress
        COMMAND thps_p8_skater_lifetime_ingress_test)

    add_executable(thps_p8_skater_lifetime_capture_test
        tests/skater_lifetime_capture_test.cpp)
    target_link_libraries(thps_p8_skater_lifetime_capture_test PRIVATE
        thps_p8_skater_lifetime_capture)
    add_test(NAME skater_lifetime_capture
        COMMAND thps_p8_skater_lifetime_capture_test)

    add_executable(thps_p8_level_launch_ingress_test
        tests/level_launch_ingress_test.cpp)
    target_link_libraries(thps_p8_level_launch_ingress_test PRIVATE
        thps_p8_level_launch_ingress)
    add_test(NAME level_launch_ingress
        COMMAND thps_p8_level_launch_ingress_test)

    add_executable(thps_p8_level_launch_prebind_fifo_test
        tests/level_launch_prebind_fifo_test.cpp)
    target_link_libraries(thps_p8_level_launch_prebind_fifo_test PRIVATE
        thps_p8_level_launch_prebind_fifo)
    add_test(NAME level_launch_prebind_fifo
        COMMAND thps_p8_level_launch_prebind_fifo_test)

    add_executable(thps_p8_level_launch_capture_test
        tests/level_launch_capture_test.cpp)
    target_link_libraries(thps_p8_level_launch_capture_test PRIVATE
        thps_p8_level_launch_capture)
    add_test(NAME level_launch_capture
        COMMAND thps_p8_level_launch_capture_test)

    add_executable(thps_p8_level_launch_followup_ingress_test
        tests/level_launch_followup_ingress_test.cpp)
    target_link_libraries(thps_p8_level_launch_followup_ingress_test PRIVATE
        thps_p8_level_launch_followup_ingress)
    add_test(NAME level_launch_followup_ingress
        COMMAND thps_p8_level_launch_followup_ingress_test)

    add_executable(thps_p8_level_launch_followup_prebind_fifo_test
        tests/level_launch_followup_prebind_fifo_test.cpp)
    target_link_libraries(thps_p8_level_launch_followup_prebind_fifo_test PRIVATE
        thps_p8_level_launch_followup_prebind_fifo)
    add_test(NAME level_launch_followup_prebind_fifo
        COMMAND thps_p8_level_launch_followup_prebind_fifo_test)

    add_executable(thps_p8_level_launch_followup_capture_test
        tests/level_launch_followup_capture_test.cpp)
    target_link_libraries(thps_p8_level_launch_followup_capture_test PRIVATE
        thps_p8_level_launch_followup_capture)
    add_test(NAME level_launch_followup_capture
        COMMAND thps_p8_level_launch_followup_capture_test)

    add_executable(thps_p8_level_launch_core_ingress_test
        tests/level_launch_core_ingress_test.cpp)
    target_link_libraries(thps_p8_level_launch_core_ingress_test PRIVATE
        thps_p8_level_launch_core_ingress)
    add_test(NAME level_launch_core_ingress
        COMMAND thps_p8_level_launch_core_ingress_test)

    add_executable(thps_p8_level_launch_core_prebind_fifo_test
        tests/level_launch_core_prebind_fifo_test.cpp)
    target_link_libraries(thps_p8_level_launch_core_prebind_fifo_test PRIVATE
        thps_p8_level_launch_core_prebind_fifo)
    add_test(NAME level_launch_core_prebind_fifo
        COMMAND thps_p8_level_launch_core_prebind_fifo_test)

    add_executable(thps_p8_level_launch_core_capture_test
        tests/level_launch_core_capture_test.cpp)
    target_link_libraries(thps_p8_level_launch_core_capture_test PRIVATE
        thps_p8_level_launch_core_capture)
    add_test(NAME level_launch_core_capture
        COMMAND thps_p8_level_launch_core_capture_test)

    add_executable(thps_p8_level_launch_v55_branch_test
        tests/level_launch_v55_branch_test.cpp)
    target_link_libraries(thps_p8_level_launch_v55_branch_test PRIVATE
        thps_p8_level_launch_v55_branch)
    add_test(NAME level_launch_v55_branch
        COMMAND thps_p8_level_launch_v55_branch_test)

    add_executable(thps_p8_manager_slot_transfer_v56_test
        tests/manager_slot_transfer_v56_test.cpp)
    target_link_libraries(thps_p8_manager_slot_transfer_v56_test PRIVATE
        thps_p8_manager_slot_transfer_v56)
    add_test(NAME manager_slot_transfer_v56
        COMMAND thps_p8_manager_slot_transfer_v56_test)

    add_executable(thps_p8_restart_level_v57_request_test
        tests/restart_level_v57_request_test.cpp)
    target_link_libraries(thps_p8_restart_level_v57_request_test PRIVATE
        thps_p8_restart_level_v57_request)
    add_test(NAME restart_level_v57_request
        COMMAND thps_p8_restart_level_v57_request_test)

    add_executable(thps_p8_dispatch_window_v73_probe_test
        tests/dispatch_window_v73_probe_test.cpp)
    target_link_libraries(thps_p8_dispatch_window_v73_probe_test PRIVATE
        thps_p8_dispatch_window_v73_probe)
    add_test(NAME dispatch_window_v73_probe
        COMMAND thps_p8_dispatch_window_v73_probe_test)

    add_executable(thps_p8_notify_bail_done_v58_capture_test
        tests/notify_bail_done_v58_capture_test.cpp)
    target_link_libraries(thps_p8_notify_bail_done_v58_capture_test PRIVATE
        thps_p8_notify_bail_done_v58_capture)
    add_test(NAME notify_bail_done_v58_capture
        COMMAND thps_p8_notify_bail_done_v58_capture_test)

    add_executable(thps_p8_viewport_registry_membership_v59_test
        tests/viewport_registry_membership_v59_test.cpp)
    target_link_libraries(thps_p8_viewport_registry_membership_v59_test PRIVATE
        thps_p8_viewport_registry_membership_v59)
    add_test(NAME viewport_registry_membership_v59
        COMMAND thps_p8_viewport_registry_membership_v59_test)

    add_executable(thps_p8_viewport_registry_membership_ingress_v59_test
        tests/viewport_registry_membership_ingress_v59_test.cpp)
    target_link_libraries(thps_p8_viewport_registry_membership_ingress_v59_test PRIVATE
        thps_p8_viewport_registry_membership_ingress_v59)
    add_test(NAME viewport_registry_membership_ingress_v59
        COMMAND thps_p8_viewport_registry_membership_ingress_v59_test)

    add_executable(thps_p8_viewport_registry_membership_prebind_v59_test
        tests/viewport_registry_membership_prebind_v59_test.cpp)
    target_link_libraries(thps_p8_viewport_registry_membership_prebind_v59_test PRIVATE
        thps_p8_viewport_registry_membership_prebind_v59)
    add_test(NAME viewport_registry_membership_prebind_v59
        COMMAND thps_p8_viewport_registry_membership_prebind_v59_test)

    add_executable(thps_p8_allocator_reuse_sidecar_v63_test
        tests/allocator_reuse_sidecar_v63_test.cpp)
    target_link_libraries(thps_p8_allocator_reuse_sidecar_v63_test PRIVATE
        thps_p8_allocator_reuse_sidecar_v63)
    add_test(NAME allocator_reuse_sidecar_v63
        COMMAND thps_p8_allocator_reuse_sidecar_v63_test)

    add_executable(thps_p8_producer_allocator_capture_v63_test
        tests/producer_allocator_capture_v63_test.cpp)
    target_link_libraries(thps_p8_producer_allocator_capture_v63_test PRIVATE
        thps_p8_producer_allocator_capture_v63)
    add_test(NAME producer_allocator_capture_v63
        COMMAND thps_p8_producer_allocator_capture_v63_test)

    add_executable(thps_p8_pause_setter_capture_test
        tests/pause_setter_capture_test.cpp)
    target_link_libraries(thps_p8_pause_setter_capture_test PRIVATE
        thps_p8_pause_setter_capture)
    add_test(NAME pause_setter_capture
        COMMAND thps_p8_pause_setter_capture_test)

    add_executable(thps_p8_native_exit_test
        tests/native_exit_test.cpp)
    target_link_libraries(thps_p8_native_exit_test PRIVATE
        thps_p8_native_exit)
    target_compile_options(thps_p8_native_exit_test PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    add_test(NAME native_exit COMMAND thps_p8_native_exit_test)

    add_executable(thps_p8_restart_request_test
        tests/restart_request_test.cpp)
    target_link_libraries(thps_p8_restart_request_test PRIVATE
        thps_p8_restart_request)
    add_test(NAME restart_request COMMAND thps_p8_restart_request_test
        "${CMAKE_CURRENT_BINARY_DIR}/Testing/Temporary")

    add_executable(thps_p8_title_state_hooks_test
        tests/title_state_hooks_test.cpp)
    target_link_libraries(thps_p8_title_state_hooks_test PRIVATE
        thps_p8_title_state_hooks)
    if(THPS_UI_GEOMETRY_DIAGNOSTICS)
        target_compile_definitions(thps_p8_title_state_hooks_test PRIVATE
            THPS_UI_GEOMETRY_DIAGNOSTICS=1)
    endif()
    add_test(NAME title_state_hooks COMMAND thps_p8_title_state_hooks_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/thp8_assets/expected/recomp_ui_seed")

    add_executable(thps_p8_producer_gate_test
        tests/producer_gate_test.cpp)
    target_link_libraries(thps_p8_producer_gate_test PRIVATE
        thps_p8_producer_gate)
    add_test(NAME producer_gate COMMAND thps_p8_producer_gate_test)

    add_executable(thps_p8_title_state_hook_trace_test
        tests/title_state_hook_trace_test.cpp
        src/title_state_hook_trace.cpp)
    target_include_directories(thps_p8_title_state_hook_trace_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(thps_p8_title_state_hook_trace_test PRIVATE
        cxx_std_23)
    target_link_libraries(thps_p8_title_state_hook_trace_test PRIVATE
        thps_p8_camera_lifecycle_capture)
    add_test(NAME title_state_hook_trace
        COMMAND thps_p8_title_state_hook_trace_test)
endif()
