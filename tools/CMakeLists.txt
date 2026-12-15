add_executable(spectrae_gallery
  gallery/main.cpp
)

target_link_libraries(spectrae_gallery
  PRIVATE
    spectrae_ui
    spectrae_core
    spectrae_ports
    spectrae_app
    spectrae_adapter_render_gl
    spectrae_warnings
)

add_library(spectrae_react_lib STATIC
  react/react_analysis.cpp
)

target_include_directories(spectrae_react_lib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/react/include
)

target_link_libraries(spectrae_react_lib
  PUBLIC
    spectrae_core
    spectrae_ports
    spectrae_adapter_render_gl
  PRIVATE
    spectrae_warnings
)

if(SPECTRAE_ENABLE_HEADLESS_EGL)
  add_executable(spectrae_react
    react/main.cpp
  )
  target_link_libraries(spectrae_react
    PRIVATE
      spectrae_react_lib
      spectrae_adapter_engine_native
      spectrae_warnings
  )
endif()
