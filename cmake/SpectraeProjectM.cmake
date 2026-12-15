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
