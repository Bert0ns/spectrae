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
  endif()
endif()

if(DEFINED ENV{SPECTRAE_DEPS_CACHE} AND NOT "$ENV{SPECTRAE_DEPS_CACHE}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{SPECTRAE_DEPS_CACHE}" SPECTRAE_DEPS_CACHE_DIR)
elseif(WIN32 AND DEFINED ENV{LOCALAPPDATA} AND NOT "$ENV{LOCALAPPDATA}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/spectrae-deps" SPECTRAE_DEPS_CACHE_DIR)
elseif(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{HOME}/.cache/spectrae-deps" SPECTRAE_DEPS_CACHE_DIR)
else()
  set(SPECTRAE_DEPS_CACHE_DIR "${CMAKE_BINARY_DIR}/_deps")
endif()

set(FETCHCONTENT_BASE_DIR "${SPECTRAE_DEPS_CACHE_DIR}" CACHE PATH "Shared dependency cache")

include(FetchContent)

option(SPECTRAE_BUILD_TESTS "Build Spectrae unit and contract tests" ON)

add_library(spectrae_warnings INTERFACE)
target_compile_features(spectrae_warnings INTERFACE cxx_std_20)
if(MSVC)
  target_compile_options(spectrae_warnings INTERFACE /W4 /permissive-)
else()
  target_compile_options(spectrae_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

if(SPECTRAE_BUILD_TESTS)
  enable_testing()
  FetchContent_Declare(
    Catch2
    URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.7.1.tar.gz
    URL_HASH SHA256=c991b247a1a0d7bb9c39aa35faf0fe9e19764213f28ffba3109388e62ee0269c
    BINARY_DIR "${CMAKE_BINARY_DIR}/_deps/catch2-build"
  )
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
endif()

foreach(_module IN ITEMS core ports app adapters ui tools hosts)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_module}/CMakeLists.txt")
    add_subdirectory("${_module}")
  endif()
endforeach()

if(SPECTRAE_BUILD_TESTS)
  add_subdirectory(tests)
endif()
