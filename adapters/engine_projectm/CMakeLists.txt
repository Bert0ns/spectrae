# libprojectM comes from the pinned submodule. v4.1.x cannot render into a caller-owned FBO, reads
# the wall clock, and seeds its RNGs from std::random_device, so a backport patch is applied to a
# copy in the build tree (the submodule stays pristine). Built as a shared library for LGPL-2.1
# (libprojectM-4.so, projectM-4.dll).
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
  # --ignore-whitespace: with core.autocrlf (the Git for Windows default) the sources are CRLF.
  # The ceiling keeps git apply from treating the enclosing Spectrae checkout as the repository.
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}/_deps"
            "${GIT_EXECUTABLE}" apply --ignore-whitespace --whitespace=nowarn "${_projectm_patch}"
    WORKING_DIRECTORY "${_projectm_patched}"
    COMMAND_ERROR_IS_FATAL ANY
  )
  file(WRITE "${_projectm_stamp}" "${_projectm_stamp_expected}")
endif()

set(BUILD_SHARED_LIBS ON)
if(WIN32)
  # OpenGL 3.3 Core, with GLEW private to the DLL: cmake/FindGLEW.cmake hands libprojectM this target
  # instead of a system package, and projectm_create() runs glewInit() (see the patch).
  set(ENABLE_GLES OFF)
  enable_language(C)
  add_library(spectrae_glew STATIC "${glew_SOURCE_DIR}/src/glew.c")
  target_include_directories(spectrae_glew SYSTEM PUBLIC "${glew_SOURCE_DIR}/include")
  target_compile_definitions(spectrae_glew PUBLIC GLEW_STATIC GLEW_NO_GLU)
  target_link_libraries(spectrae_glew PUBLIC opengl32)
  add_library(GLEW::glew_s ALIAS spectrae_glew)
  list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
else()
  set(ENABLE_GLES ON)
endif()
set(ENABLE_PLAYLIST OFF)
set(ENABLE_SDL_UI OFF)
set(ENABLE_CXX_INTERFACE OFF)
set(ENABLE_SYSTEM_PROJECTM_EVAL OFF)
set(ENABLE_DEBUG_POSTFIX OFF)
set(ENABLE_INSTALL OFF)
set(BUILD_TESTING OFF)
set(BUILD_DOCS OFF)
# Created before the -O2 below so Spectrae's own adapter code keeps Debug flags as configured.
add_library(spectrae_adapter_engine_projectm STATIC
  src/frame_blender.cpp
  src/preset_preparer.cpp
  src/projectm_engine.cpp
)

# Debug builds still optimize libprojectM: unoptimized, its frames take about 1.5x longer on
# llvmpipe, which pushes ./x react past its time budget. add_compile_options() only reaches targets
# created after it in this directory, i.e. libprojectM, and leaves CMAKE_<LANG>_FLAGS_DEBUG (-g)
# alone. Sanitizer builds keep their flags untouched so reports stay readable.
if(NOT MSVC AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  add_compile_options("$<$<CONFIG:Debug>:-O2>")
endif()
# libprojectM takes its version from the top-level project, which here is Spectrae.
file(READ "${_projectm_patched}/CMakeLists.txt" _projectm_cmake)
if(NOT _projectm_cmake MATCHES "project\\(libprojectM[^)]*VERSION (([0-9]+)\\.([0-9]+)\\.([0-9]+))")
  message(FATAL_ERROR "no version in libprojectM's CMakeLists.txt")
endif()
set(CMAKE_PROJECT_VERSION "${CMAKE_MATCH_1}")
set(CMAKE_PROJECT_VERSION_MAJOR "${CMAKE_MATCH_2}")
set(CMAKE_PROJECT_VERSION_MINOR "${CMAKE_MATCH_3}")
set(CMAKE_PROJECT_VERSION_PATCH "${CMAKE_MATCH_4}")
add_subdirectory("${_projectm_patched}" "${CMAKE_BINARY_DIR}/_deps/projectm-build" EXCLUDE_FROM_ALL)

target_include_directories(spectrae_adapter_engine_projectm PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_engine_projectm
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings libprojectM::projectM spectrae_gl_api
)
