cmake_minimum_required(VERSION 3.25)
project(thp8_shader_translator LANGUAGES C CXX)

set(THP8_SDK_SOURCE "" CACHE PATH "Exact external ReXGlue source used for translation")
set(THP8_SDK_IDENTITY "" CACHE STRING "Audited source/build receipt identity (not a guessed version)")
set(THP8_SDK_ARCHIVE_DIR "" CACHE PATH "Matching SDK build directory containing pinned glslang archives")
# Two SDK generations (docs/plans/2026-11-16-rexglue-upstream-merge.md section 7.6), detected from the source layout as in
# ../thps_p8_translate: the fork keeps the translator under src/graphics/pipeline/shader; upstream moved it to
# src/gpu/xenos/pipeline/shader (translator_sdk.h maps the renamed classes).
if(EXISTS "${THP8_SDK_SOURCE}/src/graphics/pipeline/shader/spirv_translator.cpp")
    set(THP8_SDK_GENERATION fork)
elseif(EXISTS "${THP8_SDK_SOURCE}/src/gpu/xenos/pipeline/shader/spirv_translator.cpp")
    set(THP8_SDK_GENERATION upstream)
else()
    message(FATAL_ERROR "THP8_SDK_SOURCE must name the matching initialized SDK source")
endif()
if(NOT THP8_SDK_IDENTITY MATCHES "^[A-Za-z0-9._:+/-]+$")
    message(FATAL_ERROR "Supply a nonempty THP8_SDK_IDENTITY source/build receipt identity")
endif()
if(THP8_SDK_GENERATION STREQUAL "fork")
    find_package(rexglue 0.10.0 CONFIG REQUIRED)
else()
    find_package(rexglue CONFIG REQUIRED)
    find_package(Vulkan REQUIRED)
endif()

# Compile the existing translator implementation in place: its symbols are
# deliberately hidden in rexgpu-xenos and are not an installed plugin API.
# No SDK sources or guest shader bodies are copied into this repository tool.
# Reuse the explicitly selected matching SDK build's pinned dependencies. No
# system glslang substitution and no hidden third-party rebuild/network fetch.
set(translator_archives "")
foreach(dependency SPIRV glslang MachineIndependent GenericCodeGen OSDependent OGLCompiler)
    set(archive "${THP8_SDK_ARCHIVE_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}${dependency}${CMAKE_STATIC_LIBRARY_SUFFIX}")
    if(NOT EXISTS "${archive}")
        message(FATAL_ERROR "Missing matching SDK dependency archive: ${archive}")
    endif()
    add_library(thp8_translator_${dependency} STATIC IMPORTED)
    set_target_properties(thp8_translator_${dependency} PROPERTIES IMPORTED_LOCATION "${archive}")
    list(APPEND translator_archives thp8_translator_${dependency})
endforeach()
list(JOIN translator_archives "," translator_archive_group)
if(WIN32)
    # Windows port: lld-link resolves archives in any order (no LINK_GROUP feature there), and the POSIX shim stands in for unistd.h & co.
    set(translator_archive_link ${translator_archives})
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../build/compat/windows-posix/windows_posix.cmake")
elseif(APPLE)
    # ld64 searches every archive for every undefined symbol: no RESCAN group (CMake supports the feature on ELF linkers only).
    set(translator_archive_link ${translator_archives})
else()
    set(translator_archive_link "$<LINK_GROUP:RESCAN,${translator_archive_group}>")
endif()

if(THP8_SDK_GENERATION STREQUAL "fork")
    set(shader_root "${THP8_SDK_SOURCE}/src/graphics/pipeline/shader")
    add_executable(thp8-shader-translator
        main.cpp
        "${THP8_SDK_SOURCE}/src/graphics/flags.cpp"
        "${THP8_SDK_SOURCE}/src/graphics/registers.cpp"
        "${THP8_SDK_SOURCE}/src/graphics/format/ucode.cpp"
        "${THP8_SDK_SOURCE}/src/graphics/util/draw.cpp"
        "${shader_root}/shader.cpp"
        "${shader_root}/translator.cpp"
        "${shader_root}/translator_disasm.cpp"
        "${shader_root}/spirv.cpp"
        "${shader_root}/spirv_builder.cpp"
        "${shader_root}/spirv_translator.cpp"
        "${shader_root}/spirv_translator_alu.cpp"
        "${shader_root}/spirv_translator_fetch.cpp"
        "${shader_root}/spirv_translator_memexport.cpp"
        "${shader_root}/spirv_translator_rb.cpp"
        pair_manifest.cpp)
