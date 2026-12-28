# The GL header every GL target uses, plus the library behind it: the system GLESv2, or on Windows a
# small WGL loader for OpenGL 3.3 Core. It carries none of this adapter's own headers.
if(SPECTRAE_ENABLE_DESKTOP_GL)
  add_library(spectrae_gl_api STATIC gl_api/src/gl33_loader.cpp)
  target_include_directories(spectrae_gl_api PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/gl_api/include)
  target_link_libraries(spectrae_gl_api PRIVATE spectrae_warnings)
elseif(SPECTRAE_ENABLE_HEADLESS_EGL)
  add_library(spectrae_gl_api INTERFACE)
  target_include_directories(spectrae_gl_api INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/gl_api/include
    ${SPECTRAE_GLES3_INCLUDE_DIR}
  )
  target_link_libraries(spectrae_gl_api INTERFACE ${SPECTRAE_GLESV2_LIBRARY})
endif()

add_library(spectrae_adapter_render_gl STATIC src/image_buffer.cpp)

target_include_directories(spectrae_adapter_render_gl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spectrae_adapter_render_gl
  PUBLIC spectrae_ports
  PRIVATE spectrae_miniz spectrae_warnings
)
spectrae_optimize_debug(spectrae_adapter_render_gl)

if(SPECTRAE_HAS_GL)
  target_sources(spectrae_adapter_render_gl PRIVATE src/offscreen_framebuffer.cpp)
  target_link_libraries(spectrae_adapter_render_gl PRIVATE spectrae_gl_api)
endif()
if(SPECTRAE_ENABLE_HEADLESS_EGL)
  target_sources(spectrae_adapter_render_gl PRIVATE src/headless_egl.cpp)
  target_include_directories(spectrae_adapter_render_gl PRIVATE ${SPECTRAE_EGL_INCLUDE_DIR})
  target_link_libraries(spectrae_adapter_render_gl PRIVATE ${SPECTRAE_EGL_LIBRARY})
endif()
