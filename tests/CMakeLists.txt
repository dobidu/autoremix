# AutoRemix automated tests (Catch2 v3, BSL-1.0 — test-only, not shipped).
# Every source file is listed explicitly (project rule: no globbing).

add_executable(autoremix_tests
  test_main.cpp
  test_harness_sanity.cpp
  test_cue_reader.cpp
  test_preset_hardening.cpp
  test_job_runner.cpp
  test_clip_player.cpp
  test_analysis.cpp
  test_resample_mashup.cpp
  test_determinism_safety.cpp
  test_params.cpp
  test_session.cpp
  test_loudness.cpp
  test_track_analysis.cpp
  test_rhythm.cpp
  test_harmony.cpp
  test_timbre.cpp
  test_structure.cpp
  test_compatibility.cpp
  test_transitions.cpp
  test_arrangements.cpp
  test_suggestions.cpp
  test_output_stage.cpp
  test_stem_bundle.cpp
  test_stretch_quality.cpp
)

target_include_directories(autoremix_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/tests/support
)

target_link_libraries(autoremix_tests PRIVATE
  Catch2::Catch2
  AutoRemixPresetsData
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  juce::juce_graphics
  juce::juce_gui_basics
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)

target_compile_features(autoremix_tests PRIVATE cxx_std_20)

# Wall-clock limits in tests are multiplied by this (sanitizers are slower).
if(AUTOREMIX_SANITIZER STREQUAL "thread")
  target_compile_definitions(autoremix_tests PRIVATE AUTOREMIX_TEST_TIME_SCALE=8)
elseif(AUTOREMIX_SANITIZER STREQUAL "address")
  target_compile_definitions(autoremix_tests PRIVATE AUTOREMIX_TEST_TIME_SCALE=3)
endif()

# Tests compare synthetic signals bit-exactly on purpose.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(autoremix_tests PRIVATE -Wno-float-equal)
endif()

target_compile_definitions(autoremix_tests PRIVATE
  AUTOREMIX_PRESET_SOURCE_DIR="${CMAKE_SOURCE_DIR}/sidecar/server/presets"
  JUCE_STANDALONE_APPLICATION=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_MODAL_LOOPS_PERMITTED=1
)

# ThreadSanitizer on Linux kernels with high mmap ASLR entropy aborts with
# "unexpected memory mapping". Run the test binary (discovery + tests) with
# ASLR disabled instead of requiring a sysctl change on the host.
set(AUTOREMIX_SANITIZER "" CACHE STRING "Sanitizer the tree is built with (address|thread|empty)")
if(AUTOREMIX_SANITIZER STREQUAL "thread" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_program(AUTOREMIX_SETARCH setarch REQUIRED)
  set_property(TARGET autoremix_tests PROPERTY CROSSCOMPILING_EMULATOR
    "${AUTOREMIX_SETARCH};${CMAKE_SYSTEM_PROCESSOR};-R")
endif()

# Per-test limit. TSan runs 5-15x slower, and CI runners vary: the render
# matrix took 151 s locally but over 300 s on CI under TSan (34.5-09).
if(AUTOREMIX_SANITIZER STREQUAL "thread")
  set(AUTOREMIX_TEST_TIMEOUT 900)
else()
  set(AUTOREMIX_TEST_TIMEOUT 300)
endif()

include(Catch)
# PRE_TEST: discover at ctest time, not as a POST_BUILD step — avoids running
# sanitizer-instrumented binaries during the build and is faster on /mnt/e.
catch_discover_tests(autoremix_tests
  DISCOVERY_MODE PRE_TEST
  PROPERTIES TIMEOUT ${AUTOREMIX_TEST_TIMEOUT}
)

# ── Plugin-level tests ──────────────────────────────────────────────────────
# Links the plugin's shared-code static library (target AutoRemix), which
# already contains the compiled JUCE modules — do not link juce:: modules here
# again (duplicate symbols). Compile definitions and include directories are
# copied from the plugin target so JUCE config macros match exactly.
add_executable(autoremix_plugin_tests
  test_main.cpp
  support/AllocationCounter.cpp
  plugin/test_editor_lifetime.cpp
  plugin/test_processor_audio.cpp
  plugin/docs_screenshots.cpp
  plugin/test_job_sample_rate.cpp
  plugin/test_model_download.cpp
  plugin/test_apvts.cpp
  plugin/test_session_restore.cpp
  plugin/test_editor_flow.cpp
)

target_include_directories(autoremix_plugin_tests PRIVATE
  $<TARGET_PROPERTY:AutoRemix,INCLUDE_DIRECTORIES>
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/tests/support
)
target_compile_definitions(autoremix_plugin_tests PRIVATE
  $<TARGET_PROPERTY:AutoRemix,COMPILE_DEFINITIONS>
  AUTOREMIX_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_link_libraries(autoremix_plugin_tests PRIVATE
  Catch2::Catch2
  AutoRemix
)
target_compile_features(autoremix_plugin_tests PRIVATE cxx_std_20)
if(AUTOREMIX_SANITIZER STREQUAL "thread")
  target_compile_definitions(autoremix_plugin_tests PRIVATE AUTOREMIX_TEST_TIME_SCALE=8)
elseif(AUTOREMIX_SANITIZER STREQUAL "address")
  target_compile_definitions(autoremix_plugin_tests PRIVATE AUTOREMIX_TEST_TIME_SCALE=3)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(autoremix_plugin_tests PRIVATE -Wno-float-equal)
endif()
if(AUTOREMIX_SANITIZER STREQUAL "thread" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set_property(TARGET autoremix_plugin_tests PROPERTY CROSSCOMPILING_EMULATOR
    "${AUTOREMIX_SETARCH};${CMAKE_SYSTEM_PROCESSOR};-R")
endif()
catch_discover_tests(autoremix_plugin_tests
  DISCOVERY_MODE PRE_TEST
  PROPERTIES TIMEOUT ${AUTOREMIX_TEST_TIMEOUT}
)
