# What both hosts share: controller, settings and preferences keepers, imports and exports, image
# loading, selftest report. No SDL or GL, so its unit tests run anywhere, including Windows CI without
# a display. system_language.hpp needs SDL, so only the hosts' main files include it.
add_library(spectrae_shell STATIC
  src/app_info.cpp
  src/background_images.cpp
  src/controller.cpp
  src/engine_stack.cpp
  src/engine_switch.cpp
  src/host_support.cpp
  src/message_queue.cpp
  src/motion_model.cpp
  src/playback_projection.cpp
  src/preferences_keeper.cpp
  src/scroll_model.cpp
  src/settings_keeper.cpp
  src/transfer_message.cpp
  src/visual_recovery.cpp
  src/visual_transfers.cpp
)
target_include_directories(spectrae_shell PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(spectrae_shell SYSTEM PRIVATE "${stb_image_SOURCE_DIR}")
find_package(Threads REQUIRED)
target_link_libraries(spectrae_shell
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
target_link_libraries(spectrae_shell PRIVATE spectrae_build_version)

# GL presenter (upscale blit), overlay renderer, and PBO thumbnail capturer.
if(SPECTRAE_HAS_GL)
  add_library(spectrae_shell_gl STATIC
    src/gl_compositor.cpp
    src/gl_overlay_renderer.cpp
    src/thumbnail_capturer.cpp
  )
  target_include_directories(spectrae_shell_gl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_include_directories(spectrae_shell_gl SYSTEM PRIVATE "${stb_image_write_SOURCE_DIR}")
  target_link_libraries(spectrae_shell_gl
    PUBLIC spectrae_ui
    PRIVATE spectrae_shell spectrae_gl_api spectrae_warnings
  )
endif()
