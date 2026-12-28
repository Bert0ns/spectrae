add_executable(spectrae_gallery
  gallery/main.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(spectrae_gallery
  PRIVATE
    Threads::Threads
    spectrae_ui
    spectrae_core
    spectrae_ports
    spectrae_app
    spectrae_adapter_render_gl
    spectrae_warnings
)
spectrae_optimize_debug(spectrae_gallery)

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
  target_compile_definitions(spectrae_react PRIVATE
    SPECTRAE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    SPECTRAE_HAS_PROJECTM=$<BOOL:${SPECTRAE_ENABLE_PROJECTM}>
  )
  if(SPECTRAE_ENABLE_PROJECTM)
    target_link_libraries(spectrae_react PRIVATE spectrae_adapter_engine_projectm)
  endif()
endif()

# Triage tier rules, manifest writer, flash meter, and thumbnail scoring: pure C++, unit-tested on every platform.
add_library(spectrae_triage_lib STATIC
  triage/flash.cpp
  triage/thumbnail.cpp
  triage/triage.cpp
)
target_include_directories(spectrae_triage_lib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/triage/include
)
target_link_libraries(spectrae_triage_lib
  PUBLIC spectrae_core
  PRIVATE spectrae_warnings
)

if(SPECTRAE_ENABLE_PROJECTM AND SPECTRAE_ENABLE_HEADLESS_EGL)
  add_executable(spectrae_triage
    triage/main.cpp
  )
  target_link_libraries(spectrae_triage
    PRIVATE
      spectrae_triage_lib
      spectrae_core
      spectrae_ports
      spectrae_adapter_engine_projectm
      spectrae_adapter_render_gl
      spectrae_warnings
  )

  add_executable(spectrae_framerate
    triage/framerate_main.cpp
    triage/flash.cpp
  )
  # Compares every pixel of tens of thousands of frames, too slow in Debug builds without this.
  target_compile_options(spectrae_framerate PRIVATE -O2)
  target_link_libraries(spectrae_framerate
    PRIVATE
      spectrae_triage_lib
      spectrae_core
      spectrae_adapter_engine_projectm
      spectrae_adapter_render_gl
      spectrae_warnings
      GLESv2
  )
endif()

if(SPECTRAE_ENABLE_PROJECTM AND SPECTRAE_ENABLE_HEADLESS_EGL AND NOT ANDROID
   AND SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR)
  add_executable(spectrae_thumbnails
    triage/thumbnails_main.cpp
  )
  target_include_directories(spectrae_thumbnails SYSTEM PRIVATE
    "${SPECTRAE_STB_IMAGE_WRITE_SOURCE_DIR}"
  )
  target_link_libraries(spectrae_thumbnails
    PRIVATE
      spectrae_triage_lib
      spectrae_core
      spectrae_ports
      spectrae_adapter_engine_native
      spectrae_adapter_engine_projectm
      spectrae_adapter_render_gl
      spectrae_warnings
  )
endif()
