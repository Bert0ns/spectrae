cmake_minimum_required(VERSION 3.25)

# No version here: it comes from the git tag, see cmake/BuildVersion.cmake.
project(spectrae LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(SPECTRAE_CCACHE ccache)
  if(SPECTRAE_CCACHE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${SPECTRAE_CCACHE}")
    if(NOT CMAKE_C_COMPILER_LAUNCHER)
      set(CMAKE_C_COMPILER_LAUNCHER "${SPECTRAE_CCACHE}")
    endif()
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  if(NOT "${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fuse-ld="
     AND NOT "${CMAKE_SHARED_LINKER_FLAGS}" MATCHES "-fuse-ld=")
    include(CheckLinkerFlag)
    foreach(_spectrae_pair IN ITEMS "mold:mold" "ld.lld:lld")
      string(REPLACE ":" ";" _spectrae_parts "${_spectrae_pair}")
      list(GET _spectrae_parts 0 _spectrae_exe)
      list(GET _spectrae_parts 1 _spectrae_name)
      find_program(_spectrae_linker_${_spectrae_name} NAMES "${_spectrae_exe}")
      if(_spectrae_linker_${_spectrae_name})
        set(_spectrae_ld_flag "-fuse-ld=${_spectrae_name}")
        check_linker_flag(CXX "${_spectrae_ld_flag}" SPECTRAE_HAS_LINKER_${_spectrae_name})
        if(SPECTRAE_HAS_LINKER_${_spectrae_name})
          add_link_options("${_spectrae_ld_flag}")
          break()
        endif()
      endif()
    endforeach()
  endif()
endif()

if(DEFINED CACHE{SPECTRAE_DEPS_CACHE} AND NOT "${SPECTRAE_DEPS_CACHE}" STREQUAL "")
  # Given with -D (the Android Gradle build passes the cache its SDL3 Java sources come from).
  file(TO_CMAKE_PATH "${SPECTRAE_DEPS_CACHE}" SPECTRAE_DEPS_CACHE)
elseif(DEFINED ENV{SPECTRAE_DEPS_CACHE} AND NOT "$ENV{SPECTRAE_DEPS_CACHE}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{SPECTRAE_DEPS_CACHE}" SPECTRAE_DEPS_CACHE)
elseif(WIN32 AND DEFINED ENV{LOCALAPPDATA} AND NOT "$ENV{LOCALAPPDATA}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/spectrae-deps" SPECTRAE_DEPS_CACHE)
elseif(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{HOME}/.cache/spectrae-deps" SPECTRAE_DEPS_CACHE)
else()
  set(SPECTRAE_DEPS_CACHE "${CMAKE_BINARY_DIR}/_deps")
endif()

set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}/_deps" CACHE PATH "Per-build-tree FetchContent directory")
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Skip remote update checks for pinned FetchContent deps")

include(FetchContent)

# Dependencies are static unless they opt out (libprojectM for the LGPL, SDL3 on Android). libprojectM
# caches BUILD_SHARED_LIBS=ON, which would make Catch2 a DLL from the second configure on; this
# variable hides the cached one.
set(BUILD_SHARED_LIBS OFF)

set(SPECTRAE_RELEASE_VERSION "" CACHE STRING "Version of a tagged release build, such as 0.2.0")
option(SPECTRAE_BUILD_TESTS "Build Spectrae unit and contract tests" ON)

# Headless EGL + OpenGL ES 3.0 rendering (Mesa llvmpipe in CI). On by default when the EGL and
# GLESv2 headers and libraries are found; Windows has neither and uses SPECTRAE_ENABLE_DESKTOP_GL.
set(_spectrae_egl_default OFF)
if(NOT WIN32)
  find_path(SPECTRAE_EGL_INCLUDE_DIR EGL/egl.h)
  find_path(SPECTRAE_GLES3_INCLUDE_DIR GLES3/gl3.h)
  find_library(SPECTRAE_EGL_LIBRARY EGL)
  find_library(SPECTRAE_GLESV2_LIBRARY GLESv2)
  if(SPECTRAE_EGL_INCLUDE_DIR AND SPECTRAE_GLES3_INCLUDE_DIR AND SPECTRAE_EGL_LIBRARY
     AND SPECTRAE_GLESV2_LIBRARY)
    set(_spectrae_egl_default ON)
  endif()
endif()
option(SPECTRAE_ENABLE_HEADLESS_EGL "Build the headless EGL renderer and the native shader engine"
       ${_spectrae_egl_default})
if(SPECTRAE_ENABLE_HEADLESS_EGL AND NOT _spectrae_egl_default)
  message(FATAL_ERROR "SPECTRAE_ENABLE_HEADLESS_EGL needs EGL/egl.h, GLES3/gl3.h, libEGL and "
                      "libGLESv2 (sudo apt install -y libegl1-mesa-dev libgles2-mesa-dev)")
endif()

# OpenGL 3.3 Core for the Windows desktop host. Entry points are loaded at runtime through WGL
# (adapters/render_gl/gl_api), so it needs no GL SDK and the build never depends on a GPU driver.
option(SPECTRAE_ENABLE_DESKTOP_GL "Build the OpenGL 3.3 Core renderer for Windows" ${WIN32})
if(SPECTRAE_ENABLE_DESKTOP_GL AND NOT WIN32)
  message(FATAL_ERROR "SPECTRAE_ENABLE_DESKTOP_GL is Windows only (WGL); other platforms use "
                      "SPECTRAE_ENABLE_HEADLESS_EGL")
endif()
# Either backend gives the native engine, GlCompositor, and OffscreenFramebuffer.
set(SPECTRAE_HAS_GL OFF)
if(SPECTRAE_ENABLE_HEADLESS_EGL OR SPECTRAE_ENABLE_DESKTOP_GL)
  set(SPECTRAE_HAS_GL ON)
endif()

# libprojectM v4 (LGPL-2.1, shared library) behind adapters/engine_projectm. Needs either GL stack
# (GLES 3.0, or OpenGL 3.3 Core on Windows) and the pinned submodule
# (git submodule update --init --recursive).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/SpectraeProjectM.cmake")
spectrae_projectm_sources_present("${CMAKE_CURRENT_SOURCE_DIR}/third_party/projectm"
                                  _spectrae_projectm_sources)
set(_spectrae_projectm_default OFF)
if(SPECTRAE_HAS_GL AND _spectrae_projectm_sources)
  set(_spectrae_projectm_default ON)
endif()
option(SPECTRAE_ENABLE_PROJECTM "Build the libprojectM engine adapter" ${_spectrae_projectm_default})
if(SPECTRAE_ENABLE_PROJECTM AND NOT _spectrae_projectm_default)
  message(FATAL_ERROR "SPECTRAE_ENABLE_PROJECTM needs SPECTRAE_ENABLE_HEADLESS_EGL (or "
                      "SPECTRAE_ENABLE_DESKTOP_GL on Windows) and the third_party/projectm "
                      "submodule with vendor/projectm-eval "
                      "(git submodule update --init --recursive)")
endif()

add_library(spectrae_warnings INTERFACE)
target_compile_features(spectrae_warnings INTERFACE cxx_std_20)
if(MSVC)
  target_compile_options(spectrae_warnings INTERFACE /W4 /permissive- /utf-8)
else()
  target_compile_options(spectrae_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

# Debug builds still optimize the targets that work through whole pictures pixel by pixel:
# unoptimized, the gallery and the rendering tests take minutes longer. MSVC builds are
# RelWithDebInfo already, and sanitizer builds keep their flags so reports stay readable.
function(spectrae_optimize_debug target)
  if(NOT MSVC AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    target_compile_options(${target} PRIVATE "$<$<CONFIG:Debug>:-O2>")
  endif()
endfunction()

if(SPECTRAE_BUILD_TESTS)
  enable_testing()
  set(SPECTRAE_CATCH2_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/catch2-3.7.1-src")
  if(NOT FETCHCONTENT_SOURCE_DIR_CATCH2 AND EXISTS "${SPECTRAE_CATCH2_SOURCE_DIR}/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_CATCH2 "${SPECTRAE_CATCH2_SOURCE_DIR}")
  elseif(FETCHCONTENT_SOURCE_DIR_CATCH2 AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_CATCH2}/CMakeLists.txt")
    unset(FETCHCONTENT_SOURCE_DIR_CATCH2 CACHE)
    unset(FETCHCONTENT_SOURCE_DIR_CATCH2)
  endif()
  FetchContent_Declare(
    Catch2
    URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.7.1.tar.gz
    URL_HASH SHA256=c991b247a1a0d7bb9c39aa35faf0fe9e19764213f28ffba3109388e62ee0269c
    SOURCE_DIR "${SPECTRAE_CATCH2_SOURCE_DIR}"
  )
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
endif()

# Font parsing and glyph rasterization for ui/: one header, pinned by commit (upstream has no tags).
set(SPECTRAE_STB_COMMIT 9f755b604db3492df2cbeb39bf84b81e3e3932e3)
set(SPECTRAE_STB_TRUETYPE_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/stb_truetype-1.28-src")
if(NOT FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE
   AND EXISTS "${SPECTRAE_STB_TRUETYPE_SOURCE_DIR}/stb_truetype.h")
  set(FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE "${SPECTRAE_STB_TRUETYPE_SOURCE_DIR}")
elseif(FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE
       AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE}/stb_truetype.h")
  unset(FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE CACHE)
  unset(FETCHCONTENT_SOURCE_DIR_STB_TRUETYPE)
endif()
FetchContent_Declare(
  stb_truetype
  URL https://raw.githubusercontent.com/nothings/stb/${SPECTRAE_STB_COMMIT}/stb_truetype.h
  URL_HASH SHA256=428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
  DOWNLOAD_NO_EXTRACT TRUE
  DOWNLOAD_DIR "${SPECTRAE_STB_TRUETYPE_SOURCE_DIR}"
  SOURCE_DIR "${SPECTRAE_STB_TRUETYPE_SOURCE_DIR}"
)
FetchContent_MakeAvailable(stb_truetype)

# JPEG and PNG decoder for the thumbnails the hosts show: one header from the same commit.
set(SPECTRAE_STB_IMAGE_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/stb_image-2.32-src")
if(NOT FETCHCONTENT_SOURCE_DIR_STB_IMAGE AND EXISTS "${SPECTRAE_STB_IMAGE_SOURCE_DIR}/stb_image.h")
  set(FETCHCONTENT_SOURCE_DIR_STB_IMAGE "${SPECTRAE_STB_IMAGE_SOURCE_DIR}")
elseif(FETCHCONTENT_SOURCE_DIR_STB_IMAGE
       AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_STB_IMAGE}/stb_image.h")
  unset(FETCHCONTENT_SOURCE_DIR_STB_IMAGE CACHE)
  unset(FETCHCONTENT_SOURCE_DIR_STB_IMAGE)
endif()
FetchContent_Declare(
  stb_image
  URL https://raw.githubusercontent.com/nothings/stb/${SPECTRAE_STB_COMMIT}/stb_image.h
  URL_HASH SHA256=deb4f18c9ca21b751a1323019031c94c0bf5ca1d2929ef5913cc56f00aab6e91
  DOWNLOAD_NO_EXTRACT TRUE
  DOWNLOAD_DIR "${SPECTRAE_STB_IMAGE_SOURCE_DIR}"
  SOURCE_DIR "${SPECTRAE_STB_IMAGE_SOURCE_DIR}"
)
FetchContent_MakeAvailable(stb_image)

# SVG parsing and rasterization for the icons in ui/: two headers, pinned by commit (upstream has no
# tags). SOURCE_SUBDIR names a directory without a CMakeLists.txt, so this only downloads it.
set(SPECTRAE_NANOSVG_COMMIT 239e102ec2c691f2902e20ace2ed36ee4a35cfe6)
set(SPECTRAE_NANOSVG_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/nanosvg-239e102-src")
if(NOT FETCHCONTENT_SOURCE_DIR_NANOSVG AND EXISTS "${SPECTRAE_NANOSVG_SOURCE_DIR}/src/nanosvg.h")
  set(FETCHCONTENT_SOURCE_DIR_NANOSVG "${SPECTRAE_NANOSVG_SOURCE_DIR}")
elseif(FETCHCONTENT_SOURCE_DIR_NANOSVG
       AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_NANOSVG}/src/nanosvg.h")
  unset(FETCHCONTENT_SOURCE_DIR_NANOSVG CACHE)
  unset(FETCHCONTENT_SOURCE_DIR_NANOSVG)
endif()
FetchContent_Declare(
  nanosvg
  URL https://github.com/memononen/nanosvg/archive/${SPECTRAE_NANOSVG_COMMIT}.tar.gz
  URL_HASH SHA256=2bc68bdb518d7800252042e5cad50a0ab321596f0cbf49ef2a752926329063d2
  SOURCE_DIR "${SPECTRAE_NANOSVG_SOURCE_DIR}"
  SOURCE_SUBDIR src
)
FetchContent_MakeAvailable(nanosvg)

if(WIN32)
  set(SPECTRAE_MINIAUDIO_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/miniaudio-0.11.21-src")
  if(NOT FETCHCONTENT_SOURCE_DIR_MINIAUDIO AND EXISTS "${SPECTRAE_MINIAUDIO_SOURCE_DIR}/miniaudio.h")
    set(FETCHCONTENT_SOURCE_DIR_MINIAUDIO "${SPECTRAE_MINIAUDIO_SOURCE_DIR}")
  elseif(FETCHCONTENT_SOURCE_DIR_MINIAUDIO AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_MINIAUDIO}/miniaudio.h")
    unset(FETCHCONTENT_SOURCE_DIR_MINIAUDIO CACHE)
    unset(FETCHCONTENT_SOURCE_DIR_MINIAUDIO)
  endif()
  FetchContent_Declare(
    miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.21.tar.gz
    URL_HASH SHA256=6afb5c231613d2fab4f1c668b7243ff9a7d6d78a7f5a2692c133f026fe508506
    SOURCE_DIR "${SPECTRAE_MINIAUDIO_SOURCE_DIR}"
  )
  FetchContent_MakeAvailable(miniaudio)
endif()

# libprojectM's OpenGL loader on Windows; adapters/engine_projectm links it into the DLL. The archive
# has no top-level CMakeLists.txt, so this only downloads it.
if(WIN32 AND SPECTRAE_ENABLE_PROJECTM)
  set(SPECTRAE_GLEW_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/glew-2.2.0-src")
  if(NOT FETCHCONTENT_SOURCE_DIR_GLEW AND EXISTS "${SPECTRAE_GLEW_SOURCE_DIR}/src/glew.c")
    set(FETCHCONTENT_SOURCE_DIR_GLEW "${SPECTRAE_GLEW_SOURCE_DIR}")
  elseif(FETCHCONTENT_SOURCE_DIR_GLEW AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_GLEW}/src/glew.c")
    unset(FETCHCONTENT_SOURCE_DIR_GLEW CACHE)
    unset(FETCHCONTENT_SOURCE_DIR_GLEW)
  endif()
  FetchContent_Declare(
    glew
    URL https://github.com/nigels-com/glew/releases/download/glew-2.2.0/glew-2.2.0.tgz
    URL_HASH SHA256=d4fc82893cfb00109578d0a1a2337fb8ca335b3ceccf97b97e5cc7f08e4353e1
    SOURCE_DIR "${SPECTRAE_GLEW_SOURCE_DIR}"
  )
  FetchContent_MakeAvailable(glew)
endif()

# JPEG encoder for thumbnails (tools/triage and imported-preset first-play capture): one header.
set(SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/stb_image_write-1.18-src")
if(NOT FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE
   AND EXISTS "${SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR}/stb_image_write.h")
  set(FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE "${SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR}")
elseif(FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE
       AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE}/stb_image_write.h")
  unset(FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE CACHE)
  unset(FETCHCONTENT_SOURCE_DIR_STB_IMAGE_WRITE)
endif()
FetchContent_Declare(
  stb_image_write
  URL https://raw.githubusercontent.com/nothings/stb/${SPECTRAE_STB_COMMIT}/stb_image_write.h
  URL_HASH SHA256=a8e7f77f0ccfdc9bac09a71268b131931ff81aafca82c393aeb6aaba10d9e7ca
  DOWNLOAD_NO_EXTRACT TRUE
  DOWNLOAD_DIR "${SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR}"
  SOURCE_DIR "${SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR}"
)
FetchContent_MakeAvailable(stb_image_write)

# ZIP reading and writing for preset import/export (MIT, AGPL-3.0 compatible).
set(SPECTRAE_MINIZ_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/miniz-3.0.2-src")
if(NOT FETCHCONTENT_SOURCE_DIR_MINIZ AND EXISTS "${SPECTRAE_MINIZ_SOURCE_DIR}/miniz.c")
  set(FETCHCONTENT_SOURCE_DIR_MINIZ "${SPECTRAE_MINIZ_SOURCE_DIR}")
elseif(FETCHCONTENT_SOURCE_DIR_MINIZ AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_MINIZ}/miniz.c")
  unset(FETCHCONTENT_SOURCE_DIR_MINIZ CACHE)
  unset(FETCHCONTENT_SOURCE_DIR_MINIZ)
endif()
FetchContent_Declare(
  miniz
  URL https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
  URL_HASH SHA256=ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5
  SOURCE_DIR "${SPECTRAE_MINIZ_SOURCE_DIR}"
)
FetchContent_MakeAvailable(miniz)

# SDL3 owns the desktop window, input, and GL context (ADR-0001). Static, with only the
# subsystems the host uses, so it builds quickly and adds no runtime DLL.
set(_spectrae_desktop_default ON)
if(ANDROID)
  set(_spectrae_desktop_default OFF)
endif()
option(SPECTRAE_BUILD_DESKTOP "Build the SDL3 desktop host (hosts/desktop)" ${_spectrae_desktop_default})
# The Android host (hosts/android) is a shared library loaded by SDLActivity; Gradle builds it.
set(_spectrae_android_default OFF)
if(ANDROID)
  set(_spectrae_android_default ON)
endif()
option(SPECTRAE_BUILD_ANDROID "Build the SDL3 Android host library (hosts/android)"
       ${_spectrae_android_default})
if(SPECTRAE_BUILD_ANDROID AND NOT ANDROID)
  message(FATAL_ERROR "SPECTRAE_BUILD_ANDROID needs the Android NDK toolchain (use ./x android)")
endif()
if(SPECTRAE_BUILD_DESKTOP OR SPECTRAE_BUILD_ANDROID)
  set(SPECTRAE_SDL3_VERSION 3.2.30)
  set(SPECTRAE_SDL3_SOURCE_DIR "${SPECTRAE_DEPS_CACHE}/sdl3-${SPECTRAE_SDL3_VERSION}-src")
  if(NOT FETCHCONTENT_SOURCE_DIR_SDL3 AND EXISTS "${SPECTRAE_SDL3_SOURCE_DIR}/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_SDL3 "${SPECTRAE_SDL3_SOURCE_DIR}")
  elseif(FETCHCONTENT_SOURCE_DIR_SDL3 AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_SDL3}/CMakeLists.txt")
    unset(FETCHCONTENT_SOURCE_DIR_SDL3 CACHE)
    unset(FETCHCONTENT_SOURCE_DIR_SDL3)
  endif()
  if(ANDROID)
    # SDLActivity loads libSDL3.so before the host library.
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
  endif()
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
  set(SDL_GPU OFF CACHE BOOL "" FORCE)
  set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
  set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
  set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
  if(ANDROID)
    set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
  else()
    set(SDL_DIALOG ON CACHE BOOL "" FORCE)
  endif()
  # Without X11 or Wayland headers (a bare WSL or container) SDL refuses to configure; build the
  # offscreen/dummy video drivers only, which is all --selftest needs.
  if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT DEFINED CACHE{SDL_UNIX_CONSOLE_BUILD})
    find_package(X11 QUIET)
    find_package(PkgConfig QUIET)
    set(_spectrae_have_wayland FALSE)
    if(PkgConfig_FOUND)
      pkg_check_modules(_SPECTRAE_WAYLAND QUIET wayland-client wayland-egl xkbcommon)
      set(_spectrae_have_wayland ${_SPECTRAE_WAYLAND_FOUND})
    endif()
    if(NOT X11_FOUND AND NOT _spectrae_have_wayland)
      message(STATUS "spectrae_desktop: no X11/Wayland dev libs; SDL3 builds without windowing "
                     "(sudo apt install -y libx11-dev libxext-dev libwayland-dev libxkbcommon-dev)")
      set(SDL_UNIX_CONSOLE_BUILD ON)
    endif()
  endif()
  FetchContent_Declare(
    SDL3
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-${SPECTRAE_SDL3_VERSION}.tar.gz
    URL_HASH SHA256=8bfb8f70a72f216dff66cde64b9d7b863d5e8aa46be7f2fd400d7f1f9baafe76
    SOURCE_DIR "${SPECTRAE_SDL3_SOURCE_DIR}"
  )
  # ccache cannot store what uses a precompiled header, so every new build tree compiled SDL again.
  set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
  FetchContent_MakeAvailable(SDL3)
  unset(CMAKE_DISABLE_PRECOMPILE_HEADERS)
endif()

foreach(_module IN ITEMS core ports app adapters ui shell tools hosts)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_module}/CMakeLists.txt")
    add_subdirectory("${_module}")
  endif()
endforeach()

if(SPECTRAE_BUILD_TESTS)
  add_subdirectory(tests)
endif()
