# Explicit, offline dependency admission; never silently use a mutable checkout.
set(THPS_PLUME_SOURCE_DIR "" CACHE PATH "Pinned Plume checkout with recursive dependencies")
find_package(Git REQUIRED)
function(thps_require_pin directory revision)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${directory}" rev-parse HEAD
    OUTPUT_VARIABLE actual OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  if(NOT actual IN_LIST revision)
    message(FATAL_ERROR "Plume pin mismatch in ${directory}: ${actual}, expected one of ${revision}")
  endif()
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${directory}" status --porcelain --untracked-files=no
    OUTPUT_VARIABLE dirty COMMAND_ERROR_IS_FATAL ANY)
  if(NOT dirty STREQUAL "")
    message(FATAL_ERROR "Modified Plume dependency: ${directory}")
  endif()
endfunction()
# Plume comes from the project fork (recomp/config/plume-pin.json): the pinned upstream commit plus
# the 2D-array texture view dimension, the D24_UNORM_S8_UINT render format, the pipeline cache and the Wayland surface, on `thp8/main`. Pinned by hash, so a dirty or
# moved checkout still fails closed; the patch series that preceded the fork is retired.
# Either commit is the same Plume: the private fork commit, or its public snapshot (github.com/theokyr/plume-thp8, tag
# thp8-native-v1.0.0-beta; tools/mirror/stage_forks.sh, deterministic).
thps_require_pin("${THPS_PLUME_SOURCE_DIR}" "6cc20b416dc5589f62e770ec0fed86ca645d8529;84409e15eabfc9364f1a6cdd0d7558a236fba703")
thps_require_pin("${THPS_PLUME_SOURCE_DIR}/contrib/D3D12MemoryAllocator" 9ef66bc14edd10dee0de3a545b98578363552f66)
thps_require_pin("${THPS_PLUME_SOURCE_DIR}/contrib/Vulkan-Headers" 2fa203425eb4af9dfc6b03f97ef72b0b5bcb8350)
thps_require_pin("${THPS_PLUME_SOURCE_DIR}/contrib/VulkanMemoryAllocator" 29b35ea4232688c0f42cdff0c10848290760a417)
thps_require_pin("${THPS_PLUME_SOURCE_DIR}/contrib/volk" be3dbd49bf77052665e96b6c7484af855e7e5f67)
set(PLUME_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${THPS_PLUME_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/plume")
add_library(thps_p8_native_renderer STATIC
  src/native_renderer/draw_packet.cpp
  src/native_renderer/packet_identity.cpp
  src/native_renderer/title_cpu_frame.cpp
  src/native_renderer/execution_ledger.cpp
  src/native_renderer/title_postfx_graph.cpp
  src/native_renderer/renderer.cpp
  src/native_renderer/plume_backend.cpp
  src/native_renderer/spirv_image_binding.cpp
  src/native_renderer/packet_fd_transport.cpp
  src/native_renderer/replay_main.cpp
  src/native_renderer/live_title_renderer.h)
target_include_directories(thps_p8_native_renderer PUBLIC src)
if(WIN32)
  # Windows port: the offline replay tool (thps_p8_native_replay's body, POSIX file paths throughout) is not built; the player and the
  # pipeline cook reference nothing in it.
  get_target_property(_thps_renderer_sources thps_p8_native_renderer SOURCES)
  list(FILTER _thps_renderer_sources EXCLUDE REGEX "replay_main\\.cpp$")
  set_property(TARGET thps_p8_native_renderer PROPERTY SOURCES ${_thps_renderer_sources})
endif()
target_link_libraries(thps_p8_native_renderer PRIVATE plume ${CMAKE_DL_LIBS})
if(APPLE)
  # Darwin stand-ins for the Linux thread diagnostics and the x86 intrinsics (src/host_posix_compat.h): forced in, Apple only.
  target_compile_options(thps_p8_native_renderer PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/host_posix_compat.h>")
  # Plume's Apple half (plume_apple.mm: the Cocoa window wrapper, the IOKit vendor query; plume_metal.cpp) names no frameworks itself.
  target_link_libraries(thps_p8_native_renderer PRIVATE "-framework Foundation" "-framework AppKit" "-framework QuartzCore"
                        "-framework Metal" "-framework IOKit" "-framework CoreFoundation" objc)
endif()
target_compile_features(thps_p8_native_renderer PUBLIC cxx_std_23)
add_executable(thps_p8_native_replay src/native_renderer/replay_entry.cpp)
# The pipeline half of "Prepare graphics" (owner decision 2026-11-20): creates the shipped recipe's pipelines on the player's device through
# the presenter's own prewarm and VkPipelineCache (src/native_renderer/pipeline_cook_main.cpp; staged as translator/thps_p8_pipeline_cook).
add_executable(thps_p8_pipeline_cook src/native_renderer/pipeline_cook_main.cpp
  # The cook key and receipt are the launcher's own code (standard library only), so the tool and the gates cannot disagree.
  "${CMAKE_CURRENT_SOURCE_DIR}/../gui/src/native_pipeline_cook.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../gui/src/native_translation_set.cpp")
target_include_directories(thps_p8_pipeline_cook PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../gui/src")
target_link_libraries(thps_p8_pipeline_cook PRIVATE thps_p8_native_renderer ${CMAKE_DL_LIBS})
if(APPLE)
  target_compile_options(thps_p8_pipeline_cook PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/host_posix_compat.h>")
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(thps_p8_pipeline_cook PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Reuse the production codec without linking a GPU backend into the profiler.
  add_executable(thps_p8_native_transport_profile src/native_renderer/transport_profile_main.cpp
    src/native_renderer/packet_fd_transport.cpp src/native_renderer/packet_identity.cpp
    src/native_renderer/draw_packet.cpp)
  target_include_directories(thps_p8_native_transport_profile PRIVATE src)
  target_compile_features(thps_p8_native_transport_profile PRIVATE cxx_std_23)
  target_link_options(thps_p8_native_transport_profile PRIVATE -static-libstdc++ -static-libgcc)
  # This entry point calls only CPU preparation helpers from the production library.
  add_executable(thps_p8_native_cpu_prepare_profile src/native_renderer/cpu_prepare_profile_main.cpp)
  target_link_libraries(thps_p8_native_cpu_prepare_profile PRIVATE thps_p8_native_renderer)
  target_link_options(thps_p8_native_cpu_prepare_profile PRIVATE -static-libstdc++ -static-libgcc)
endif()
add_executable(thps_p8_native_same_input_replay_test tests/native_same_input_replay_test.cpp)
target_include_directories(thps_p8_native_same_input_replay_test PRIVATE src)
target_compile_features(thps_p8_native_same_input_replay_test PRIVATE cxx_std_23)
add_test(NAME native_same_input_replay COMMAND thps_p8_native_same_input_replay_test)
add_executable(thps_p8_native_scene_mark_gate_test tests/native_scene_mark_gate_test.cpp)
target_include_directories(thps_p8_native_scene_mark_gate_test PRIVATE src)
target_compile_features(thps_p8_native_scene_mark_gate_test PRIVATE cxx_std_23)
add_test(NAME native_scene_mark_gate COMMAND thps_p8_native_scene_mark_gate_test)
add_executable(thps_p8_native_preconvert_select_test tests/native_preconvert_select_test.cpp)
target_include_directories(thps_p8_native_preconvert_select_test PRIVATE src)
target_compile_features(thps_p8_native_preconvert_select_test PRIVATE cxx_std_23)
add_test(NAME native_preconvert_select COMMAND thps_p8_native_preconvert_select_test)
add_executable(thps_p8_native_spirv_image_binding_test tests/native_spirv_image_binding_test.cpp)
target_link_libraries(thps_p8_native_spirv_image_binding_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_spirv_image_binding COMMAND thps_p8_native_spirv_image_binding_test)
add_executable(thps_p8_native_spirv_output_swap_test tests/native_spirv_output_swap_test.cpp)
target_link_libraries(thps_p8_native_spirv_output_swap_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_spirv_output_swap COMMAND thps_p8_native_spirv_output_swap_test)
target_link_libraries(thps_p8_native_replay PRIVATE thps_p8_native_renderer)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(X11 REQUIRED)
  target_link_libraries(thps_p8_native_renderer PRIVATE X11::X11)
  target_link_options(thps_p8_native_replay PRIVATE -static-libstdc++ -static-libgcc)
endif()
# Offline authored bring-up shaders. No compiler is invoked by the replay.
find_program(THPS_GLSLANG glslangValidator REQUIRED)
find_program(THPS_SPIRV_VAL spirv-val REQUIRED)
# The pinned glslang is a copied binary with its shared libraries beside it and no RPATH, so it needs them on its search path. Without this, recompiling
# any shader fails with "error while loading shared libraries: libglslang.so.16" and only the .spv files left from an earlier build keep working - which is
# how the checker's surface-space variants were found to be unbuildable (2026-10-21).
get_filename_component(THPS_SHADER_TOOL_DIR "${THPS_GLSLANG}" DIRECTORY)
set(THPS_SHADER_TOOL_ENV "${CMAKE_COMMAND}" -E env "LD_LIBRARY_PATH=${THPS_SHADER_TOOL_DIR}")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/dependencies.json" dependency_manifest)
foreach(tool IN ITEMS glslangValidator spirv-val)
  if(tool STREQUAL "glslangValidator")
    set(tool_path "${THPS_GLSLANG}")
  else()
    set(tool_path "${THPS_SPIRV_VAL}")
  endif()
  string(JSON expected_tool_hash GET "${dependency_manifest}" bringup_shader_tools "${tool}" sha256)
  if(tool STREQUAL "glslangValidator")
    set(expected_glslang_hash "${expected_tool_hash}")
  else()
    set(expected_spirv_val_hash "${expected_tool_hash}")
  endif()
  file(SHA256 "${tool_path}" actual_tool_hash)
  # Always report what was resolved and where: this is the value that decides whether the shader step
  # is allowed to run, and which host it resolves on is exactly the host/container split being
  # tracked. A silent match is as important to see as a mismatch.
  message(STATUS
    "offline shader tool ${tool}: ${tool_path} sha256=${actual_tool_hash} "
    "pinned=${expected_tool_hash}")
  if(NOT actual_tool_hash STREQUAL expected_tool_hash)
    # A warning, not a failure: this resolves the tool on whichever host ran cmake, while the build
    # may run elsewhere with a different binary at the same path - the host-vs-container split this
    # tree actually has. The build-time stamp below is what enforces the pin, because it runs
    # immediately before a shader is compiled. Failing here would only make a container configure
    # impossible without protecting anything.
    message(WARNING
      "shader tool resolved at configure time does not match the pin: ${tool} "
      "(${actual_tool_hash} against ${expected_tool_hash}); shader compilation will be refused at "
      "build time unless the pinned binary is the one that runs")
  endif()
endforeach()

# Build-time enforcement of the pin, as a dependency of every shader below.
set(THPS_SHADER_TOOL_STAMP "${CMAKE_CURRENT_BINARY_DIR}/shader-tools.stamp")
add_custom_command(OUTPUT "${THPS_SHADER_TOOL_STAMP}"
  COMMAND "${CMAKE_COMMAND}"
    "-DTHPS_GLSLANG=${THPS_GLSLANG}"
    "-DTHPS_SPIRV_VAL=${THPS_SPIRV_VAL}"
    "-DTHPS_EXPECT_GLSLANG=${expected_glslang_hash}"
    "-DTHPS_EXPECT_SPIRV_VAL=${expected_spirv_val_hash}"
    "-DSTAMP=${THPS_SHADER_TOOL_STAMP}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/verify_shader_tools.cmake"
  DEPENDS "${THPS_GLSLANG}" "${THPS_SPIRV_VAL}"
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/verify_shader_tools.cmake"
  COMMENT "Verifying pinned offline shader tools"
  VERBATIM)
foreach(shader IN ITEMS missing_material.frag cube_fixture.vert cube_fixture.frag ground.vert ground_normal_blend.frag ground_lit.frag ground_parallax.frag ground_parallax_layer.frag ground_reflection.frag ground_reflection_masked.frag ground_reflection_dual_normal.frag ground_reflection_dual_layer.frag ground_layered.frag ground_dual_normal.frag ground_dual_normal_shadow.frag ground_dual_layer.frag ground_dual_layer_shadow.frag bringup.vert bringup.frag scene_color.vert scene_color_homogeneous.vert scene_color.frag scene_depth.vert scene_depth.frag scene_depth_alpha.vert scene_depth_alpha.frag scene_depth_alpha_7aa3_93aa.frag scene_depth_alpha_a182_swapped.frag scene_textured.vert scene_textured.frag scene_world_textured.frag scene_fog.vert scene_fog_native.frag scene_material.vert postfx_dof_composite.frag scene_material_a302.vert scene_material_a564.vert scene_material_7201.vert scene_material_ee86.frag scene_material_71c.vert scene_material_five_uv.vert scene_material_acf.vert scene_material_f660.vert scene_material_633e.frag scene_material_8066.vert scene_material_117e.vert scene_material_f287.frag scene_material_289a.frag scene_material_227e.frag scene_material_ef0.vert scene_material_d58b.frag scene_material_73fc.vert scene_material_4a2.vert scene_material_7490.vert scene_material_da4e.frag scene_material_f114.vert scene_material_c81b.frag scene_material_eeb6.vert scene_material_d2c1.frag scene_material_2064.vert scene_material_140a.frag scene_material_4485.frag scene_material_408c.vert scene_material_1f67.vert scene_material_461c.frag scene_material_a670.vert scene_material_d730.frag scene_material_d672.frag scene_material_40f9.frag scene_material_cfdb.frag scene_material_3e31.frag scene_material_fd65.frag scene_material_97e6.frag scene_material_fc5e.frag scene_material_1204.frag scene_material_2291.frag scene_material_8ad3.frag scene_material_e7c9.frag scene_material_efb9.frag scene_material_f06d.frag scene_material_8169.frag scene_material_3dc0.frag scene_material_5779.frag scene_material_7cb7.frag scene_material_4b75.frag scene_material_1368.frag scene_material_3bb4.frag scene_material_4a13.frag scene_material_525b.frag scene_material_5431.frag scene_material_c2eb.frag scene_material_c831.frag scene_material_2670.frag scene_material_a000.frag scene_material_109c.frag scene_material_2668.frag scene_material_41c6.frag scene_material_55f9.frag scene_material_8abb.frag scene_material_98c7.frag scene_material_a51e.frag scene_material_d8c5.frag scene_material_09d3.frag scene_material_4362.frag scene_material_9864.frag scene_material_a523.frag scene_material_61d8.frag scene_material_6998.frag scene_material_0544.frag scene_material_f42b.frag scene_material_d3f2.frag scene_material_018d.frag scene_material_10a9.frag scene_material_d3fd.frag scene_material_53b2.frag scene_material_fb7d.frag scene_material_d6c4.frag scene_material_9bf0.frag scene_material_94d0.frag scene_material_e937.frag scene_material_caa4.frag scene_material_9f78.frag scene_material_65d8.vert scene_material_0af2.frag scene_material_1b0c.vert scene_material_bad1.frag scene_material_5ef7.vert scene_material_3a94.frag scene_material_b994.frag scene_material_f32f.vert scene_material_f969.frag scene_material_c966.frag scene_material_4356.vert scene_material_226a.frag scene_material_5c0f.frag scene_material_deda.frag scene_material_9d20.vert scene_material_a596.frag scene_material_bbd9.vert scene_material_1a2b.frag scene_material_24a7.vert scene_material_cf63.vert scene_material_1e23.frag scene_material_5271.vert scene_material_63a4.frag scene_material_2743.frag scene_material_318b.frag scene_material_7b90.frag scene_material_4f43.frag scene_material_c3c0.frag scene_material_efa6.frag scene_material_3be1.frag scene_material_883d.frag scene_material_54b8.frag scene_material_ec22_shadow.frag scene_material_0c9_gameplay.vert scene_material_0c9_layered.vert scene_material_0c9_seven_uv.vert scene_material_1a80.vert scene_material_7aa_simple.vert scene_material_bab3.vert scene_material_1cbf.vert scene_material_163f.vert scene_material_0c9_late.vert scene_material_12bc.vert scene_material.frag scene_material_103e.frag scene_material_19f.frag scene_material_6f1d.frag scene_material_aa31.frag scene_material_3778.frag scene_material_3f8d.frag scene_material_9b67.frag scene_material_1b6e.frag scene_material_9e39.frag scene_material_640e.frag scene_material_96b1.vert scene_material_ddb0.frag scene_material_5fd2.frag scene_material_526c.frag scene_material_f810.vert scene_material_6f69.frag scene_material_2556.frag scene_material_5826.frag scene_material_47a1.frag scene_material_3cb3.frag scene_material_8933.frag scene_material_d5c9.frag scene_material_ea9b.frag scene_material_7410.frag scene_material_04e2.frag scene_material_737360.frag scene_material_b866.frag scene_material_2f3a906149e98635.frag scene_material_83ed.frag scene_material_adee.frag scene_material_a230.frag scene_material_b6ce.frag scene_material_b6cc.frag scene_material_1e9f.frag scene_material_b3fc.frag scene_material_d4f6.frag scene_material_dd13.frag scene_material_c7d3.frag scene_material_db8b.frag scene_material_fbb6.frag scene_material_61c1.frag scene_material_31d5.frag scene_material_326f.frag scene_material_diffuse.frag scene_environment.vert scene_environment.frag scene_dominant.frag scene_atmosphere.vert scene_atmosphere.frag postfx_downsample.vert postfx_downsample.frag postfx_blur_h.frag postfx_blur_v.frag postfx_exposure.frag postfx_brightpass.frag postfx_modulate.frag postfx_cutoff.frag postfx_color_transform.frag postfx_depth_blend.frag postfx_copy.frag title_blur_kernel.frag presentation_gamma.frag scene_vertex_image_probe.frag retail_vertex_1ec5.vert retail_vertex_73c8.vert retail_vertex_de74.vert retail_vertex_8fe9.vert retail_vertex_7490.vert retail_vertex_9960.vert retail_vertex_b3f8.vert retail_vertex_bda9.vert retail_vertex_bc8f.vert scene_material_7868.vert scene_material_c68c.frag scene_material_19e4.frag scene_material_f82e.frag scene_material_983a.frag scene_material_9452.frag scene_material_04fa.frag retail_vertex_60c8.vert retail_vertex_7e9c.vert retail_vertex_96b1.vert retail_vertex_9d20.vert retail_vertex_bd46.vert scene_material_a182.frag)
  set(shader_dependencies "src/native_renderer/shaders/${shader}")
  if(shader MATCHES "^scene_material_(c3c0|efa6|3be1|883d|54b8)[.]frag$")
    list(APPEND shader_dependencies "src/native_renderer/shaders/scene_reflection_material.glsl")
  endif()
  if(shader MATCHES "^ground_.*[.]frag$")
    list(APPEND shader_dependencies "src/native_renderer/shaders/ground_common.glsl")
  endif()
  if(shader MATCHES "^scene_material_(b6ce|b6cc|1e9f|b3fc|d4f6|dd13|103e|9b67|da4e|c81b|d2c1|140a|4485|1a2b|9e39|2743|7b90|4f43|d730|9f78|0af2|bad1|3a94|40f9|cfdb|3e31|fd65|97e6|fc5e|1204|2291|8ad3|e7c9|efb9|f06d|8169|3dc0|5779|7cb7|4b75|1368|3bb4|4a13|525b|5431|c2eb|c831|2670|a000|109c|2668|41c6|55f9|8abb|98c7|a51e|d8c5|09d3|4362|9864|a523|61d8|6998|0544|f42b|d3f2|018d|10a9|d3fd|53b2|fb7d|d6c4|9bf0|94d0|e937|caa4)[.]frag$")
    list(APPEND shader_dependencies "src/native_renderer/shaders/scene_diffuse_lighting.glsl")
  endif()
  if(shader MATCHES "^scene_material_(9e39|640e|461c)[.]frag$")
    list(APPEND shader_dependencies "src/native_renderer/shaders/scene_layered_material.glsl")
  endif()
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv"
    COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/shaders/${shader}"
      -o "${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv"
    COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_SPIRV_VAL}" "${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv"
    DEPENDS ${shader_dependencies} "${THPS_SHADER_TOOL_STAMP}" VERBATIM)
endforeach()
# The missing-material checker in the surface's own parameterisation (missing_material_uv.frag): one artifact per vec2 interface location, because a
# SPIR-V location is a compile-time constant. The presenter picks the variant that matches the vertex program's own smooth vec2 output, so the checker
# follows the face instead of the window (owner, 2026-10-21).
set(thps_missing_material_uv_spv)
# missing_material_uv is the vec2 form and missing_material_uv4 the vec4 form (the material and ground vertex programs declare vec4 interpolants).
foreach(missing_material_uv_form IN ITEMS uv uv4)
  foreach(missing_material_uv_location RANGE 0 7)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/missing_material_${missing_material_uv_form}_${missing_material_uv_location}.frag.spv"
      COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_GLSLANG}" -V "-DMM_LOCATION=${missing_material_uv_location}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/shaders/missing_material_${missing_material_uv_form}.frag"
        -o "${CMAKE_CURRENT_BINARY_DIR}/missing_material_${missing_material_uv_form}_${missing_material_uv_location}.frag.spv"
      COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_SPIRV_VAL}" "${CMAKE_CURRENT_BINARY_DIR}/missing_material_${missing_material_uv_form}_${missing_material_uv_location}.frag.spv"
      DEPENDS "src/native_renderer/shaders/missing_material_${missing_material_uv_form}.frag" "${THPS_SHADER_TOOL_STAMP}" VERBATIM)
    list(APPEND thps_missing_material_uv_spv "${CMAKE_CURRENT_BINARY_DIR}/missing_material_${missing_material_uv_form}_${missing_material_uv_location}.frag.spv")
  endforeach()
endforeach()
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/scene_material_unsigned.frag.spv"
  COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_GLSLANG}" -V -DTHPS_FETCH0_UNSIGNED
    "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/shaders/scene_material.frag"
    -o "${CMAKE_CURRENT_BINARY_DIR}/scene_material_unsigned.frag.spv"
  COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_SPIRV_VAL}" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_unsigned.frag.spv"
  DEPENDS "src/native_renderer/shaders/scene_material.frag" "${THPS_SHADER_TOOL_STAMP}" VERBATIM)
