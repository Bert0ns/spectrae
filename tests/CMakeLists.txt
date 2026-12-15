add_executable(spectrae_unit_tests
  unit/test_smoke.cpp
)

target_link_libraries(spectrae_unit_tests PRIVATE
  spectrae_warnings
  Catch2::Catch2WithMain
)

include(Catch)
catch_discover_tests(spectrae_unit_tests)
