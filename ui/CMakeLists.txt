add_library(spectrae_ui STATIC
  src/ui_state.cpp
  src/layout.cpp
  src/layout_lint.cpp
  src/scene_registry.cpp
  src/software_raster.cpp
)

target_include_directories(spectrae_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(spectrae_ui PUBLIC cxx_std_20)
target_link_libraries(spectrae_ui
  PUBLIC
    spectrae_core
    spectrae_ports
    spectrae_app
  PRIVATE
    spectrae_warnings
)