# scene_material_7868.vert and scene_material_c68c.frag used to be built by a second foreach here; they are in the main list above now, and two custom
# commands for one output stop CMake from generating at all ("already has a custom rule") the next time anything forces a reconfigure. Removed 2026-10-21.
add_custom_target(thps_p8_native_bringup_shaders
  # The missing-material checker: the pixel stage a scene draw gets when its pair has no recipe (see native_scene_draw.cpp), plus its surface-space
  # variants, one per vec2 interface location.
  DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/missing_material.frag.spv" ${thps_missing_material_uv_spv} "${CMAKE_CURRENT_BINARY_DIR}/cube_fixture.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/cube_fixture.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_normal_blend.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_lit.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_parallax.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_parallax_layer.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_reflection.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/ground_reflection_masked.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_reflection_dual_normal.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_reflection_dual_layer.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/ground_layered.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_dual_normal.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_dual_normal_shadow.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_dual_layer.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/ground_dual_layer_shadow.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/bringup.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/bringup.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_color.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_color_homogeneous.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_color.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_depth.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_depth.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_depth_alpha.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_depth_alpha.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_depth_alpha_7aa3_93aa.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_depth_alpha_a182_swapped.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_textured.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_textured.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_world_textured.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_fog.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_fog_native.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a302.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a564.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7201.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_ee86.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_71c.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_five_uv.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_acf.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_103e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f660.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_633e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_19f.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_8066.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_6f1d.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_117e.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f287.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_289a.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_227e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_ef0.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_aa31.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d58b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_73fc.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3778.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3f8d.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4a2.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9b67.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1b6e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7490.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_da4e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f114.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c81b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_eeb6.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d2c1.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2064.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_140a.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4485.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_bbd9.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1a2b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7868.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c68c.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c3c0.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3be1.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_883d.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_54b8.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_b994.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5ef7.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3a94.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a670.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d730.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d672.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_40f9.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_cfdb.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3e31.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_fd65.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_97e6.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_fc5e.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1204.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2291.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_8ad3.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_e7c9.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_efb9.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f06d.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_8169.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3dc0.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5779.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7cb7.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4b75.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9f78.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_65d8.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0af2.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1b0c.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_bad1.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4356.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_226a.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5c0f.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_deda.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9d20.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a596.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f32f.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f969.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c966.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_24a7.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_cf63.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1e23.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5271.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_63a4.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2743.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_318b.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7b90.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4f43.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_efa6.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_ec22_shadow.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_408c.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9e39.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1f67.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_461c.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_640e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_96b1.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_ddb0.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3cb3.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5fd2.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_526c.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f810.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_6f69.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2556.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5826.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_47a1.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_8933.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d5c9.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_ea9b.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7410.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_04e2.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0c9_gameplay.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0c9_layered.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0c9_seven_uv.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_unsigned.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_737360.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_b866.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2f3a906149e98635.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_83ed.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_adee.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1a80.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_b6ce.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_b6cc.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1e9f.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_material_b3fc.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d4f6.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_dd13.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7aa_simple.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c7d3.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_db8b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_bab3.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a230.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1cbf.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_fbb6.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_163f.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_61c1.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0c9_late.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_31d5.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_12bc.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_326f.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_diffuse.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_environment.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_environment.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_dominant.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_atmosphere.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_atmosphere.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_blur_h.frag.spv" "${CMAKE_CURRENT_BINARY_DIR}/postfx_blur_v.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_exposure.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_brightpass.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_modulate.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_cutoff.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_color_transform.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_dof_composite.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_depth_blend.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/postfx_copy.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/title_blur_kernel.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/presentation_gamma.frag.spv"
    # Registered in title_scene_shaders.def; keep this list in sync so the
    # native-only tree (and any consumer of thps_p8_native_bringup_shaders)
    # cannot silently omit an artifact the runtime registry requires.
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_018d.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_0544.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_09d3.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_109c.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_10a9.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_1368.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2668.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_2670.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_3bb4.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_41c6.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4362.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_4a13.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_525b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_53b2.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_vertex_image_probe.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_1ec5.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_73c8.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_de74.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_8fe9.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_7490.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_9960.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_b3f8.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_bda9.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_bc8f.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_7868.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c68c.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_60c8.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_7e9c.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_96b1.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_9d20.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/retail_vertex_bd46.vert.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a182.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_19e4.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f82e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_983a.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9452.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_04fa.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_5431.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_55f9.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_61d8.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_6998.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_8abb.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_94d0.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9864.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_98c7.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_9bf0.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a000.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a51e.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_a523.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c2eb.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_c831.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_caa4.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d3f2.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d3fd.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d6c4.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_d8c5.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_e937.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_f42b.frag.spv"
    "${CMAKE_CURRENT_BINARY_DIR}/scene_material_fb7d.frag.spv")
