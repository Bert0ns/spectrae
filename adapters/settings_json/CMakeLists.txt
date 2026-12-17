add_library(spectrae_adapter_settings_json STATIC src/settings_json_store.cpp)

target_include_directories(spectrae_adapter_settings_json PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_settings_json
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings
)
