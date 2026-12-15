add_subdirectory(render_gl)
if(SPECTRAE_ENABLE_HEADLESS_EGL)
  add_subdirectory(engine_native)
endif()
