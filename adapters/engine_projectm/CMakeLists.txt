# libprojectM comes from the pinned submodule. v4.1.x cannot render into a caller-owned FBO, reads
# the wall clock, and seeds its RNGs from std::random_device, so a backport patch is applied to a
# copy in the build tree (the submodule stays pristine). Built as a shared library for LGPL-2.1.
find_package(Git REQUIRED)

set(_projectm_source "${PROJECT_SOURCE_DIR}/third_party/projectm")
set(_projectm_patch "${PROJECT_SOURCE_DIR}/third_party/patches/projectm-v4.1.8-deterministic-fbo.patch")
set(_projectm_patched "${CMAKE_BINARY_DIR}/_deps/projectm-src")
set(_projectm_stamp "${_projectm_patched}/.spectrae-patch-stamp")
# Reconfigure when the patch changes, so the build tree copy is re-patched.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_projectm_patch}")

execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${_projectm_source}" rev-parse HEAD
  OUTPUT_VARIABLE _projectm_commit
  OUTPUT_STRIP_TRAILING_WHITESPACE
  COMMAND_ERROR_IS_FATAL ANY
)
file(SHA256 "${_projectm_patch}" _projectm_patch_hash)
set(_projectm_stamp_expected "${_projectm_commit} ${_projectm_patch_hash}")
set(_projectm_stamp_actual "")
if(EXISTS "${_projectm_stamp}")
  file(READ "${_projectm_stamp}" _projectm_stamp_actual)
endif()

if(NOT _projectm_stamp_actual STREQUAL _projectm_stamp_expected)
  message(STATUS "Patching libprojectM ${_projectm_commit} into ${_projectm_patched}")
  file(REMOVE_RECURSE "${_projectm_patched}")
  file(COPY "${_projectm_source}/" DESTINATION "${_projectm_patched}" PATTERN ".git" EXCLUDE)
  # The ceiling keeps git apply from treating the enclosing Spectrae checkout as the repository.
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}/_deps"
            "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${_projectm_patch}"
    WORKING_DIRECTORY "${_projectm_patched}"
    COMMAND_ERROR_IS_FATAL ANY
  )
  file(WRITE "${_projectm_stamp}" "${_projectm_stamp_expected}")
endif()

set(BUILD_SHARED_LIBS ON)
set(ENABLE_GLES ON)
set(ENABLE_PLAYLIST OFF)
set(ENABLE_SDL_UI OFF)
set(ENABLE_CXX_INTERFACE OFF)
set(ENABLE_SYSTEM_PROJECTM_EVAL OFF)
set(ENABLE_DEBUG_POSTFIX OFF)
set(ENABLE_INSTALL OFF)
set(BUILD_TESTING OFF)
set(BUILD_DOCS OFF)
# Created before the -O2 below so Spectrae's own adapter code keeps Debug flags as configured.
add_library(spectrae_adapter_engine_projectm STATIC src/projectm_engine.cpp)

# Debug builds still optimize libprojectM: unoptimized, its frames take about 1.5x longer on
# llvmpipe, which pushes ./x react past its time budget. add_compile_options() only reaches targets
# created after it in this directory, i.e. libprojectM, and leaves CMAKE_<LANG>_FLAGS_DEBUG (-g)
# alone. Sanitizer builds keep their flags untouched so reports stay readable.
if(NOT MSVC AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  add_compile_options("$<$<CONFIG:Debug>:-O2>")
endif()
add_subdirectory("${_projectm_patched}" "${CMAKE_BINARY_DIR}/_deps/projectm-build" EXCLUDE_FROM_ALL)

target_include_directories(spectrae_adapter_engine_projectm PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_include_directories(spectrae_adapter_engine_projectm PRIVATE ${SPECTRAE_GLES3_INCLUDE_DIR})
target_link_libraries(spectrae_adapter_engine_projectm
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings libprojectM::projectM ${SPECTRAE_GLESV2_LIBRARY}
)
