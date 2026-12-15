find_package(PkgConfig QUIET)
set(_spectrae_have_pulse_simple 0)
if(PkgConfig_FOUND)
  pkg_check_modules(SPECTRAE_PULSE_SIMPLE IMPORTED_TARGET libpulse-simple)
  if(SPECTRAE_PULSE_SIMPLE_FOUND)
    set(_spectrae_have_pulse_simple 1)
  endif()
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
