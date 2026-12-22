add_library(spectrae_media_android STATIC src/android_media_control.cpp)

target_include_directories(spectrae_media_android PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_media_android
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings
)
