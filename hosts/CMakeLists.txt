# Each host always builds its SDL-free library for the unit tests, and its program only with
# SPECTRAE_BUILD_DESKTOP or SPECTRAE_BUILD_ANDROID.
add_subdirectory(desktop)
add_subdirectory(android)
