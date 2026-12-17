# thps_p8_gui - the launcher's front end.
#
# A separate CMake project on purpose. Two rules hold it apart from the game:
#
#   1. The rexglue SDK never reaches this project's find_package() calls. The
#      SDK pins SDL3::SDL3 to its own static 3.5.0 the moment the game's
#      CMakeLists is parsed; RmlUi's SDL renderer needs SDL3_image, which only
#      exists against the system's shared build. Mixing them silently aliases
#      one onto the other.
#   2. Nothing here links the SDK at all. Disc identity is answered
#      by `thps_p8 --identify_disc`, so this binary stays a UI over two
#      subprocess calls and cannot fail in the dynamic linker.
#
# Configure standalone, never from the game's build tree:
#   cmake -S . -B out -G Ninja
cmake_minimum_required(VERSION 3.24)
project(thps_p8_gui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# Before anything else defines a target, including the RmlUi that FetchContent
# builds below.
#
# __FILE__ bakes absolute paths into string literals, and stripping does not
# remove them because they live in .rodata rather than in debug records. A
# per-target option would only cover the sources in this file: RmlUi is its own
# target, its headers assert liberally, and it contributed 201 absolute paths to
# the launcher on its own - more than everything else combined.
if(MSVC)
  add_compile_options("/clang:-ffile-prefix-map=$ENV{HOME}=.")
else()
  add_compile_options("-ffile-prefix-map=$ENV{HOME}=.")
endif()

# --- SDL3, shared ------------------------------------------------------------
# NO_CMAKE_PATH/NO_CMAKE_ENVIRONMENT_PATH are belt-and-braces for rule 1 above:
# RmlUi's own DependenciesForBackends.cmake does an unguarded bare
# find_package(SDL3_image), so a stray CMAKE_PREFIX_PATH entry pointing at the
# SDK would be found and would silently alias the SDK's static SDL3 in.
#
# That protection has to be switchable, because it works by ignoring
# CMAKE_PREFIX_PATH - which is also how a package manager tells CMake where its
# libraries are. A vcpkg or Homebrew-toolchain build has no SDK anywhere near
# it and needs those paths honoured. Default ON: the dangerous case is building
# beside the game, and that is the one that should not need a flag.
option(THPS_P8_GUI_ISOLATED_SDL
       "Ignore CMAKE_PREFIX_PATH when locating SDL3, so an SDK prefix cannot leak in"
       ON)

if(THPS_P8_GUI_ISOLATED_SDL)
  set(_thps_sdl_scope NO_CMAKE_PATH NO_CMAKE_ENVIRONMENT_PATH)
else()
  set(_thps_sdl_scope "")
endif()

find_package(SDL3 REQUIRED CONFIG ${_thps_sdl_scope})
find_package(SDL3_image REQUIRED CONFIG ${_thps_sdl_scope})

# --- RmlUi, pinned ----------------------------------------------------------
# A commit, not a tag. Two reasons: a pinned commit is what the licence audit
# records, and this is the exact tree the stylesheets were written against - RmlUi
# has no border-style and no grid, and which properties exist changes between
# revisions, so pinning is what makes the RCSS and the parser agree.
set(THPS_P8_RMLUI_COMMIT 588874489295b5dcd13d9eaa002ea2d73b8addbf)

include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
set(RMLUI_SVG_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_LOTTIE_PLUGIN OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  rmlui
  GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
  GIT_TAG ${THPS_P8_RMLUI_COMMIT}
  GIT_SHALLOW FALSE)
FetchContent_MakeAvailable(rmlui)

# RmlUi ships two SDL integration pieces and one convenience event loop. We take
# the first two as project sources and deliberately leave the third: its
# ProcessEvents() calls SDL_PollEvent inside its own translation unit with a
# `default: break;`, so no SDL_EVENT_GAMEPAD_* could ever reach us and the
# launcher could not be driven by a controller. Owning the loop is the whole
# point. Upstream calls these "lightweight starting points"; the files are MIT
# and are credited in NOTICE.
# The scripted offscreen test driver (THPS_P8_GUI_TEST_ACTION(S), TEST_SIZE,
# TEST_SHOTS, nav:/press:/wait:/shot:/report:) is compiled in only on request.
# Default OFF so a release or portable configure carries none of it; `make
# gui-configure` (the dev/test configure) turns it ON. When OFF those
# environment variables are inert and the code does not exist in the binary.
option(THPS_P8_GUI_TEST_HOOKS
       "Compile the offscreen test driver into thps_p8_gui (dev/test builds only)"
       OFF)

# The launcher-owned presentation table is embedded from its TSV, so the shipped
# binary needs no data file beside it and the TSV stays the single source.
set(THPS_GUI_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/settings/launcher-presentation.tsv)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/settings/launcher-presentation.tsv _thps_presentation_tsv)
file(WRITE ${THPS_GUI_GENERATED_DIR}/launcher_presentation_tsv.inc
  "constexpr std::string_view kEmbeddedLauncherPresentationTsv = R\"TSV(${_thps_presentation_tsv})TSV\";\n")

