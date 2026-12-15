add_library(spectrae_adapter_render_gl STATIC src/image_buffer.cpp)

target_include_directories(spectrae_adapter_render_gl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spectrae_adapter_render_gl
  PUBLIC spectrae_ports
  PRIVATE spectrae_warnings
)

if(SPECTRAE_ENABLE_HEADLESS_EGL)
  target_sources(spectrae_adapter_render_gl PRIVATE src/headless_egl.cpp)
  target_include_directories(spectrae_adapter_render_gl PRIVATE
    ${SPECTRAE_EGL_INCLUDE_DIR}
    ${SPECTRAE_GLES3_INCLUDE_DIR}
  )
  target_link_libraries(spectrae_adapter_render_gl PRIVATE
    ${SPECTRAE_EGL_LIBRARY}
    ${SPECTRAE_GLESV2_LIBRARY}
  )
endif()
