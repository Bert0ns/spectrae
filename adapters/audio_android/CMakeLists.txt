# Portable C++20 so desktop builds test the Android capture logic; only the JNI bridge needs the NDK.
add_library(spectrae_audio_android STATIC
  src/android_audio_source.cpp
  src/published_audio_source.cpp
)

target_include_directories(spectrae_audio_android PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(spectrae_audio_android
  PUBLIC spectrae_ports spectrae_core
  PRIVATE spectrae_warnings
)

if(ANDROID)
  target_sources(spectrae_audio_android PRIVATE src/android_audio_jni.cpp)
  # Nothing in C++ references the JNI exports, so the linker would drop them from the host .so.
  # Requiring one symbol pulls in the whole bridge object.
  target_link_options(spectrae_audio_android INTERFACE
    "LINKER:--undefined=Java_io_github_bert0ns_spectrae_AudioCapture_nativeCreate"
  )
endif()
