add_executable(spectrae_unit_tests
  unit/test_smoke.cpp
  unit/test_clock_rng.cpp
  unit/test_ring_buffer.cpp
  unit/test_audio_features.cpp
  unit/test_catalog_scheduler.cpp
  unit/test_wav.cpp
)

target_link_libraries(spectrae_unit_tests PRIVATE
  spectrae_warnings
  spectrae_core
  spectrae_ports
  Catch2::Catch2WithMain
)

include(Catch)
catch_discover_tests(spectrae_unit_tests)