add_dependencies(thps_p8_native_replay thps_p8_native_bringup_shaders)
enable_testing()
add_executable(thps_p8_native_draw_packet_test tests/native_draw_packet_test.cpp)
target_link_libraries(thps_p8_native_draw_packet_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_draw_packet COMMAND thps_p8_native_draw_packet_test)
add_executable(thps_p8_native_packet_admission_test tests/native_packet_admission_test.cpp)
target_link_libraries(thps_p8_native_packet_admission_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_packet_admission COMMAND thps_p8_native_packet_admission_test)
add_executable(thps_p8_native_execution_ledger_test tests/native_execution_ledger_test.cpp)
target_link_libraries(thps_p8_native_execution_ledger_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_execution_ledger COMMAND thps_p8_native_execution_ledger_test)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_dd_abi.h"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/native_ui_shader_cook.py"
    --abi-only --output "${CMAKE_CURRENT_BINARY_DIR}/generated"
  DEPENDS ../tools/native_ui_shader_cook.py src/native_renderer/shaders/ui_dd_abi.json VERBATIM)
target_sources(thps_p8_native_renderer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_dd_abi.h")
target_include_directories(thps_p8_native_renderer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Internal authored MSAA utilities are offline compiled and embedded; no runtime
# compiler or owner shader source is needed for attachment transfer.
set(attachment_spirv)
foreach(shader IN ITEMS attachment_init.vert attachment_init.frag attachment_read.comp attachment_depth_resolve.frag display_gamma.frag)
  set(output "${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv")
  add_custom_command(OUTPUT "${output}"
    COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/shaders/${shader}" -o "${output}"
    COMMAND ${THPS_SHADER_TOOL_ENV} "${THPS_SPIRV_VAL}" "${output}"
    DEPENDS "src/native_renderer/shaders/${shader}" "${THPS_SHADER_TOOL_STAMP}" VERBATIM)
  list(APPEND attachment_spirv "${output}")
endforeach()
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/attachment_shaders.h"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/embed_native_shaders.py"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/attachment_shaders.h" ${attachment_spirv}
  DEPENDS ${attachment_spirv} ../tools/embed_native_shaders.py VERBATIM)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/msaa_attachments.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/attachment_shaders.h")
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/capture_loader.cpp)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/postfx_capture_adapter.cpp)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/scene_color_capture_adapter.cpp src/native_renderer/ground_material_capture.cpp src/native_renderer/scene_shadow_layered_capture.cpp)
add_executable(thps_p8_native_capture_loader_test tests/native_capture_loader_test.cpp)
target_link_libraries(thps_p8_native_capture_loader_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_capture_loader COMMAND thps_p8_native_capture_loader_test)
add_executable(thps_p8_native_texture_key_memo_test tests/native_texture_key_memo_test.cpp)
target_include_directories(thps_p8_native_texture_key_memo_test PRIVATE src)
target_compile_features(thps_p8_native_texture_key_memo_test PRIVATE cxx_std_23)
add_test(NAME native_texture_key_memo COMMAND thps_p8_native_texture_key_memo_test)
add_executable(thps_p8_engine_mesh_carry_test tests/engine_mesh_carry_test.cpp)
target_include_directories(thps_p8_engine_mesh_carry_test PRIVATE src)
target_compile_features(thps_p8_engine_mesh_carry_test PRIVATE cxx_std_23)
add_test(NAME engine_mesh_carry COMMAND thps_p8_engine_mesh_carry_test)
add_executable(thps_p8_native_texture_key_transport_test tests/native_texture_key_transport_test.cpp)
target_link_libraries(thps_p8_native_texture_key_transport_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_texture_key_transport COMMAND thps_p8_native_texture_key_transport_test)
add_executable(thps_p8_native_packet_fd_transport_test tests/native_packet_fd_transport_test.cpp)
target_link_libraries(thps_p8_native_packet_fd_transport_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_packet_fd_transport COMMAND thps_p8_native_packet_fd_transport_test)
add_executable(thps_p8_native_title_clear_inputs_test tests/native_title_clear_inputs_test.cpp)
target_link_libraries(thps_p8_native_title_clear_inputs_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_clear_inputs COMMAND thps_p8_native_title_clear_inputs_test)

