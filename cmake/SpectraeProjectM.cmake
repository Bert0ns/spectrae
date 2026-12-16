# Sets <out_var> to TRUE when <projectm_dir> holds a checkout libprojectM can build from: its own
# CMakeLists.txt plus the vendored projectm-eval submodule, which a non-recursive
# `git submodule update` leaves empty.
function(spectrae_projectm_sources_present projectm_dir out_var)
  if(EXISTS "${projectm_dir}/CMakeLists.txt"
     AND EXISTS "${projectm_dir}/vendor/projectm-eval/CMakeLists.txt")
    set(${out_var} TRUE PARENT_SCOPE)
  else()
    set(${out_var} FALSE PARENT_SCOPE)
  endif()
endfunction()

# Windows finds DLLs next to the executable, so copies projectM-4.dll there after <target> links.
# LINK_DEPENDS relinks (and so copies again) when only the DLL changed. No-op elsewhere: ELF
# binaries in the build tree have an rpath.
function(spectrae_bundle_projectm_dll target)
  if(WIN32 AND SPECTRAE_ENABLE_PROJECTM)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:projectM>")
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
              "$<TARGET_FILE:projectM>" "$<TARGET_FILE_DIR:${target}>"
      VERBATIM
    )
  endif()
endfunction()