add_executable(thps_p8_gui
  src/main.cpp
  src/cpu_support.cpp
  src/appimage_thumbnail.cpp
  src/layout_report.cpp
  src/home_status.cpp
  src/disc_browser.cpp
  src/disc_verifier.cpp
  src/environment.cpp
  src/file_locations.cpp
  src/graphics_cleanup.cpp
  src/troubleshooting.cpp
  src/setup_flow.cpp
  src/launch_summary.cpp
  src/launcher_app.cpp
  src/launcher_input_source.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_presentation.cpp
  src/launcher_prompts.cpp
  src/launcher_settings_model.cpp
  src/launcher_settings_rows.cpp
  src/launcher_settings_view.cpp
  src/launcher_settings_recovery.cpp
  src/localization_catalog.cpp
  src/platform.cpp
  src/program_version.cpp
  src/profile_paths.cpp
  src/profile_cli.cpp
  src/native_translation_session.cpp
  src/native_translation_set.cpp
  src/native_pipeline_cook.cpp
  src/native_translation_view.cpp
  src/graphics_preflight.cpp
  src/shader_preparation_session.cpp
  src/profile_migration.cpp
  src/user_data_root.cpp
  src/profile_catalog.cpp
  src/profile_switch.cpp
  src/setting_schema.cpp
  src/settings_evidence_ledger.cpp
  src/settings_menu_session.cpp
  src/settings.cpp
  src/settings_authority.cpp
  src/runtime_launch_settings.cpp
  src/settings_preview_session.cpp
  src/support_export.cpp
  src/support_dump_probe.cpp
  ../common/runtime_graphics_record.cpp
  src/settings_store.cpp
  src/settings_transaction.cpp
  ${rmlui_SOURCE_DIR}/Backends/RmlUi_Platform_SDL.cpp
  ${rmlui_SOURCE_DIR}/Backends/RmlUi_Renderer_SDL.cpp)