add_executable(thps_p8_native_title_postfx_inputs_test tests/native_title_postfx_inputs_test.cpp)
target_link_libraries(thps_p8_native_title_postfx_inputs_test PRIVATE thps_p8_native_renderer)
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
add_executable(thps_p8_native_title_output_identity_test tests/native_title_output_identity_test.cpp)
target_include_directories(thps_p8_native_title_output_identity_test PRIVATE src)
add_test(NAME native_title_output_identity COMMAND thps_p8_native_title_output_identity_test)
add_executable(thps_p8_native_title_cpu_frame_test tests/native_title_cpu_frame_test.cpp)
target_link_libraries(thps_p8_native_title_cpu_frame_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_cpu_frame COMMAND thps_p8_native_title_cpu_frame_test)
add_executable(thps_p8_native_postfx_capture_adapter_test tests/native_postfx_capture_adapter_test.cpp)
target_link_libraries(thps_p8_native_postfx_capture_adapter_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_postfx_capture_adapter COMMAND thps_p8_native_postfx_capture_adapter_test)
add_executable(thps_p8_native_postfx_downsample_test tests/native_postfx_downsample_test.cpp)
target_link_libraries(thps_p8_native_postfx_downsample_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_postfx_downsample_test thps_p8_native_bringup_shaders)
add_test(NAME native_postfx_downsample COMMAND thps_p8_native_postfx_downsample_test
    ${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.vert.spv ${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.frag.spv)
set_tests_properties(native_postfx_downsample PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_brightpass_test tests/native_brightpass_test.cpp)
target_link_libraries(thps_p8_native_brightpass_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_brightpass_test thps_p8_native_bringup_shaders)
add_test(NAME native_brightpass_preflight COMMAND thps_p8_native_brightpass_test
    --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_brightpass COMMAND thps_p8_native_brightpass_test
    "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_brightpass PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_color_transform_test tests/native_color_transform_test.cpp)
target_link_libraries(thps_p8_native_color_transform_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_color_transform_test thps_p8_native_bringup_shaders)
add_test(NAME native_color_transform_preflight COMMAND thps_p8_native_color_transform_test
    --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_color_transform COMMAND thps_p8_native_color_transform_test
    "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_color_transform PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_dof_composite_test tests/native_dof_composite_test.cpp)
target_link_libraries(thps_p8_native_dof_composite_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_dof_composite_test thps_p8_native_bringup_shaders)
add_test(NAME native_dof_composite_preflight COMMAND thps_p8_native_dof_composite_test
    --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_dof_composite COMMAND thps_p8_native_dof_composite_test
    "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_dof_composite PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_cutoff_test tests/native_cutoff_test.cpp)
target_link_libraries(thps_p8_native_cutoff_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_cutoff_test thps_p8_native_bringup_shaders)
add_test(NAME native_cutoff_preflight COMMAND thps_p8_native_cutoff_test
    --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_cutoff COMMAND thps_p8_native_cutoff_test
    "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_cutoff PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_exposure_history_test tests/native_exposure_history_test.cpp)
target_link_libraries(thps_p8_native_exposure_history_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_exposure_history_test thps_p8_native_bringup_shaders)
add_test(NAME native_exposure_history COMMAND thps_p8_native_exposure_history_test
    ${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.vert.spv ${CMAKE_CURRENT_BINARY_DIR}/postfx_exposure.frag.spv)
set_tests_properties(native_exposure_history PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_scene_color_capture_adapter_test tests/native_scene_color_capture_adapter_test.cpp)
target_link_libraries(thps_p8_native_scene_color_capture_adapter_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_scene_color_capture_adapter COMMAND thps_p8_native_scene_color_capture_adapter_test
  "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(thps_p8_native_atmosphere_phase_test tests/native_atmosphere_phase_test.cpp)
target_link_libraries(thps_p8_native_atmosphere_phase_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_atmosphere_phase COMMAND thps_p8_native_atmosphere_phase_test)
add_executable(thps_p8_native_d29f_constants_test tests/native_d29f_constants_test.cpp)
target_link_libraries(thps_p8_native_d29f_constants_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_d29f_constants COMMAND thps_p8_native_d29f_constants_test)
add_executable(thps_p8_native_depth_clip_test tests/native_depth_clip_test.cpp)
target_link_libraries(thps_p8_native_depth_clip_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_depth_clip_test thps_p8_native_bringup_shaders)
add_test(NAME native_depth_clip COMMAND thps_p8_native_depth_clip_test
  "${CMAKE_CURRENT_BINARY_DIR}/bringup.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/bringup.frag.spv")
set_tests_properties(native_depth_clip PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_ndc_clip_test tests/native_ndc_clip_test.cpp)
target_link_libraries(thps_p8_native_ndc_clip_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_ndc_clip_test thps_p8_native_bringup_shaders)
add_test(NAME native_ndc_clip COMMAND thps_p8_native_ndc_clip_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_ndc_clip PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_attachment_lineage_test tests/native_attachment_lineage_test.cpp)
target_link_libraries(thps_p8_native_attachment_lineage_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_attachment_lineage_test thps_p8_native_bringup_shaders)
add_test(NAME native_attachment_lineage COMMAND thps_p8_native_attachment_lineage_test
  "${CMAKE_CURRENT_BINARY_DIR}/bringup.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/bringup.frag.spv"
  "${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/postfx_copy.frag.spv")
set_tests_properties(native_attachment_lineage PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_fog_depth_test tests/native_fog_depth_test.cpp)
target_link_libraries(thps_p8_native_fog_depth_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_fog_depth_test thps_p8_native_bringup_shaders)
add_test(NAME native_fog_depth COMMAND thps_p8_native_fog_depth_test
  "${CMAKE_CURRENT_BINARY_DIR}/bringup.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/bringup.frag.spv"
  "${CMAKE_CURRENT_BINARY_DIR}/scene_fog.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_fog_native.frag.spv")
set_tests_properties(native_fog_depth PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")
add_executable(thps_p8_native_fog_shader_contract_test tests/native_fog_shader_contract_test.cpp)
add_dependencies(thps_p8_native_fog_shader_contract_test thps_p8_native_bringup_shaders)
add_test(NAME native_fog_shader_contract COMMAND thps_p8_native_fog_shader_contract_test
  "${CMAKE_CURRENT_BINARY_DIR}/scene_fog.vert.spv" "${CMAKE_CURRENT_BINARY_DIR}/scene_fog_native.frag.spv")
add_executable(thps_p8_native_scene_alpha_blend_test tests/native_scene_alpha_blend_test.cpp)
target_link_libraries(thps_p8_native_scene_alpha_blend_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_scene_alpha_blend_test thps_p8_native_bringup_shaders)
add_test(NAME native_scene_alpha_blend COMMAND thps_p8_native_scene_alpha_blend_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_scene_alpha_blend PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_world_texture_sampling_test tests/native_world_texture_sampling_test.cpp)
target_link_libraries(thps_p8_native_world_texture_sampling_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_world_texture_sampling_test thps_p8_native_bringup_shaders)
add_test(NAME native_world_texture_sampling COMMAND thps_p8_native_world_texture_sampling_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_world_texture_sampling PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_pipeline_cache_test tests/native_pipeline_cache_test.cpp)
target_link_libraries(thps_p8_native_pipeline_cache_test PRIVATE thps_p8_native_renderer)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(thps_p8_native_pipeline_cache_test PRIVATE -static-libstdc++ -static-libgcc)
endif()
add_dependencies(thps_p8_native_pipeline_cache_test thps_p8_native_bringup_shaders)
add_test(NAME native_pipeline_cache COMMAND thps_p8_native_pipeline_cache_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_pipeline_cache PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)
add_executable(thps_p8_native_pipeline_cache_key_test tests/native_pipeline_cache_key_test.cpp)
target_include_directories(thps_p8_native_pipeline_cache_key_test PRIVATE src "${THPS_PLUME_SOURCE_DIR}")
target_compile_features(thps_p8_native_pipeline_cache_key_test PRIVATE cxx_std_23)
add_test(NAME native_pipeline_cache_key COMMAND thps_p8_native_pipeline_cache_key_test)
add_executable(thps_p8_native_live_scene_order_test tests/native_live_scene_order_test.cpp)
target_link_libraries(thps_p8_native_live_scene_order_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_live_scene_order COMMAND thps_p8_native_live_scene_order_test)
add_executable(thps_p8_native_suppression_frame_test tests/native_suppression_frame_test.cpp)
target_include_directories(thps_p8_native_suppression_frame_test PRIVATE src)
add_test(NAME native_suppression_frame COMMAND thps_p8_native_suppression_frame_test)
add_executable(thps_p8_native_title_frame_archive_test tests/native_title_frame_archive_test.cpp)
target_link_libraries(thps_p8_native_title_frame_archive_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_frame_archive COMMAND thps_p8_native_title_frame_archive_test)
add_executable(thps_p8_native_title_draw_shader_verification_test tests/native_title_draw_shader_verification_test.cpp)
target_include_directories(thps_p8_native_title_draw_shader_verification_test PRIVATE src)
add_test(NAME native_title_draw_shader_verification COMMAND thps_p8_native_title_draw_shader_verification_test)
add_executable(thps_p8_native_coordinator_failure_test tests/native_coordinator_failure_test.cpp)
target_link_libraries(thps_p8_native_coordinator_failure_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_coordinator_failure COMMAND thps_p8_native_coordinator_failure_test)

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_ui_geometry.cpp)
add_executable(thps_p8_native_title_ui_geometry_test tests/native_title_ui_geometry_test.cpp)
target_link_libraries(thps_p8_native_title_ui_geometry_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_ui_geometry COMMAND thps_p8_native_title_ui_geometry_test)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_shader_constants.cpp)
add_executable(thps_p8_native_title_shader_constants_test tests/native_title_shader_constants_test.cpp)
target_link_libraries(thps_p8_native_title_shader_constants_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_shader_constants COMMAND thps_p8_native_title_shader_constants_test)

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_constants_capture.cpp)
add_executable(thps_p8_native_title_constants_capture_test tests/native_title_constants_capture_test.cpp)
target_link_libraries(thps_p8_native_title_constants_capture_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_constants_capture COMMAND thps_p8_native_title_constants_capture_test)

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_texture.cpp)
add_executable(thps_p8_native_title_texture_test tests/native_title_texture_test.cpp)
target_link_libraries(thps_p8_native_title_texture_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_texture COMMAND thps_p8_native_title_texture_test)
add_executable(thps_p8_native_title_dirty_constants_test tests/native_title_dirty_constants_test.cpp)
target_link_libraries(thps_p8_native_title_dirty_constants_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_dirty_constants COMMAND thps_p8_native_title_dirty_constants_test)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_dual_abi.h"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/native_ui_shader_cook.py"
    --family dual --abi-only --output "${CMAKE_CURRENT_BINARY_DIR}/generated"
  DEPENDS ../tools/native_ui_shader_cook.py src/native_renderer/shaders/ui_dual_abi.json VERBATIM)
target_sources(thps_p8_native_renderer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_dual_abi.h")

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_raster_state.cpp)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_ui_state.cpp)
add_executable(thps_p8_native_title_ui_state_test tests/native_title_ui_state_test.cpp)
target_link_libraries(thps_p8_native_title_ui_state_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_ui_state COMMAND thps_p8_native_title_ui_state_test)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_gamma.cpp)
add_executable(thps_p8_native_title_gamma_test tests/native_title_gamma_test.cpp)
target_link_libraries(thps_p8_native_title_gamma_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_gamma COMMAND thps_p8_native_title_gamma_test)
add_executable(thps_p8_native_title_raster_state_test tests/native_title_raster_state_test.cpp)
target_link_libraries(thps_p8_native_title_raster_state_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_raster_state COMMAND thps_p8_native_title_raster_state_test)

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_ui_shaders.cpp
  src/native_renderer/title_shader_source.cpp)
add_executable(thps_p8_native_title_ui_shaders_test tests/native_title_ui_shaders_test.cpp)
target_link_libraries(thps_p8_native_title_ui_shaders_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_ui_shaders COMMAND thps_p8_native_title_ui_shaders_test)
add_executable(thps_p8_native_title_shader_source_test tests/native_title_shader_source_test.cpp)
target_link_libraries(thps_p8_native_title_shader_source_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_shader_source COMMAND thps_p8_native_title_shader_source_test)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_clear_inputs.cpp src/native_renderer/title_postfx_inputs.cpp src/native_renderer/title_postfx_packet.cpp src/native_renderer/title_indexed_constants.cpp
  src/native_renderer/title_scene_inputs.cpp src/native_renderer/title_scene_archive.cpp src/native_renderer/title_scene_archive_verify.cpp src/native_renderer/title_scene_raster.cpp src/native_renderer/title_viewport.cpp
  src/native_renderer/title_scene_shaders.cpp src/native_renderer/title_shader_resources.cpp src/native_renderer/scene_clip_defaults.cpp)
