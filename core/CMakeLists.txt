add_library(spectrae_core STATIC
  src/audio_features.cpp
  src/bass_shelf.cpp
  src/json.cpp
  src/preset_catalog.cpp
  src/scheduler.cpp
  src/step_pacer.cpp
  src/texture_references.cpp
  src/user_settings.cpp
  src/wav.cpp
)

target_include_directories(spectrae_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(spectrae_core PUBLIC cxx_std_20)
target_link_libraries(spectrae_core PRIVATE spectrae_warnings)
