# The native presenter, built into the title process.
#
# With no GPU plugin loaded there is nothing else in a player build to own the window, the swapchain
# or the present, and the native renderer's presentation owner (`WindowPresenter`, declared in
# `src/native_renderer/renderer.h`, implemented in `plume_backend.cpp`) lives in the native renderer
# library rather than in the title tree. This file is what puts it there.
#
# It deliberately reuses `native_renderer.cmake` rather than restating the renderer: that file owns the
# source list, the cooked shader and ABI generation, and the Plume pin, and a second copy of any of
# those would drift within a release. The one thing that cannot be shared is the *test and executable*
# targets, whose names are global to the build - so the guest build skips its own copies of the eight
# overlapping renderer tests when `THPS_NATIVE_PRESENTER` is on (see the guard in `CMakeLists.txt`),
# and the renderer's full set is used instead.
#
# `THPS_PLUME_SOURCE_DIR` must name the pinned Plume checkout; `CMakeLists.txt` refuses to configure
# without it, because a mutable checkout is never silently admitted.

if(NOT THPS_PLUME_SOURCE_DIR)
  message(FATAL_ERROR "native_presenter.cmake needs -DTHPS_PLUME_SOURCE_DIR=<pinned Plume checkout>")
endif()

include(${CMAKE_CURRENT_LIST_DIR}/native_renderer.cmake)

# The library the title link uses. Named here so the link line in `CMakeLists.txt` does not have to
# know which file happened to define it.
if(NOT TARGET thps_p8_native_renderer)
  message(FATAL_ERROR "native_presenter.cmake expected native_renderer.cmake to define thps_p8_native_renderer")
endif()