else()
    set(shader_root "${THP8_SDK_SOURCE}/src/gpu/xenos/pipeline/shader")
    add_executable(thp8-shader-translator
        main.cpp
        "${THP8_SDK_SOURCE}/src/gpu/xenos/draw_state.cpp"
        "${THP8_SDK_SOURCE}/src/gpu/xenos/host/fixed_point.cpp"
        "${shader_root}/shader.cpp"
        "${shader_root}/translator.cpp"
        "${shader_root}/translator_disasm.cpp"
        "${shader_root}/spirv.cpp"
        "${shader_root}/spirv_builder.cpp"
        "${shader_root}/spirv_translator.cpp"
        "${shader_root}/spirv_translator_alu.cpp"
        "${shader_root}/spirv_translator_fetch.cpp"
        "${shader_root}/spirv_translator_memexport.cpp"
        "${shader_root}/spirv_translator_rb.cpp"
        pair_manifest.cpp)
endif()
target_compile_features(thp8-shader-translator PRIVATE cxx_std_23)
# __FILE__ in the SDK sources compiled above would put the builder's home directory in the shipped binary (package_native_release.py and
# tools/mirror/check_release_privacy.sh refuse that).
target_compile_options(thp8-shader-translator PRIVATE "-ffile-prefix-map=${THP8_SDK_SOURCE}=sdk" "-ffile-prefix-map=$ENV{HOME}=.")
target_include_directories(thp8-shader-translator BEFORE PRIVATE
    "${THP8_SDK_SOURCE}/include"
    "${THP8_SDK_SOURCE}/src"
    "${THP8_SDK_SOURCE}/thirdparty/xxHash"
    "${THP8_SDK_SOURCE}/thirdparty/renderdoc"
    "${THP8_SDK_SOURCE}/thirdparty/inja/third_party/include"
    "${THP8_SDK_SOURCE}/thirdparty/glslang")
target_compile_definitions(thp8-shader-translator PRIVATE
    THP8_TRANSLATOR_SDK_IDENTITY="${THP8_SDK_IDENTITY}")
if(THP8_SDK_GENERATION STREQUAL "fork")
    target_link_libraries(thp8-shader-translator PRIVATE
        rex::runtime Vulkan::Headers ${translator_archive_link})
else()
    # As ../thps_p8_translate: the in-place SDK sources see the export macros as an importing consumer; the rest comes from
    # librexbase / librexxenos. RUNPATH $ORIGIN: a stage carries the libraries beside it in translator/.
    target_include_directories(thp8-shader-translator PRIVATE "${THP8_SDK_SOURCE}/thirdparty/spdlog/include")
    target_link_libraries(thp8-shader-translator PRIVATE
        rex::base rex::xenos Vulkan::Headers ${translator_archive_link})
endif()
rexglue_apply_target_settings(thp8-shader-translator)
if(WIN32)
    thp8_windows_posix(thp8-shader-translator)
    # The in-place gpu-xenos sources are this executable's own code, not imports from a DLL.
    target_compile_definitions(thp8-shader-translator PRIVATE REX_GPU_XENOS_STATIC=1)
    if(THP8_SDK_GENERATION STREQUAL "upstream")
        # Windows only: each DLL has its own operator new, and the SDK's DLLs allocate through HostAlloc (a header before the block).
        # A std::string returned by rexbase (sha256, StringBuffer::ToString) is freed by this executable's operator delete, so the
        # executable must forward to HostAlloc too; without it real Windows stops on heap corruption (0xC0000374). ELF and Mach-O
        # already resolve one operator new for the whole process.
        rexglue_link_host_allocator(thp8-shader-translator)
    endif()
endif()
if(THP8_SDK_GENERATION STREQUAL "upstream")
    if(APPLE)
        set_target_properties(thp8-shader-translator PROPERTIES BUILD_RPATH "@loader_path" INSTALL_RPATH "@loader_path")
    else()
        set_target_properties(thp8-shader-translator PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    endif()
endif()
