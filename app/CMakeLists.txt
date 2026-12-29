add_library(spectrae_app STATIC
  src/adaptive_resolution_governor.cpp
  src/director.cpp
  src/frame_pacer.cpp
  src/session.cpp
  src/user_library.cpp
)

target_include_directories(spectrae_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(spectrae_app PUBLIC cxx_std_20)
target_link_libraries(spectrae_app
  PUBLIC
    spectrae_core
    spectrae_ports
  PRIVATE
    spectrae_warnings
)
