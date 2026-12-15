set(_spectrae_have_wasapi_miniaudio 0)
if(WIN32 AND DEFINED miniaudio_SOURCE_DIR AND EXISTS "${miniaudio_SOURCE_DIR}/miniaudio.h")
  set(_spectrae_have_wasapi_miniaudio 1)
endif()

if(WIN32 AND NOT _spectrae_have_wasapi_miniaudio)
  message(FATAL_ERROR "spectrae_audio_wasapi: miniaudio.h was not found in "
                      "miniaudio_SOURCE_DIR (${miniaudio_SOURCE_DIR})")
endif()

if(_spectrae_have_wasapi_miniaudio)
  message(STATUS "spectrae_audio_wasapi: miniaudio found (SPECTRAE_HAVE_WASAPI_MINIAUDIO=1)")
else()
  message(STATUS "spectrae_audio_wasapi: non-Windows host, live WASAPI backend disabled "
                 "(SPECTRAE_HAVE_WASAPI_MINIAUDIO=0)")
endif()

add_library(spectrae_audio_wasapi STATIC
  src/wasapi_audio_source.cpp
)

target_include_directories(spectrae_audio_wasapi PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(_spectrae_have_wasapi_miniaudio)
  target_include_directories(spectrae_audio_wasapi SYSTEM PRIVATE
    "${miniaudio_SOURCE_DIR}"
  )
endif()

target_compile_definitions(spectrae_audio_wasapi PRIVATE
  SPECTRAE_HAVE_WASAPI_MINIAUDIO=${_spectrae_have_wasapi_miniaudio}
)

target_link_libraries(spectrae_audio_wasapi
  PUBLIC spectrae_ports spectrae_core
  PRIVATE spectrae_warnings
)
