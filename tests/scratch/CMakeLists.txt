add_executable(demucs_smoke demucs_smoke.cpp)

target_include_directories(demucs_smoke PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)

target_link_libraries(demucs_smoke PRIVATE
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)

target_compile_features(demucs_smoke PRIVATE cxx_std_20)

target_compile_definitions(demucs_smoke PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=0
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

add_executable(preset_smoke preset_smoke.cpp)

target_include_directories(preset_smoke PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)

target_link_libraries(preset_smoke PRIVATE
  AutoRemixPresetsData
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)

target_compile_features(preset_smoke PRIVATE cxx_std_20)

target_compile_definitions(preset_smoke PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=0
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# Listening check for the rhythm analysis (plan 35-02). Not a test.
add_executable(beat_overlay beat_overlay.cpp)
target_include_directories(beat_overlay PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(beat_overlay PRIVATE
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(beat_overlay PRIVATE cxx_std_20)
target_compile_definitions(beat_overlay PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# Key accuracy on real music (plan 35-03). Not a test.
add_executable(key_eval key_eval.cpp)
target_include_directories(key_eval PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(key_eval PRIVATE
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(key_eval PRIVATE cxx_std_20)
target_compile_definitions(key_eval PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# Section check on real music (plan 35-04). Not a test.
add_executable(section_overlay section_overlay.cpp)
target_include_directories(section_overlay PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(section_overlay PRIVATE
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(section_overlay PRIVATE cxx_std_20)
target_compile_definitions(section_overlay PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# Compatibility of track pairs on real music (plan 36-01). Not a test.
add_executable(pair_report pair_report.cpp)
target_include_directories(pair_report PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(pair_report PRIVATE
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(pair_report PRIVATE cxx_std_20)
target_compile_definitions(pair_report PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# A->B transition renders on real music (plan 36-02). Not a test.
add_executable(transition_render transition_render.cpp)
target_include_directories(transition_render PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(transition_render PRIVATE
  nlohmann_json::nlohmann_json
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(transition_render PRIVATE cxx_std_20)
target_compile_definitions(transition_render PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)

# Plan 37-04: fp32 vs fp16-weights Demucs on real music.
add_executable(demucs_compare demucs_compare.cpp)
target_include_directories(demucs_compare PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin/include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)
target_link_libraries(demucs_compare PRIVATE
  juce::juce_audio_basics
  juce::juce_audio_formats
  juce::juce_core
  juce::juce_dsp
  juce::juce_events
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags
)
target_compile_features(demucs_compare PRIVATE cxx_std_20)
target_compile_definitions(demucs_compare PRIVATE
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_CURL=0
  JUCE_WEB_BROWSER=0
  JUCE_STANDALONE_APPLICATION=1
)
