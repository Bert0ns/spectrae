add_library(spectrae_adapter_preset_manifest STATIC src/preset_manifest_repository.cpp)

target_include_directories(spectrae_adapter_preset_manifest PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_preset_manifest
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings
)
