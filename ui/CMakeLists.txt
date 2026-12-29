add_library(spectrae_ui STATIC
  src/icons.cpp
  src/language.cpp
  src/ui_state.cpp
  src/draw_list.cpp
  src/layout.cpp
  src/layout_controls.cpp
  src/layout_floating.cpp
  src/layout_sheets.cpp
  src/layout_tv.cpp
  src/layout_lint.cpp
  src/long_text.cpp
  src/scene_registry.cpp
  src/scroll.cpp
  src/software_raster.cpp
  src/text.cpp
)

# Fonts and icons are compiled in: ui/ never reads files.
function(spectrae_ui_embed input header symbol)
  set(_output "${CMAKE_CURRENT_BINARY_DIR}/${symbol}.cpp")
  add_custom_command(
    OUTPUT "${_output}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${input}" "-DOUTPUT=${_output}" "-DHEADER=${header}"
            -DNAMESPACE=spectrae::ui::embedded "-DSYMBOL=${symbol}"
            -P "${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
    DEPENDS "${input}" "${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
    COMMENT "Embedding ${symbol}"
    VERBATIM
  )
  target_sources(spectrae_ui PRIVATE "${_output}")
endfunction()

foreach(_font IN ITEMS Regular SemiBold Bold WideBold)
  spectrae_ui_embed("${PROJECT_SOURCE_DIR}/assets/fonts/Archivo-${_font}.ttf"
                    embedded_fonts.hpp "kArchivo${_font}")
endforeach()

# ChevronDown is chevron-down.svg.
foreach(_icon IN ITEMS ChevronDown ChevronLeft ChevronRight ChevronUp Close Export Fullscreen Grid
        Heart HeartFilled Hide Import Mood More Mute Pause Pin PinFilled Play
        PlayPause Settings SkipNext SkipPrevious)
  string(REGEX REPLACE "([a-z])([A-Z])" "\\1-\\2" _file "${_icon}")
  string(TOLOWER "${_file}" _file)
  spectrae_ui_embed("${PROJECT_SOURCE_DIR}/assets/icons/ui/${_file}.svg"
                    embedded_icons.hpp "kIcon${_icon}")
endforeach()
spectrae_ui_embed("${PROJECT_SOURCE_DIR}/assets/icons/spectrae_foreground.svg"
                  embedded_icons.hpp kIconLogo)

target_include_directories(spectrae_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(spectrae_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(spectrae_ui SYSTEM PRIVATE
  "${stb_truetype_SOURCE_DIR}"
  "${nanosvg_SOURCE_DIR}/src"
)
target_compile_features(spectrae_ui PUBLIC cxx_std_20)
target_link_libraries(spectrae_ui
  PUBLIC
    spectrae_core
    spectrae_ports
  PRIVATE
    spectrae_warnings
)
spectrae_optimize_debug(spectrae_ui)
