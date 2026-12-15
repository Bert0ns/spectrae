set(_spectrae_require_pulse_default OFF)
if(DEFINED ENV{SPECTRAE_REQUIRE_PULSE_SIMPLE}
   AND "$ENV{SPECTRAE_REQUIRE_PULSE_SIMPLE}" MATCHES "^(1|ON|TRUE|YES|on|true|yes)$")
  set(_spectrae_require_pulse_default ON)
endif()
option(SPECTRAE_REQUIRE_PULSE_SIMPLE
       "Fail configure if libpulse-simple is unavailable"
       ${_spectrae_require_pulse_default})

find_package(PkgConfig QUIET)
set(_spectrae_have_pulse_simple 0)
if(PkgConfig_FOUND)
  pkg_check_modules(SPECTRAE_PULSE_SIMPLE IMPORTED_TARGET libpulse-simple)
  if(SPECTRAE_PULSE_SIMPLE_FOUND)
    set(_spectrae_have_pulse_simple 1)
  endif()
endif()

if(SPECTRAE_REQUIRE_PULSE_SIMPLE AND NOT _spectrae_have_pulse_simple)
  message(FATAL_ERROR "SPECTRAE_REQUIRE_PULSE_SIMPLE is ON, but libpulse-simple was not found "
                      "via pkg-config (install pkg-config and libpulse-dev)")
endif()

if(_spectrae_have_pulse_simple)
  message(STATUS "spectrae_audio_pulse: libpulse-simple found "
                 "(${SPECTRAE_PULSE_SIMPLE_VERSION}; SPECTRAE_HAVE_PULSE_SIMPLE=1)")
else()
  message(STATUS "spectrae_audio_pulse: libpulse-simple not found (SPECTRAE_HAVE_PULSE_SIMPLE=0)")
endif()

add_library(spectrae_audio_pulse STATIC
  src/pulse_audio_source.cpp
)

target_include_directories(spectrae_audio_pulse PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_definitions(spectrae_audio_pulse PRIVATE
  SPECTRAE_HAVE_PULSE_SIMPLE=${_spectrae_have_pulse_simple}
)

target_link_libraries(spectrae_audio_pulse
  PUBLIC spectrae_ports spectrae_core
  PRIVATE spectrae_warnings
)

if(_spectrae_have_pulse_simple)
  target_link_libraries(spectrae_audio_pulse PRIVATE PkgConfig::SPECTRAE_PULSE_SIMPLE)
endif()
