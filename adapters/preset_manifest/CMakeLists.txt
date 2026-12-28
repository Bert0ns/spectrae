add_library(spectrae_miniz STATIC "${miniz_SOURCE_DIR}/miniz.c")
target_include_directories(spectrae_miniz PUBLIC "${miniz_SOURCE_DIR}")
if(MSVC)
  target_compile_options(spectrae_miniz PRIVATE /W0)
else()
  target_compile_options(spectrae_miniz PRIVATE -w)
endif()
spectrae_optimize_debug(spectrae_miniz)

add_library(spectrae_adapter_preset_manifest STATIC
  src/archive_reader.cpp
  src/combined_preset_repository.cpp
  src/file_io.cpp
  src/import_validation.cpp
  src/imported_manifest.cpp
  src/preset_export.cpp
  src/preset_import.cpp
  src/preset_manifest_repository.cpp
  src/sha256.cpp
)
if(NOT WIN32)
  target_sources(spectrae_adapter_preset_manifest PRIVATE src/fd_io.cpp)
endif()

target_include_directories(spectrae_adapter_preset_manifest PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(spectrae_adapter_preset_manifest
  PUBLIC spectrae_ports
  PRIVATE spectrae_miniz spectrae_warnings
)