add_executable(thps_p8_native_title_scene_inputs_test tests/native_title_scene_inputs_test.cpp)
target_link_libraries(thps_p8_native_title_scene_inputs_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_inputs COMMAND thps_p8_native_title_scene_inputs_test)
add_executable(thps_p8_native_title_shader_resources_test tests/native_title_shader_resources_test.cpp)
target_link_libraries(thps_p8_native_title_shader_resources_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_shader_resources COMMAND thps_p8_native_title_shader_resources_test)
add_executable(thps_p8_native_title_indexed_constants_test tests/native_title_indexed_constants_test.cpp)
target_link_libraries(thps_p8_native_title_indexed_constants_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_indexed_constants COMMAND thps_p8_native_title_indexed_constants_test)

add_executable(thps_p8_native_title_draw_scope_test tests/native_title_draw_scope_test.cpp)
target_link_libraries(thps_p8_native_title_draw_scope_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_draw_scope COMMAND thps_p8_native_title_draw_scope_test)

target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/pass_queue.cpp)
add_executable(thps_p8_native_pass_queue_test tests/native_pass_queue_test.cpp)
target_link_libraries(thps_p8_native_pass_queue_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_pass_queue COMMAND thps_p8_native_pass_queue_test)
set_tests_properties(native_pass_queue PROPERTIES TIMEOUT 15)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_packet_io.cpp)
add_executable(thps_p8_native_title_packet_io_test tests/native_title_packet_io_test.cpp)
target_link_libraries(thps_p8_native_title_packet_io_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_packet_io COMMAND thps_p8_native_title_packet_io_test)
target_sources(thps_p8_native_renderer PRIVATE src/native_renderer/title_indexed_geometry.cpp src/native_renderer/title_scene_indices.cpp src/native_renderer/title_scene_positions.cpp src/native_renderer/title_scene_attributes.cpp src/native_renderer/title_scene_vertex_feed.cpp src/native_renderer/scene_vertex_image_capture.cpp src/native_renderer/scene_translated_capture.cpp src/native_renderer/title_scene_packet.cpp)
add_executable(thps_p8_native_title_indexed_geometry_test tests/native_title_indexed_geometry_test.cpp)
target_link_libraries(thps_p8_native_title_indexed_geometry_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_indexed_geometry COMMAND thps_p8_native_title_indexed_geometry_test)
add_executable(thps_p8_native_title_scene_indices_test tests/native_title_scene_indices_test.cpp)
target_link_libraries(thps_p8_native_title_scene_indices_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_indices COMMAND thps_p8_native_title_scene_indices_test)
add_executable(thps_p8_native_title_scene_positions_test tests/native_title_scene_positions_test.cpp)
target_link_libraries(thps_p8_native_title_scene_positions_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_positions COMMAND thps_p8_native_title_scene_positions_test)

