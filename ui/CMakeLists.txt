add_library(spectrae_ui STATIC
  src/ui_state.cpp
  src/layout.cpp
  src/layout_lint.cpp
  src/scene_registry.cpp
  src/software_raster.cpp
  src/text.cpp
)

# The fonts are compiled in: ui/ never reads files.
foreach(_font IN ITEMS Regular SemiBold Bold WideBold)
  set(_input "${PROJECT_SOURCE_DIR}/assets/fonts/Archivo-${_font}.ttf")
  set(_output "${CMAKE_CURRENT_BINARY_DIR}/archivo_${_font}.cpp")
  add_custom_command(
    OUTPUT "${_output}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${_input}" "-DOUTPUT=${_output}" -DHEADER=embedded_fonts.hpp
            -DNAMESPACE=spectrae::ui::embedded "-DSYMBOL=kArchivo${_font}"
            -P "${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
    DEPENDS "${_input}" "${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
    COMMENT "Embedding Archivo-${_font}.ttf"
    VERBATIM
  )
  target_sources(spectrae_ui PRIVATE "${_output}")
endforeach()

target_include_directories(spectrae_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(spectrae_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(spectrae_ui SYSTEM PRIVATE "${stb_truetype_SOURCE_DIR}")
target_compile_features(spectrae_ui PUBLIC cxx_std_20)
target_link_libraries(spectrae_ui
  PUBLIC
    spectrae_core
    spectrae_ports
    spectrae_app
  PRIVATE
    spectrae_warnings
)
