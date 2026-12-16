# The desktop directory always builds its SDL-free control library, which the Android host and the
# unit tests reuse; it adds the SDL3 executable only with SPECTRAE_BUILD_DESKTOP.
add_subdirectory(desktop)
add_subdirectory(android)
