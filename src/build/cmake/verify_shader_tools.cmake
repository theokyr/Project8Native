# Verify the offline shader tools immediately before they are used.
#
# The same check exists at configure time in `native_renderer.cmake`, but a configure-time check only
# proves the hash of whatever `find_program` resolved *on the host that ran cmake*. Ninja may run
# somewhere else entirely, with a different binary at the same path - and that is exactly what this
# build does: the title tree is configured on the host (`/usr/bin/glslangValidator`, glslang 16.4.0,
# the pinned hash) and built inside the container (`/usr/bin/glslangValidator`, glslang 15.1.0). The
# configure-time check passed; the container would then have compiled SPIR-V with the wrong tool and
# nobody would have seen it.
#
# This runs at build time, as a dependency of every shader, so a build that would compile a shader
# with an unqualified tool fails instead of producing a differently-compiled artifact. Shaders that
# are already up to date do not run it at all, so a container build of unchanged shaders still works.
#
# Required variables: THPS_GLSLANG, THPS_SPIRV_VAL, THPS_EXPECT_GLSLANG, THPS_EXPECT_SPIRV_VAL, STAMP.

foreach(pair IN ITEMS "THPS_GLSLANG;THPS_EXPECT_GLSLANG" "THPS_SPIRV_VAL;THPS_EXPECT_SPIRV_VAL")
  list(GET pair 0 path_var)
  list(GET pair 1 hash_var)
  set(tool_path "${${path_var}}")
  set(expected "${${hash_var}}")
  if(NOT EXISTS "${tool_path}")
    message(FATAL_ERROR "shader tool missing at build time: ${tool_path}")
  endif()
  file(SHA256 "${tool_path}" actual)
  if(NOT actual STREQUAL expected)
    message(FATAL_ERROR
      "Unqualified shader tool at build time: ${tool_path}\n"
      "  expected sha256 ${expected}\n"
      "  actual   sha256 ${actual}\n"
      "The offline shader tools are pinned in src/native_renderer/dependencies.json. This build would "
      "compile shaders with a different binary than the pinned one - run the shader step on the host "
      "that has the pinned tools rather than emitting SPIR-V this build would have to justify later.")
  endif()
endforeach()

file(WRITE "${STAMP}" "verified\n")