add_executable(thps_p8_native_shadow_layered_test tests/native_shadow_layered_test.cpp)
target_link_libraries(thps_p8_native_shadow_layered_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_shadow_layered COMMAND thps_p8_native_shadow_layered_test)

add_executable(thps_p8_native_ground_material_test tests/native_ground_material_test.cpp)
target_link_libraries(thps_p8_native_ground_material_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_ground_material COMMAND thps_p8_native_ground_material_test)
add_executable(thps_p8_native_ground_sampling_test tests/native_ground_sampling_test.cpp)
target_link_libraries(thps_p8_native_ground_sampling_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_ground_sampling_test thps_p8_native_bringup_shaders)
add_test(NAME native_ground_sampling_preflight COMMAND thps_p8_native_ground_sampling_test --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_ground_sampling COMMAND thps_p8_native_ground_sampling_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_ground_sampling PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)

add_executable(thps_p8_native_83ed_alpha_test tests/native_83ed_alpha_test.cpp)
target_link_libraries(thps_p8_native_83ed_alpha_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_83ed_alpha_test thps_p8_native_bringup_shaders)
add_test(NAME native_83ed_alpha_preflight COMMAND thps_p8_native_83ed_alpha_test --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_83ed_alpha COMMAND thps_p8_native_83ed_alpha_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_83ed_alpha PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)

