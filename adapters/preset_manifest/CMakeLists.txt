add_library(spectrae_miniz STATIC "${miniz_SOURCE_DIR}/miniz.c")
target_include_directories(spectrae_miniz PUBLIC "${miniz_SOURCE_DIR}")
if(MSVC)
  target_compile_options(spectrae_miniz PRIVATE /W0)
else()
  target_compile_options(spectrae_miniz PRIVATE -w)
endif()
spectrae_optimize_debug(spectrae_miniz)

add_library(spectrae_adapter_preset_manifest STATIC
  src/combined_preset_repository.cpp
  src/preset_import_export.cpp
  src/preset_manifest_repository.cpp
)

target_include_directories(spectrae_adapter_preset_manifest PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_preset_manifest
  PUBLIC spectrae_ports
  PRIVATE spectrae_miniz spectrae_warnings
)