# ../ so `common/supported_dumps.h` resolves. The same header, reached the same
# way as the identity worker - a second copy of that table would mean only one of
# the gates was ever tested.
target_include_directories(thps_p8_gui PRIVATE
  ${rmlui_SOURCE_DIR}/Backends
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${THPS_GUI_GENERATED_DIR})
target_link_libraries(thps_p8_gui PRIVATE rmlui_core SDL3::SDL3 SDL3_image::SDL3_image ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(thps_p8_gui PRIVATE advapi32)
endif()

# The one file a player needs to launch. By default it asks the existing GUI to
# Play (which naturally falls back to first-run setup); --gui opens the normal
# launcher. Keeping this as a thin executable preserves every existing
# thps_p8* filename and keeps all launch policy in the launcher.
add_executable(Project8Recomp
  src/entry.cpp
  src/platform.cpp
  src/environment.cpp)
target_link_libraries(Project8Recomp PRIVATE SDL3::SDL3)

if(WIN32)
  # ShellExecuteA, for "Open save folder". Everything else the Windows side
  # needs is in kernel32, which is linked by default.
  target_link_libraries(thps_p8_gui PRIVATE shell32)
  target_link_libraries(Project8Recomp PRIVATE shell32)
  # SHGetKnownFolderPath (shell32), CoTaskMemFree (ole32), FOLDERID_Documents (uuid): where v0.x
  # kept its saves, for first-start adoption (user_data_root.cpp).
  target_link_libraries(thps_p8_gui PRIVATE ole32 uuid)
endif()

# The install is a portable directory, so the binary has to find its libraries
# beside itself rather than at the absolute path they happened to occupy on the
# machine that built it. Without this, a release archive runs only on the build
# machine - and does so silently, because the developer's own system copy
# satisfies the link.
#
# BUILD_WITH_INSTALL_RPATH, not just INSTALL_RPATH. This is the same correction
# the identity worker already carries, and it was missing here for
# the same reason it is easy to miss: INSTALL_RPATH applies on `cmake --install`,
# and nothing ever installs this target - `make portable` copies it straight out
# of the build tree, so the shipped binary had no $ORIGIN at all.
#
# On the build machine that was invisible when system SDL3 and SDL3_image
# satisfied the link. It stops being invisible on a Steam Deck, which has
# SDL3 at an older minor version and has never had SDL3_image: the launcher
# would silently prefer the host's SDL3 over the bundled one and then fail
# outright on the image codec. The release ABI gate refuses a staged build in
# this shape rather than letting it travel.
#
# BUILD_RPATH_USE_ORIGIN is kept: it kills absolute build-machine paths in the
# cases BUILD_WITH_INSTALL_RPATH does not cover.
if(UNIX AND NOT APPLE)
  set_target_properties(thps_p8_gui Project8Recomp PROPERTIES
    BUILD_RPATH_USE_ORIGIN ON
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "$ORIGIN")
elseif(APPLE)
  set_target_properties(thps_p8_gui Project8Recomp PROPERTIES
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@loader_path")
endif()

# --- the argv renderer's test ------------------------------------------------
# Standalone and framework-free on purpose: the launcher's other tests are
# Python and drive the built executables, and this one is four pure functions.
# It links nothing but settings.cpp, so it builds and runs in a second and
# cannot be broken by an SDL or RmlUi problem.
#
# The omit-empty rule is what it exists to hold - see settings.h.
add_executable(thps_p8_gui_settings_test
  tests/test_settings.cpp
  src/settings.cpp)
target_compile_features(thps_p8_gui_settings_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_profile_paths_test
  tests/test_profile_paths.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_profile_paths_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_shader_preparation_session_test
  tests/test_shader_preparation_session.cpp
  src/shader_preparation_session.cpp)
target_compile_features(thps_p8_gui_shader_preparation_session_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_profile_cli_test
  tests/test_profile_cli.cpp
  src/launcher_localization.cpp
  src/localization_catalog.cpp
  src/profile_cli.cpp
  src/program_version.cpp
  src/profile_paths.cpp
  src/settings.cpp)
target_compile_features(thps_p8_gui_profile_cli_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_profile_migration_test
  tests/test_profile_migration.cpp
  src/profile_migration.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_profile_migration_test PRIVATE cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(thps_p8_gui_profile_migration_test PRIVATE Threads::Threads)

add_executable(thps_p8_gui_user_data_root_test
  tests/test_user_data_root.cpp
  src/user_data_root.cpp
  src/profile_migration.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_user_data_root_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_user_data_root_test PRIVATE Threads::Threads)
if(WIN32)
  target_link_libraries(thps_p8_gui_user_data_root_test PRIVATE shell32 ole32 uuid)
endif()

add_executable(thps_p8_gui_profile_catalog_test
  tests/test_profile_catalog.cpp
  src/profile_catalog.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_profile_catalog_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_profile_catalog_test PRIVATE Threads::Threads)

add_executable(thps_p8_gui_profile_switch_test
  tests/test_profile_switch.cpp
  src/profile_switch.cpp
  src/profile_catalog.cpp
  src/profile_cli.cpp
  src/program_version.cpp
  src/profile_paths.cpp
  src/launcher_localization.cpp
  src/localization_catalog.cpp
  src/settings.cpp)
target_compile_features(thps_p8_gui_profile_switch_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_setting_schema_test
  tests/test_setting_schema.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_setting_schema_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_settings_store_test
  tests/test_settings_store.cpp
  src/setting_schema.cpp
  src/settings_store.cpp)
target_compile_features(thps_p8_gui_settings_store_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_settings_transaction_test
  tests/test_settings_transaction.cpp
  src/setting_schema.cpp
  src/settings_transaction.cpp)
target_compile_features(thps_p8_gui_settings_transaction_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_settings_preview_session_test
  tests/test_settings_preview_session.cpp
  src/settings_preview_session.cpp)
target_compile_features(thps_p8_gui_settings_preview_session_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_localization_catalog_test
  tests/test_localization_catalog.cpp
  src/localization_catalog.cpp)
target_compile_features(thps_p8_gui_localization_catalog_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_localization_test
  tests/test_launcher_localization.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/launcher_settings_rows.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_launcher_localization_test PRIVATE cxx_std_20)
target_compile_definitions(thps_p8_gui_launcher_localization_test PRIVATE
  THPS_TEST_UI_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/ui")

add_executable(thps_p8_gui_launcher_input_source_test
  tests/test_launcher_input_source.cpp
  src/launcher_input_source.cpp)
target_compile_features(thps_p8_gui_launcher_input_source_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_input_policy_test
  tests/test_launcher_input_policy.cpp)
target_compile_features(thps_p8_gui_launcher_input_policy_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_stick_navigation_test
  tests/test_launcher_stick_navigation.cpp)
target_compile_features(thps_p8_gui_launcher_stick_navigation_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_navigation_test
  tests/test_launcher_navigation.cpp
  src/launcher_navigation.cpp)
target_compile_features(thps_p8_gui_launcher_navigation_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_cpu_support_test
  tests/test_cpu_support.cpp
  src/cpu_support.cpp)
target_compile_features(thps_p8_gui_cpu_support_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_prompts_test
  tests/test_launcher_prompts.cpp
  src/launcher_prompts.cpp
  src/launcher_navigation.cpp
  src/launcher_input_source.cpp)
target_compile_features(thps_p8_gui_launcher_prompts_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_settings_rows_test
  tests/test_launcher_settings_rows.cpp
  src/launcher_settings_model.cpp
  src/launcher_settings_rows.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_launcher_settings_rows_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_pending_pick_test tests/test_pending_pick.cpp)
target_compile_features(thps_p8_gui_pending_pick_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_pending_pick_test PRIVATE rmlui_core SDL3::SDL3)

add_executable(thps_p8_gui_settings_evidence_ledger_test
  tests/test_settings_evidence_ledger.cpp
  src/settings_evidence_ledger.cpp)
target_compile_features(thps_p8_gui_settings_evidence_ledger_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_settings_authority_test
  tests/test_settings_authority.cpp
  src/setting_schema.cpp
  src/settings.cpp
  src/settings_authority.cpp
  src/runtime_launch_settings.cpp
  src/settings_evidence_ledger.cpp
  src/settings_store.cpp
  src/settings_transaction.cpp)
target_compile_features(thps_p8_gui_settings_authority_test PRIVATE cxx_std_20)
target_compile_definitions(thps_p8_gui_settings_authority_test
  PRIVATE THPS_RUNTIME_LAUNCH_TESTING=1)

add_executable(thps_p8_gui_launcher_settings_model_test
  tests/test_launcher_settings_model.cpp
  src/launcher_settings_model.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_launcher_settings_model_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_settings_menu_session_test
  tests/test_settings_menu_session.cpp
  src/launcher_settings_model.cpp
  src/setting_schema.cpp
  src/settings_menu_session.cpp
  src/settings_transaction.cpp)
target_compile_features(thps_p8_gui_settings_menu_session_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_launcher_settings_recovery_test
  tests/test_launcher_settings_recovery.cpp
  src/launcher_settings_recovery.cpp)
target_compile_features(thps_p8_gui_launcher_settings_recovery_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_support_export_test
  tests/test_support_export.cpp
  src/support_export.cpp
  src/support_dump_probe.cpp
  ../common/runtime_graphics_record.cpp
  src/program_version.cpp
  src/profile_paths.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_support_export_test PRIVATE cxx_std_20)
if(WIN32)
  target_link_libraries(thps_p8_gui_support_export_test PRIVATE advapi32)
endif()

add_executable(thps_p8_gui_support_dump_probe_test
  tests/test_support_dump_probe.cpp
  src/support_dump_probe.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_support_dump_probe_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_platform_bounded_run_test
  tests/test_platform_bounded_run.cpp
  src/platform.cpp
  src/environment.cpp)
target_compile_features(thps_p8_gui_platform_bounded_run_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_platform_bounded_run_test PRIVATE SDL3::SDL3)
if(WIN32)
  target_link_libraries(thps_p8_gui_platform_bounded_run_test PRIVATE shell32)
endif()

add_executable(thps_p8_gui_home_status_test
  tests/test_home_status.cpp
  src/home_status.cpp
  src/platform.cpp
  src/environment.cpp)
target_compile_features(thps_p8_gui_home_status_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_home_status_test PRIVATE SDL3::SDL3)
if(WIN32)
  target_link_libraries(thps_p8_gui_home_status_test PRIVATE shell32)
endif()

add_executable(thps_p8_gui_native_translation_session_test
  tests/test_native_translation_session.cpp
  src/native_translation_session.cpp
  src/native_translation_set.cpp
  src/native_pipeline_cook.cpp
  src/platform.cpp
  src/environment.cpp)
target_compile_features(thps_p8_gui_native_translation_session_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_native_translation_session_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(thps_p8_gui_native_translation_session_test PRIVATE shell32)
endif()

add_executable(thps_p8_gui_native_translation_view_test
  tests/test_native_translation_view.cpp
  src/native_translation_view.cpp
  src/graphics_preflight.cpp
  src/native_translation_session.cpp
  src/native_translation_set.cpp
  src/native_pipeline_cook.cpp
  src/platform.cpp
  src/environment.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/launcher_settings_rows.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_native_translation_view_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_native_translation_view_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(thps_p8_gui_native_translation_view_test PRIVATE shell32)
endif()

add_executable(thps_p8_gui_graphics_preflight_test
  tests/test_graphics_preflight.cpp
  src/graphics_preflight.cpp
  src/native_pipeline_cook.cpp
  src/native_translation_set.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/launcher_settings_rows.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_graphics_preflight_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_graphics_preflight_test PRIVATE SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS})

add_executable(thps_p8_gui_setup_flow_test
  tests/test_setup_flow.cpp
  src/setup_flow.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/launcher_settings_rows.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_setup_flow_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_file_locations_test
  tests/test_file_locations.cpp
  src/file_locations.cpp
  src/troubleshooting.cpp
  src/program_version.cpp
  src/profile_paths.cpp)
target_compile_features(thps_p8_gui_file_locations_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_graphics_cleanup_test
  tests/test_graphics_cleanup.cpp
  src/graphics_cleanup.cpp
  src/file_locations.cpp
  src/profile_paths.cpp
  src/program_version.cpp
  src/native_translation_set.cpp
  src/native_pipeline_cook.cpp)
target_compile_features(thps_p8_gui_graphics_cleanup_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_graphics_cleanup_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

add_executable(thps_p8_gui_appimage_thumbnail_test
  tests/test_appimage_thumbnail.cpp
  src/appimage_thumbnail.cpp)
target_compile_features(thps_p8_gui_appimage_thumbnail_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_environment_test
  tests/test_environment.cpp
  src/environment.cpp)
target_compile_features(thps_p8_gui_environment_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_disc_browser_test
  tests/test_disc_browser.cpp
  src/disc_browser.cpp)
target_compile_features(thps_p8_gui_disc_browser_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_disc_verifier_test
  tests/test_disc_verifier.cpp
  src/disc_verifier.cpp
  src/platform.cpp
  src/environment.cpp)
target_compile_features(thps_p8_gui_disc_verifier_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_disc_verifier_test PRIVATE SDL3::SDL3 Threads::Threads)
if(WIN32)
  target_link_libraries(thps_p8_gui_disc_verifier_test PRIVATE shell32)
endif()

add_executable(thps_p8_gui_launch_summary_test
  tests/test_launch_summary.cpp
  src/launch_summary.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/launcher_settings_model.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_launch_summary_test PRIVATE cxx_std_20)

add_executable(thps_p8_gui_layout_report_test
  tests/test_layout_report.cpp
  src/layout_report.cpp)
target_compile_features(thps_p8_gui_layout_report_test PRIVATE cxx_std_20)
target_link_libraries(thps_p8_gui_layout_report_test PRIVATE rmlui_core)
target_compile_definitions(thps_p8_gui_layout_report_test PRIVATE
  THPS_TEST_UI_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/ui")

add_executable(thps_p8_gui_launcher_settings_view_test
  tests/test_launcher_settings_view.cpp
  src/launcher_settings_view.cpp
  src/launcher_presentation.cpp
  src/launcher_settings_rows.cpp
  src/launcher_settings_model.cpp
  src/launch_summary.cpp
  src/launcher_localization.cpp
  src/launcher_navigation.cpp
  src/launcher_prompts.cpp
  src/launcher_input_source.cpp
  src/localization_catalog.cpp
  src/setting_schema.cpp)
target_compile_features(thps_p8_gui_launcher_settings_view_test PRIVATE cxx_std_20)
target_include_directories(thps_p8_gui_launcher_settings_view_test PRIVATE
  ${THPS_GUI_GENERATED_DIR})

enable_testing()
add_test(NAME settings COMMAND thps_p8_gui_settings_test)
add_test(NAME appimage_thumbnail COMMAND thps_p8_gui_appimage_thumbnail_test)
add_test(NAME profile_paths COMMAND thps_p8_gui_profile_paths_test)
add_test(NAME shader_preparation_session COMMAND thps_p8_gui_shader_preparation_session_test)
add_test(NAME profile_cli COMMAND thps_p8_gui_profile_cli_test)
add_test(NAME profile_migration COMMAND thps_p8_gui_profile_migration_test)
add_test(NAME user_data_root COMMAND thps_p8_gui_user_data_root_test)
add_test(NAME profile_catalog COMMAND thps_p8_gui_profile_catalog_test)
add_test(NAME profile_switch COMMAND thps_p8_gui_profile_switch_test)
add_test(NAME setup_flow COMMAND thps_p8_gui_setup_flow_test)
add_test(NAME environment COMMAND thps_p8_gui_environment_test)
add_test(NAME file_locations COMMAND thps_p8_gui_file_locations_test)
add_test(NAME graphics_cleanup COMMAND thps_p8_gui_graphics_cleanup_test)
add_test(NAME disc_browser COMMAND thps_p8_gui_disc_browser_test)
add_test(NAME disc_verifier COMMAND thps_p8_gui_disc_verifier_test)
add_test(NAME setting_schema COMMAND thps_p8_gui_setting_schema_test)
add_test(NAME settings_store COMMAND thps_p8_gui_settings_store_test)
add_test(NAME settings_transaction COMMAND thps_p8_gui_settings_transaction_test)
add_test(NAME settings_preview_session COMMAND thps_p8_gui_settings_preview_session_test)
add_test(NAME localization_catalog COMMAND thps_p8_gui_localization_catalog_test)
add_test(NAME launcher_localization COMMAND thps_p8_gui_launcher_localization_test)
add_test(NAME launcher_input_source COMMAND thps_p8_gui_launcher_input_source_test)
add_test(NAME launcher_input_policy COMMAND thps_p8_gui_launcher_input_policy_test)
add_test(NAME launcher_stick_navigation COMMAND thps_p8_gui_launcher_stick_navigation_test)
add_test(NAME launcher_navigation COMMAND thps_p8_gui_launcher_navigation_test)
add_test(NAME launcher_prompts COMMAND thps_p8_gui_launcher_prompts_test)
add_test(NAME cpu_support COMMAND thps_p8_gui_cpu_support_test)
add_test(NAME launcher_settings_rows COMMAND thps_p8_gui_launcher_settings_rows_test)
add_test(NAME pending_pick COMMAND thps_p8_gui_pending_pick_test)
add_test(NAME settings_evidence_ledger COMMAND thps_p8_gui_settings_evidence_ledger_test)
add_test(NAME settings_authority COMMAND thps_p8_gui_settings_authority_test)
add_test(NAME launcher_settings_model COMMAND thps_p8_gui_launcher_settings_model_test)
add_test(NAME settings_menu_session COMMAND thps_p8_gui_settings_menu_session_test)
add_test(NAME launcher_settings_recovery COMMAND thps_p8_gui_launcher_settings_recovery_test)
add_test(NAME support_export COMMAND thps_p8_gui_support_export_test)
add_test(NAME support_dump_probe COMMAND thps_p8_gui_support_dump_probe_test)
add_test(NAME platform_bounded_run COMMAND thps_p8_gui_platform_bounded_run_test)
add_test(NAME layout_report COMMAND thps_p8_gui_layout_report_test)
add_test(NAME home_status COMMAND thps_p8_gui_home_status_test)
add_test(NAME native_translation_session COMMAND thps_p8_gui_native_translation_session_test)
if(NOT WIN32)
  add_test(NAME native_translation_disk_full
           COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/disk_full_tmpfs.sh
                   $<TARGET_FILE:thps_p8_gui_native_translation_session_test>)
  set_tests_properties(native_translation_disk_full PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_test(NAME native_translation_view COMMAND thps_p8_gui_native_translation_view_test)
add_test(NAME graphics_preflight COMMAND thps_p8_gui_graphics_preflight_test)
add_test(NAME launch_summary COMMAND thps_p8_gui_launch_summary_test)
add_test(NAME launcher_settings_view COMMAND thps_p8_gui_launcher_settings_view_test)
add_test(NAME player_entry_help COMMAND Project8Recomp --help)

# Assets are looked up next to the executable first so an installed portable
# directory is self-contained; this fallback is what makes `gui-run` work
# straight out of the build tree without an install step.
# The source assets/ directory, as a fallback when none is staged beside the
# executable. It is a developer convenience - it lets the build tree run without
# an install step - and it is an absolute path compiled into the binary as a
# string literal, so -ffile-prefix-map cannot reach it and stripping does not
# remove it. A shipped build has assets beside it and never consults this, so
# release packaging turns it off rather than publishing the build machine's
# directory layout.
option(THPS_P8_GUI_EMBED_SOURCE_ASSET_PATH
       "Compile in the source assets/ path as a fallback (developer convenience)"
       ON)

if(THPS_P8_GUI_EMBED_SOURCE_ASSET_PATH)
  set(_thps_gui_source_assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
else()
  set(_thps_gui_source_assets "assets")
endif()

if(THPS_P8_GUI_TEST_HOOKS)
  target_compile_definitions(thps_p8_gui PRIVATE THPS_P8_GUI_TEST_HOOKS=1)
endif()

target_compile_definitions(thps_p8_gui PRIVATE
  # Not optional and not defaulted: both backend headers #error without it, and
  # the .cpp files silently compile their SDL2 branch if it is wrong.
  RMLUI_SDL_VERSION_MAJOR=3
  THPS_P8_GUI_SOURCE_ASSETS="${_thps_gui_source_assets}"
  THPS_P8_GUI_RMLUI_COMMIT="${THPS_P8_RMLUI_COMMIT}")

# The path remapping this needs is set with add_compile_options near the top of
# this file, so that it also covers RmlUi.

# The portable-directory layout the amended distribution shape calls for: the
# binary and its assets sit in one relocatable folder.
#
# A separate always-run target rather than POST_BUILD on the executable. A
# POST_BUILD command only fires when the target itself relinks, so editing only
# an .rml or .rcss left a stale copy staged next to the binary and the program
# rendered the old document while reporting a successful build. Copying is
# cheap; being silently wrong is not.
#
# The destination is removed first because copy_directory only ever adds: a file
# deleted from the source stays in the staged copy indefinitely. That is not
# hypothetical - the window icon changed from PNG to BMP and the dead PNG kept
# being staged, and would have kept being shipped, because nothing ever removes
# it. An asset tree that cannot lose a file is not a copy of the source.
add_custom_target(thps_p8_gui_assets ALL
  COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:thps_p8_gui>/assets
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:thps_p8_gui>/assets
  COMMENT "Staging assets/ beside thps_p8_gui")
add_dependencies(thps_p8_gui_assets thps_p8_gui)