add_executable(thps_p8_native_deda_centroid_test tests/native_deda_centroid_test.cpp)
target_link_libraries(thps_p8_native_deda_centroid_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_deda_centroid_test thps_p8_native_bringup_shaders)
add_test(NAME native_deda_centroid_preflight COMMAND thps_p8_native_deda_centroid_test --preflight "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME native_deda_centroid COMMAND thps_p8_native_deda_centroid_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_deda_centroid PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)

add_executable(thps_p8_native_title_scene_raster_test tests/native_title_scene_raster_test.cpp)
target_link_libraries(thps_p8_native_title_scene_raster_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_raster COMMAND thps_p8_native_title_scene_raster_test)

add_executable(thps_p8_native_title_viewport_test tests/native_title_viewport_test.cpp)
target_link_libraries(thps_p8_native_title_viewport_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_viewport COMMAND thps_p8_native_title_viewport_test)

add_executable(thps_p8_native_title_scene_shaders_test tests/native_title_scene_shaders_test.cpp)
target_link_libraries(thps_p8_native_title_scene_shaders_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_shaders COMMAND thps_p8_native_title_scene_shaders_test)

add_executable(thps_p8_native_title_scene_attributes_test tests/native_title_scene_attributes_test.cpp)
target_link_libraries(thps_p8_native_title_scene_attributes_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_attributes COMMAND thps_p8_native_title_scene_attributes_test)

add_executable(thps_p8_native_title_scene_vertex_feed_test tests/native_title_scene_vertex_feed_test.cpp)
target_link_libraries(thps_p8_native_title_scene_vertex_feed_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_vertex_feed COMMAND thps_p8_native_title_scene_vertex_feed_test)

# The bridge that uses this predicate is not compiled here; the predicate is,
# which is the point of it being a header rather than an inline comparison.
add_executable(thps_p8_native_title_scene_token_test tests/native_title_scene_token_test.cpp)
target_link_libraries(thps_p8_native_title_scene_token_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_token COMMAND thps_p8_native_title_scene_token_test)

# Reads the committed fragment sources, so it needs the source directory rather
# than the build directory the GPU tests take.
add_executable(thps_p8_native_scene_constants_binding_test tests/native_scene_constants_binding_test.cpp)
target_link_libraries(thps_p8_native_scene_constants_binding_test PRIVATE thps_p8_native_renderer)

# Pins the wide-material table itself. The constants-binding check reads that
# table through this function, so a table and artifacts that drift together are
# invisible to it; this one records the table's own rows.
add_executable(thps_p8_native_wide_material_table_test tests/native_wide_material_table_test.cpp)
target_link_libraries(thps_p8_native_wide_material_table_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_wide_material_table COMMAND thps_p8_native_wide_material_table_test)
add_test(NAME native_scene_constants_binding COMMAND thps_p8_native_scene_constants_binding_test
  "${CMAKE_CURRENT_SOURCE_DIR}/src/native_renderer/shaders")

# Reads the descriptor interface out of the compiled fragments. The three-fix history
# behind it - pair list, texture count, cube hash - is why it runs over every registry
# row rather than a hand-picked few: a generated fragment whose binding count disagrees
# with its own row's mask is the drift that produced all three.
add_executable(thps_p8_native_shader_descriptors_test tests/native_shader_descriptors_test.cpp)
target_link_libraries(thps_p8_native_shader_descriptors_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_shader_descriptors COMMAND thps_p8_native_shader_descriptors_test
  "${CMAKE_CURRENT_BINARY_DIR}")

add_executable(thps_p8_native_vertex_register_image_test tests/native_vertex_register_image_test.cpp)
target_link_libraries(thps_p8_native_vertex_register_image_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_vertex_register_image COMMAND thps_p8_native_vertex_register_image_test "${CMAKE_CURRENT_BINARY_DIR}")
# The shape check runs unconditionally and the render needs a GPU, so without the
# opt-in this exits 77. Without this property that convention reads as a failure
# rather than a skip.
set_tests_properties(native_vertex_register_image PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu" TIMEOUT 120)

add_executable(thps_p8_native_title_scene_packet_test tests/native_title_scene_packet_test.cpp)
target_link_libraries(thps_p8_native_title_scene_packet_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_packet COMMAND thps_p8_native_title_scene_packet_test)
add_executable(thps_p8_native_title_postfx_packet_test tests/native_title_postfx_packet_test.cpp)
target_link_libraries(thps_p8_native_title_postfx_packet_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_postfx_packet COMMAND thps_p8_native_title_postfx_packet_test)

add_executable(thps_p8_native_title_postfx_graph_test tests/native_title_postfx_graph_test.cpp)
target_link_libraries(thps_p8_native_title_postfx_graph_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_postfx_graph COMMAND thps_p8_native_title_postfx_graph_test)
add_executable(thps_p8_native_postfx_target_load_test tests/native_postfx_target_load_test.cpp)
target_link_libraries(thps_p8_native_postfx_target_load_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_postfx_target_load_test thps_p8_native_bringup_shaders)
add_test(NAME native_postfx_target_load COMMAND thps_p8_native_postfx_target_load_test
    ${CMAKE_CURRENT_BINARY_DIR}/postfx_downsample.vert.spv ${CMAKE_CURRENT_BINARY_DIR}/postfx_modulate.frag.spv)
set_tests_properties(native_postfx_target_load PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu")

add_executable(thps_p8_native_six_uv_material_test tests/native_six_uv_material_test.cpp)
target_link_libraries(thps_p8_native_six_uv_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_six_uv_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_six_uv_material COMMAND thps_p8_native_six_uv_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_six_uv_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_cube_texture_test tests/native_cube_texture_test.cpp)
target_link_libraries(thps_p8_native_cube_texture_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_cube_texture_test thps_p8_native_bringup_shaders)
add_test(NAME native_cube_texture COMMAND thps_p8_native_cube_texture_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_cube_texture PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_depth_alpha_environment_test tests/native_depth_alpha_environment_test.cpp)
target_link_libraries(thps_p8_native_depth_alpha_environment_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_depth_alpha_environment_test thps_p8_native_bringup_shaders)
add_test(NAME native_depth_alpha_environment COMMAND thps_p8_native_depth_alpha_environment_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_depth_alpha_environment PROPERTIES LABELS gpu SKIP_RETURN_CODE 77)
add_executable(thps_p8_native_reflection_material_test tests/native_reflection_material_test.cpp)
target_link_libraries(thps_p8_native_reflection_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_reflection_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_reflection_material COMMAND thps_p8_native_reflection_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_reflection_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)
add_executable(thps_p8_native_refractive_material_test tests/native_refractive_material_test.cpp)
target_link_libraries(thps_p8_native_refractive_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_refractive_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_refractive_material COMMAND thps_p8_native_refractive_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_refractive_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_dual_normal_material_test tests/native_dual_normal_material_test.cpp)
target_link_libraries(thps_p8_native_dual_normal_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_dual_normal_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_dual_normal_material COMMAND thps_p8_native_dual_normal_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_dual_normal_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_normal_shadow_material_test tests/native_normal_shadow_material_test.cpp)
target_link_libraries(thps_p8_native_normal_shadow_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_normal_shadow_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_normal_shadow_material COMMAND thps_p8_native_normal_shadow_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_normal_shadow_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_alternate_layer_material_test tests/native_alternate_layer_material_test.cpp)
target_link_libraries(thps_p8_native_alternate_layer_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_alternate_layer_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_alternate_layer_material COMMAND thps_p8_native_alternate_layer_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_alternate_layer_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_three_layer_material_test tests/native_three_layer_material_test.cpp)
target_link_libraries(thps_p8_native_three_layer_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_three_layer_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_three_layer_material COMMAND thps_p8_native_three_layer_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_three_layer_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_biased_texture_material_test tests/native_biased_texture_material_test.cpp)
target_link_libraries(thps_p8_native_biased_texture_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_biased_texture_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_biased_texture_material COMMAND thps_p8_native_biased_texture_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_biased_texture_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_f660_material_test tests/native_f660_material_test.cpp)
target_link_libraries(thps_p8_native_f660_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_f660_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_f660_material COMMAND thps_p8_native_f660_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_f660_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_opacity_shadow_material_test tests/native_opacity_shadow_material_test.cpp)
target_link_libraries(thps_p8_native_opacity_shadow_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_opacity_shadow_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_opacity_shadow_material COMMAND thps_p8_native_opacity_shadow_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_opacity_shadow_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_blended_normal_material_test tests/native_blended_normal_material_test.cpp)
target_link_libraries(thps_p8_native_blended_normal_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_blended_normal_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_blended_normal_material COMMAND thps_p8_native_blended_normal_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_blended_normal_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_vertex_opacity_shadow_test tests/native_vertex_opacity_shadow_test.cpp)
target_link_libraries(thps_p8_native_vertex_opacity_shadow_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_vertex_opacity_shadow_test thps_p8_native_bringup_shaders)
add_test(NAME native_vertex_opacity_shadow COMMAND thps_p8_native_vertex_opacity_shadow_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_vertex_opacity_shadow PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_blended_shadow_material_test tests/native_blended_shadow_material_test.cpp)
target_link_libraries(thps_p8_native_blended_shadow_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_blended_shadow_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_blended_shadow_material COMMAND thps_p8_native_blended_shadow_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_blended_shadow_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_xenos_half_sampling_test tests/native_xenos_half_sampling_test.cpp)
target_link_libraries(thps_p8_native_xenos_half_sampling_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_xenos_half_sampling_test thps_p8_native_bringup_shaders)
add_test(NAME native_xenos_half_sampling COMMAND thps_p8_native_xenos_half_sampling_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_xenos_half_sampling PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_blended_color_material_test tests/native_blended_color_material_test.cpp)
target_link_libraries(thps_p8_native_blended_color_material_test PRIVATE thps_p8_native_renderer)
add_dependencies(thps_p8_native_blended_color_material_test thps_p8_native_bringup_shaders)
add_test(NAME native_blended_color_material COMMAND thps_p8_native_blended_color_material_test "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(native_blended_color_material PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_executable(thps_p8_native_title_scene_archive_test tests/native_title_scene_archive_test.cpp)
target_link_libraries(thps_p8_native_title_scene_archive_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_archive COMMAND thps_p8_native_title_scene_archive_test)

add_executable(thps_p8_native_title_scene_archive_verify_test tests/native_title_scene_archive_verify_test.cpp)
target_link_libraries(thps_p8_native_title_scene_archive_verify_test PRIVATE thps_p8_native_renderer)
add_test(NAME native_title_scene_archive_verify COMMAND thps_p8_native_title_scene_archive_verify_test)

add_executable(thps_p8_native_capture_transport_cleanup_test tests/native_capture_transport_cleanup_test.cpp)
target_include_directories(thps_p8_native_capture_transport_cleanup_test PRIVATE src)
add_test(NAME native_capture_transport_cleanup COMMAND thps_p8_native_capture_transport_cleanup_test)
