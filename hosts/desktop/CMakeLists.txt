# Pure host control logic (CLI, controller, overlay layer, selftest report). No SDL or GL, so its
# unit tests run anywhere, including Windows CI without a display. The Android host reuses the
# controller and overlay layer in touch mode.
add_library(spectrae_desktop_lib STATIC
  src/desktop_cli.cpp
  src/desktop_controller.cpp
  src/host_support.cpp
  src/overlay_layer.cpp
)
target_include_directories(spectrae_desktop_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spectrae_desktop_lib
  PUBLIC spectrae_core spectrae_ports spectrae_app spectrae_ui
  PRIVATE spectrae_warnings
)

# GLES 3.0 presenter (upscale blit + overlay blend), shared with the Android host.
if(SPECTRAE_ENABLE_HEADLESS_EGL)
  add_library(spectrae_host_gl STATIC src/gl_compositor.cpp)
  target_include_directories(spectrae_host_gl
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${SPECTRAE_GLES3_INCLUDE_DIR}
  )
  target_link_libraries(spectrae_host_gl
    PUBLIC spectrae_ui
    PRIVATE spectrae_desktop_lib spectrae_warnings ${SPECTRAE_GLESV2_LIBRARY}
  )
endif()

if(NOT SPECTRAE_BUILD_DESKTOP)
  return()
endif()

# Composition root: SDL3 window, GL pipeline, live audio, and the headless --selftest.
add_executable(spectrae_desktop
  src/main.cpp
  src/runtime.cpp
  src/selftest.cpp
)
target_link_libraries(spectrae_desktop PRIVATE
  spectrae_desktop_lib
  spectrae_adapter_preset_manifest
  spectrae_adapter_render_gl
  spectrae_warnings
  SDL3::SDL3-static
)
set(_spectrae_desktop_has_pulse 0)
if(TARGET spectrae_audio_pulse)
  set(_spectrae_desktop_has_pulse 1)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_audio_pulse)
endif()
if(WIN32)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_audio_wasapi)
endif()
target_compile_definitions(spectrae_desktop PRIVATE
  SPECTRAE_DESKTOP_HAS_GL=$<BOOL:${SPECTRAE_ENABLE_HEADLESS_EGL}>
  SPECTRAE_DESKTOP_HAS_PROJECTM=$<BOOL:${SPECTRAE_ENABLE_PROJECTM}>
  SPECTRAE_DESKTOP_HAS_PULSE=${_spectrae_desktop_has_pulse}
  SPECTRAE_DESKTOP_HAS_WASAPI=$<BOOL:${WIN32}>
  SPECTRAE_DESKTOP_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)
if(SPECTRAE_ENABLE_HEADLESS_EGL)
  target_include_directories(spectrae_desktop PRIVATE ${SPECTRAE_GLES3_INCLUDE_DIR})
  target_link_libraries(spectrae_desktop PRIVATE
    spectrae_host_gl
    spectrae_adapter_engine_native
    ${SPECTRAE_GLESV2_LIBRARY}
  )
endif()
if(SPECTRAE_ENABLE_PROJECTM)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_adapter_engine_projectm)
endif()
