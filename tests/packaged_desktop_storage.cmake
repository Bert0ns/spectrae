file(REMOVE_RECURSE "${ROOT}")
set(pack "${ROOT}/program/presets")
set(user "${ROOT}/data/Spectrae/Spectrae")
set(temp "${ROOT}/temp")
set(ENV{TMPDIR} "${temp}")
set(ENV{XDG_DATA_HOME} "${ROOT}/data")
file(MAKE_DIRECTORY "${pack}" "${temp}")
file(COPY "${EXE}" DESTINATION "${ROOT}/program")
file(COPY "${PRESET}" DESTINATION "${pack}")
get_filename_component(exe_name "${EXE}" NAME)
set(exe "${ROOT}/program/${exe_name}")
file(WRITE "${pack}/manifest.json"
  [=[{"presets":[{"id":"beat","path":"spectrae_beat_flash.milk","tier":"tv-safe"}]}]=])

foreach(dir IN ITEMS "${pack}" "${user}")
  file(MAKE_DIRECTORY "${dir}/imported")
  file(WRITE "${dir}/imported/manifest.json" "{\"presets\":[]}")
  file(WRITE "${dir}/settings.json" "{\"version\":1}")
  file(WRITE "${dir}/preferences.json" "{\"preferences\":{}}")
endforeach()

function(data_snapshot out)
  set(snapshot)
  foreach(dir IN ITEMS "${pack}" "${user}")
    file(GLOB_RECURSE files LIST_DIRECTORIES true "${dir}/*")
    foreach(file IN LISTS files)
      list(APPEND snapshot "${file}")
      if(NOT IS_DIRECTORY "${file}")
        file(SHA256 "${file}" hash)
        list(APPEND snapshot "${hash}")
      endif()
    endforeach()
  endforeach()
  set("${out}" "${snapshot}" PARENT_SCOPE)
endfunction()

data_snapshot(before)
execute_process(
  COMMAND "${exe}" --selftest --engine projectm --frames 30
    --out "${ROOT}/report.json" --import "${PRESET}"
  WORKING_DIRECTORY "${ROOT}"
  OUTPUT_VARIABLE selftest_output
  COMMAND_ERROR_IS_FATAL ANY
)
if(NOT selftest_output MATCHES "Added 1 visual")
  message(SEND_ERROR "Packaged selftest did not import the visual: ${selftest_output}")
endif()
data_snapshot(after_selftest)
if(NOT before STREQUAL after_selftest)
  message(SEND_ERROR "Packaged selftest changed user data")
endif()
file(GLOB temp_contents "${temp}/*")
if(temp_contents)
  message(SEND_ERROR "Packaged selftest left temporary imports behind")
endif()

# SDL cannot create a preference folder under a regular file.
set(ENV{XDG_DATA_HOME} "${ROOT}/blocked")
file(WRITE "${ROOT}/blocked" "")
execute_process(
  COMMAND "${exe}" --engine none --frames 1 --audio synthetic --import "${PRESET}"
  WORKING_DIRECTORY "${ROOT}"
  ERROR_VARIABLE errors
  COMMAND_ERROR_IS_FATAL ANY
)
if(NOT errors MATCHES "SDL_GetPrefPath")
  message(SEND_ERROR "Startup did not report the SDL preference path error: ${errors}")
endif()
data_snapshot(after_startup)
if(NOT before STREQUAL after_startup)
  message(SEND_ERROR "Startup with an unavailable preference path changed user data")
endif()
