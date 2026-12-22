# Touch gesture, TV remote, screen reader mapping, selftest, and preset-pack extraction logic: no SDL, JNI,
# or GL, so desktop unit tests cover it.
add_library(spectrae_android_lib STATIC
  src/accessibility.cpp
  src/pack_extractor.cpp
  src/selftest.cpp
  src/touch_input.cpp
  src/tv_input.cpp
)
target_include_directories(spectrae_android_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spectrae_android_lib
  PUBLIC spectrae_desktop_lib
  PRIVATE spectrae_warnings
)

if(NOT SPECTRAE_BUILD_ANDROID)
  return()
endif()
if(NOT SPECTRAE_ENABLE_HEADLESS_EGL)
  message(FATAL_ERROR "hosts/android needs the GLES 3.0 stack (SPECTRAE_ENABLE_HEADLESS_EGL)")
endif()

# Composition root loaded by SpectraeActivity as libspectrae.so, after libSDL3.so and
# libprojectM-4.so. It also exports the AudioCapture JNI bridge (linked in from spectrae_audio_android).
add_library(spectrae_android SHARED src/main.cpp src/selftest_driver.cpp)
set_target_properties(spectrae_android PROPERTIES OUTPUT_NAME spectrae)
target_include_directories(spectrae_android PRIVATE ${SPECTRAE_GLES3_INCLUDE_DIR})
target_compile_definitions(spectrae_android PRIVATE
  SPECTRAE_ANDROID_HAS_PROJECTM=$<BOOL:${SPECTRAE_ENABLE_PROJECTM}>
)
target_link_libraries(spectrae_android PRIVATE
  spectrae_android_lib
  spectrae_host_gl
  spectrae_adapter_engine_native
  spectrae_adapter_preset_manifest
  spectrae_adapter_render_gl
  spectrae_adapter_settings_json
  spectrae_audio_android
  spectrae_media_android
  spectrae_warnings
  SDL3::SDL3-shared
  GLESv3
  EGL
  log
)
if(SPECTRAE_ENABLE_PROJECTM)
  target_link_libraries(spectrae_android PRIVATE spectrae_adapter_engine_projectm)
endif()
