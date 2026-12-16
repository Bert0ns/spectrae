add_library(spectrae_adapter_engine_native STATIC src/native_shader_engine.cpp)

target_include_directories(spectrae_adapter_engine_native PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_engine_native
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings spectrae_gl_api
)
