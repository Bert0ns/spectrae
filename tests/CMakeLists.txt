add_executable(spectrae_unit_tests
  unit/test_smoke.cpp
  unit/test_clock_rng.cpp
  unit/test_ring_buffer.cpp
  unit/test_audio_features.cpp
  unit/test_bass_shelf.cpp
  unit/test_catalog_scheduler.cpp
  unit/test_step_pacer.cpp
  unit/test_wav.cpp
  unit/test_frame_pacer.cpp
  unit/test_governor.cpp
  unit/test_session_director.cpp
  unit/test_user_library.cpp
  unit/test_json.cpp
  unit/test_texture_references.cpp
  unit/test_preset_import_export.cpp
  unit/test_preset_manifest.cpp
  unit/test_ui_draw_list.cpp
  unit/test_ui_language.cpp
  unit/test_ui_layout.cpp
  unit/test_ui_scroll.cpp
  unit/test_ui_text.cpp
  unit/test_triage_classifier.cpp
  unit/test_triage_flash.cpp
  unit/test_triage_thumbnail.cpp
  unit/test_android_audio_source.cpp
  unit/test_published_audio_source.cpp
)

target_include_directories(spectrae_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(spectrae_unit_tests PRIVATE
  SPECTRAE_PACK_MANIFEST="${PROJECT_SOURCE_DIR}/hosts/android/app/src/main/assets/presets/manifest.json"
  SPECTRAE_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden/ui"
  SPECTRAE_UI_FONT_DIR="${PROJECT_SOURCE_DIR}/assets/fonts"
)
# test_ui_text.cpp checks ui/'s cached metrics against stb_truetype, whose code spectrae_ui has.
target_include_directories(spectrae_unit_tests SYSTEM PRIVATE "${stb_truetype_SOURCE_DIR}")

target_link_libraries(spectrae_unit_tests PRIVATE
  spectrae_warnings
  spectrae_core
  spectrae_ports
  spectrae_app
  spectrae_adapter_preset_manifest
  spectrae_miniz
  spectrae_audio_android
  spectrae_ui
  spectrae_triage_lib
  Catch2::Catch2WithMain
)
if(TARGET spectrae_audio_pulse)
  target_sources(spectrae_unit_tests PRIVATE unit/test_pulse_audio_source.cpp)
  target_link_libraries(spectrae_unit_tests PRIVATE spectrae_audio_pulse)
endif()
if(TARGET spectrae_audio_wasapi)
  target_sources(spectrae_unit_tests PRIVATE unit/test_wasapi_audio_source.cpp)
  target_link_libraries(spectrae_unit_tests PRIVATE spectrae_audio_wasapi)
endif()

if(TARGET spectrae_desktop_lib)
  target_sources(spectrae_unit_tests PRIVATE
    unit/test_background_images.cpp
    unit/test_controller.cpp
    unit/test_engine_stack.cpp
    unit/test_engine_switch.cpp
    unit/test_message_queue.cpp
    unit/test_motion_model.cpp
    unit/test_pending_dialogs.cpp
    unit/test_playback_projection.cpp
    unit/test_preferences_keeper.cpp
    unit/test_scroll_model.cpp
    unit/test_settings_keeper.cpp
    unit/test_user_data.cpp
    unit/test_visual_recovery.cpp
    unit/test_visual_transfers.cpp
  )
  target_link_libraries(spectrae_unit_tests PRIVATE spectrae_desktop_lib spectrae_shell)
endif()
if(TARGET spectrae_android_lib)
  target_sources(spectrae_unit_tests PRIVATE
    unit/test_about.cpp
    unit/test_android_accessibility.cpp
    unit/test_android_pack_extractor.cpp
    unit/test_android_selftest.cpp
    unit/test_android_touch_input.cpp
    unit/test_android_tv_input.cpp
  )
  target_link_libraries(spectrae_unit_tests PRIVATE spectrae_android_lib spectrae_build_version)
  target_compile_definitions(spectrae_unit_tests PRIVATE
    SPECTRAE_LICENSE_DIR="${PROJECT_SOURCE_DIR}/hosts/android/app/src/main/assets/licenses"
  )
endif()

add_executable(spectrae_contract_tests
  contract/test_fakes_contract.cpp
  contract/test_audio_android_contract.cpp
  contract/test_settings_store_contract.cpp
)

target_link_libraries(spectrae_contract_tests PRIVATE
  spectrae_warnings
  spectrae_core
  spectrae_ports
  spectrae_adapter_settings_json
  spectrae_audio_android
  Catch2::Catch2WithMain
)
if(TARGET spectrae_audio_pulse)
  target_sources(spectrae_contract_tests PRIVATE contract/test_audio_pulse_contract.cpp)
  target_link_libraries(spectrae_contract_tests PRIVATE spectrae_audio_pulse)
endif()
if(TARGET spectrae_audio_wasapi)
  target_sources(spectrae_contract_tests PRIVATE contract/test_audio_wasapi_contract.cpp)
  target_link_libraries(spectrae_contract_tests PRIVATE spectrae_audio_wasapi)
endif()

if(TARGET spectrae_media_windows)
  target_sources(spectrae_contract_tests PRIVATE contract/test_media_windows_contract.cpp)
  target_link_libraries(spectrae_contract_tests PRIVATE spectrae_media_windows)
endif()

include(Catch)
catch_discover_tests(spectrae_unit_tests)
catch_discover_tests(spectrae_contract_tests)

# Rendering tests. The PNG and image tests build everywhere; the GPU tests need headless EGL and
# force Mesa's llvmpipe so pixels are identical on every machine.
add_executable(spectrae_render_tests
  unit/test_image_png.cpp
  unit/test_react_analysis.cpp
)
target_link_libraries(spectrae_render_tests PRIVATE
  spectrae_warnings
  spectrae_adapter_render_gl
  spectrae_react_lib
  spectrae_miniz
  Catch2::Catch2WithMain
)
spectrae_optimize_debug(spectrae_render_tests)
if(SPECTRAE_HAS_GL)
  target_sources(spectrae_render_tests PRIVATE unit/test_gl_api.cpp)
  target_link_libraries(spectrae_render_tests PRIVATE spectrae_gl_api)
endif()
if(SPECTRAE_ENABLE_HEADLESS_EGL)
  target_sources(spectrae_render_tests PRIVATE
    unit/test_gl_overlay_renderer.cpp
    unit/test_headless_render.cpp
    unit/test_thumbnail_capturer.cpp
  )
  target_include_directories(spectrae_render_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(spectrae_render_tests PRIVATE
    spectrae_adapter_engine_native
    spectrae_shell
    spectrae_shell_gl
    spectrae_triage_lib
  )
endif()
# Two rasterizer threads per test: by default each test starts one per core, and CTest already runs
# one test per core.
catch_discover_tests(spectrae_render_tests
  PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_LOG_LEVEL=fatal;LP_NUM_THREADS=2"
)

# libprojectM tests render real .milk fixtures on llvmpipe (on Windows, on the GPU through the
# desktop host's GlWindow, skipping where there is none); a separate binary keeps the LGPL shared
# library out of the other test executables.
if(SPECTRAE_ENABLE_PROJECTM AND (SPECTRAE_ENABLE_HEADLESS_EGL OR TARGET SDL3::SDL3-static))
  add_executable(spectrae_projectm_tests unit/test_projectm_engine.cpp)
  target_compile_definitions(spectrae_projectm_tests PRIVATE
    SPECTRAE_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/fixtures"
  )
  target_include_directories(spectrae_projectm_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(spectrae_projectm_tests PRIVATE
    spectrae_warnings
    spectrae_adapter_engine_projectm
    spectrae_adapter_render_gl
    Catch2::Catch2WithMain
  )
  if(WIN32)
    target_sources(spectrae_projectm_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/hosts/desktop/src/gl_window.cpp"
    )
    target_include_directories(spectrae_projectm_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/hosts/desktop/src"
    )
    target_link_libraries(spectrae_projectm_tests PRIVATE spectrae_gl_api SDL3::SDL3-static)
  endif()
  spectrae_bundle_projectm_dll(spectrae_projectm_tests)
  # One variable only: Catch.cmake splits a list here, which breaks the SKIP_RETURN_CODE it appends.
  catch_discover_tests(spectrae_projectm_tests
    PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1"
  )
endif()

# Proves the desktop executable launches and passes its headless selftest (GL on llvmpipe on
# Linux; on Windows the GPU driver, or the software overlay path on runners without one).
if(TARGET spectrae_desktop)
  add_test(NAME desktop_selftest
    COMMAND spectrae_desktop --selftest --frames 30
            --out "${CMAKE_BINARY_DIR}/desktop_selftest_ctest.json"
  )
  set_tests_properties(desktop_selftest PROPERTIES
    ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_LOG_LEVEL=fatal;LP_NUM_THREADS=0"
    TIMEOUT 120
  )
endif()

if(TARGET spectrae_desktop AND SPECTRAE_ENABLE_HEADLESS_EGL AND SPECTRAE_ENABLE_PROJECTM
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_test(NAME packaged_desktop_storage
    COMMAND "${CMAKE_COMMAND}"
      "-DEXE=$<TARGET_FILE:spectrae_desktop>"
      "-DPRESET=${PROJECT_SOURCE_DIR}/fixtures/presets/spectrae_beat_flash.milk"
      "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/packaged_desktop_storage"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/packaged_desktop_storage.cmake"
  )
  set_tests_properties(packaged_desktop_storage PROPERTIES
    ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_LOG_LEVEL=fatal;LP_NUM_THREADS=0;SDL_VIDEODRIVER=dummy"
    TIMEOUT 120
  )
endif()
