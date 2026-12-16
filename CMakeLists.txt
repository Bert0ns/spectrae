cmake_minimum_required(VERSION 3.25)

project(spectrae VERSION 0.1.0 LANGUAGES CXX)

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

# libprojectM v4 (LGPL-2.1, shared library) behind adapters/engine_projectm. Needs the GLES 3.0 stack
# and the pinned submodule (git submodule update --init --recursive). Windows stays off until
# its DLL build lands (#55).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/SpectraeProjectM.cmake")
spectrae_projectm_sources_present("${CMAKE_CURRENT_SOURCE_DIR}/third_party/projectm"
                                  _spectrae_projectm_sources)
set(_spectrae_projectm_default OFF)
if(SPECTRAE_ENABLE_HEADLESS_EGL AND _spectrae_projectm_sources)
  set(_spectrae_projectm_default ON)
endif()
option(SPECTRAE_ENABLE_PROJECTM "Build the libprojectM engine adapter" ${_spectrae_projectm_default})
if(SPECTRAE_ENABLE_PROJECTM AND NOT _spectrae_projectm_default)
  message(FATAL_ERROR "SPECTRAE_ENABLE_PROJECTM needs SPECTRAE_ENABLE_HEADLESS_EGL and the "
                      "third_party/projectm submodule with vendor/projectm-eval "
                      "(git submodule update --init --recursive)")
endif()

add_library(spectrae_warnings INTERFACE)
target_compile_features(spectrae_warnings INTERFACE cxx_std_20)
if(MSVC)
  target_compile_options(spectrae_warnings INTERFACE /W4 /permissive-)
else()
  target_compile_options(spectrae_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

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
  set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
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
  FetchContent_MakeAvailable(SDL3)
endif()

foreach(_module IN ITEMS core ports app adapters ui tools hosts)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_module}/CMakeLists.txt")
    add_subdirectory("${_module}")
  endif()
endforeach()

if(SPECTRAE_BUILD_TESTS)
  add_subdirectory(tests)
endif()
