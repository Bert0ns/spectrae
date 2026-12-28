# Pure host control logic (CLI, controller, overlay layer, image loading, selftest report). No SDL
# or GL, so its unit tests run anywhere, including Windows CI without a display. The Android host
# reuses the controller and overlay layer in touch mode.
add_library(spectrae_desktop_lib STATIC
  src/app_info.cpp
  src/background_images.cpp
  src/desktop_cli.cpp
  src/desktop_controller.cpp
  src/engine_switch.cpp
  src/host_support.cpp
  src/overlay_layer.cpp
  src/pending_dialogs.cpp
  src/preferences_keeper.cpp
  src/settings_keeper.cpp
  src/transfer_message.cpp
  src/user_data.cpp
  src/visual_recovery.cpp
  src/visual_transfers.cpp
)
target_include_directories(spectrae_desktop_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(spectrae_desktop_lib SYSTEM PRIVATE "${stb_image_SOURCE_DIR}")
find_package(Threads REQUIRED)
target_link_libraries(spectrae_desktop_lib
  PUBLIC spectrae_core spectrae_ports spectrae_app spectrae_ui spectrae_adapter_preset_manifest
  PRIVATE spectrae_warnings Threads::Threads
)

# The version About shows, from cmake/BuildVersion.cmake. The target runs on every build but writes
# the file only when the version changed, so a new commit compiles one small file and links again.
set(_version_source "${CMAKE_CURRENT_BINARY_DIR}/build_version.cpp")
add_custom_target(spectrae_build_version_source
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${_version_source}"
          "-DRELEASE_VERSION=${SPECTRAE_RELEASE_VERSION}"
          -P "${PROJECT_SOURCE_DIR}/cmake/BuildVersion.cmake"
  BYPRODUCTS "${_version_source}"
  COMMENT "Checking the version of the source"
  VERBATIM
)
add_library(spectrae_build_version STATIC "${_version_source}")
add_dependencies(spectrae_build_version spectrae_build_version_source)
target_include_directories(spectrae_build_version PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(spectrae_build_version PRIVATE cxx_std_20)
target_link_libraries(spectrae_desktop_lib PRIVATE spectrae_build_version)

# GL presenter (upscale blit), overlay renderer, and PBO thumbnail capturer, shared with Android.
if(SPECTRAE_HAS_GL)
  add_library(spectrae_host_gl STATIC
    src/gl_compositor.cpp
    src/gl_overlay_renderer.cpp
    src/thumbnail_capturer.cpp
  )
  target_include_directories(spectrae_host_gl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_include_directories(spectrae_host_gl SYSTEM PRIVATE "${stb_image_write_SOURCE_DIR}")
  target_link_libraries(spectrae_host_gl
    PUBLIC spectrae_ui
    PRIVATE spectrae_desktop_lib spectrae_gl_api spectrae_warnings
  )
endif()

if(NOT SPECTRAE_BUILD_DESKTOP)
  return()
endif()

# Composition root: SDL3 window, GL pipeline, live audio, and the headless --selftest.
add_executable(spectrae_desktop
  src/console.cpp
  src/main.cpp
  src/runtime.cpp
  src/selftest.cpp
)
target_link_libraries(spectrae_desktop PRIVATE
  spectrae_desktop_lib
  spectrae_adapter_preset_manifest
  spectrae_adapter_render_gl
  spectrae_adapter_settings_json
  spectrae_warnings
  SDL3::SDL3-static
)
set(_spectrae_desktop_has_pulse 0)
if(TARGET spectrae_audio_pulse)
  set(_spectrae_desktop_has_pulse 1)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_audio_pulse)
endif()
if(WIN32)
  enable_language(RC)
  target_sources(spectrae_desktop PRIVATE resources/spectrae.rc)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_audio_wasapi spectrae_media_windows)
  # The GUI subsystem: Windows opens no console window for it. src/console.cpp uses the terminal's.
  set_target_properties(spectrae_desktop PROPERTIES WIN32_EXECUTABLE ON)
  # A Windows screensaver is the same program under a .scr name, beside the DLLs and presets it loads.
  add_custom_command(TARGET spectrae_desktop POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:spectrae_desktop>"
            "$<TARGET_FILE_DIR:spectrae_desktop>/Spectrae.scr"
    VERBATIM
  )
endif()
target_compile_definitions(spectrae_desktop PRIVATE
  SPECTRAE_DESKTOP_HAS_GL=$<BOOL:${SPECTRAE_HAS_GL}>
  SPECTRAE_DESKTOP_HAS_PROJECTM=$<BOOL:${SPECTRAE_ENABLE_PROJECTM}>
  SPECTRAE_DESKTOP_HAS_PULSE=${_spectrae_desktop_has_pulse}
  SPECTRAE_DESKTOP_HAS_WASAPI=$<BOOL:${WIN32}>
  SPECTRAE_DESKTOP_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)
if(SPECTRAE_HAS_GL)
  target_sources(spectrae_desktop PRIVATE src/gl_window.cpp)
  target_link_libraries(spectrae_desktop PRIVATE
    spectrae_host_gl
    spectrae_adapter_engine_native
    spectrae_gl_api
  )
endif()
if(SPECTRAE_ENABLE_PROJECTM)
  target_link_libraries(spectrae_desktop PRIVATE spectrae_adapter_engine_projectm)
  spectrae_bundle_projectm_dll(spectrae_desktop)
  if(WIN32)
    # The notices the DLL's licenses require, in licenses/ beside the executable.
    set(_licenses "$<TARGET_FILE_DIR:spectrae_desktop>/licenses")
    set(_projectm "${PROJECT_SOURCE_DIR}/third_party/projectm")
    set(_copy "${CMAKE_COMMAND}" -E copy_if_different)
    add_custom_command(TARGET spectrae_desktop POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${_licenses}"
      COMMAND ${_copy} "${CMAKE_CURRENT_SOURCE_DIR}/licenses/NOTICE.txt" "${_licenses}"
      COMMAND ${_copy} "${PROJECT_SOURCE_DIR}/LICENSE" "${_licenses}/AGPL-3.0.txt"
      COMMAND ${_copy} "${_projectm}/LICENSE.txt" "${_licenses}/LGPL-2.1.txt"
      COMMAND ${_copy} "${_projectm}/vendor/projectm-eval/LICENSE.md" "${_licenses}/projectm-eval.txt"
      COMMAND ${_copy} "${_projectm}/vendor/hlslparser/LICENSE" "${_licenses}/hlslparser.txt"
      COMMAND ${_copy} "${glew_SOURCE_DIR}/LICENSE.txt" "${_licenses}/GLEW.txt"
      COMMAND ${_copy} "${PROJECT_SOURCE_DIR}/assets/fonts/OFL.txt" "${_licenses}/OFL-1.1.txt"
      COMMAND ${_copy} "${nanosvg_SOURCE_DIR}/LICENSE.txt" "${_licenses}/nanosvg.txt"
      COMMAND ${_copy} "${miniz_SOURCE_DIR}/LICENSE" "${_licenses}/miniz.txt"
      VERBATIM
    )
  endif()
endif()

# The pictures of the README, the website, the Play listing, and the UI spec (./x screenshots).
if(SPECTRAE_ENABLE_HEADLESS_EGL AND SPECTRAE_ENABLE_PROJECTM)
  add_executable(spectrae_screenshots
    src/runtime.cpp
    src/screenshots.cpp
  )
  get_target_property(_definitions spectrae_desktop COMPILE_DEFINITIONS)
  target_compile_definitions(spectrae_screenshots PRIVATE ${_definitions})
  target_include_directories(spectrae_screenshots SYSTEM PRIVATE "${stb_image_write_SOURCE_DIR}")
  get_target_property(_libraries spectrae_desktop LINK_LIBRARIES)
  target_link_libraries(spectrae_screenshots PRIVATE ${_libraries})
endif()
