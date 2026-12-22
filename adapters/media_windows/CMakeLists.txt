add_library(spectrae_media_windows STATIC src/windows_media_control.cpp)

target_include_directories(spectrae_media_windows PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_media_windows
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings
)
