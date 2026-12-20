juce_add_binary_data(AutoRemixFonts SOURCES
    ../assets/fonts/Inter-Regular.otf
    ../assets/fonts/Inter-SemiBold.otf
    ../assets/fonts/Inter-Bold.otf
    ../assets/fonts/SpaceGrotesk-Regular.ttf
    ../assets/fonts/SpaceGrotesk-Medium.ttf
    ../assets/fonts/JetBrainsMono-Regular.ttf
    ../assets/fonts/JetBrainsMono-Medium.ttf
)
set_target_properties(AutoRemixFonts PROPERTIES POSITION_INDEPENDENT_CODE ON)

juce_add_binary_data(AutoRemixPresetsData
    NAMESPACE   PresetData
    HEADER_NAME AutoRemixPresetsData.h
    SOURCES
    ../sidecar/server/presets/chopped_screwed.json
    ../sidecar/server/presets/slowed_reverb.json
    ../sidecar/server/presets/drum_and_bass.json
    ../sidecar/server/presets/trap_stutter.json
    ../sidecar/server/presets/onset_drill.json
    ../sidecar/server/presets/structural_loop.json
    ../sidecar/server/presets/phonk.json
    ../sidecar/server/presets/jersey_club.json
    ../sidecar/server/presets/nightcore.json
    ../sidecar/server/presets/trap_banger_structured.json
    ../sidecar/server/presets/lo_fi_banger.json
    ../sidecar/server/presets/trap_banger_with_samples.json
    ../sidecar/server/presets/tape_dream.json
    ../sidecar/server/presets/bitcrush_bounce.json
    ../sidecar/server/presets/dub_wise.json
    ../sidecar/server/presets/festival_lift_structured.json
    ../sidecar/server/mashup_presets/vocal_acapella.json
    ../sidecar/server/mashup_presets/drum_swap.json
    ../sidecar/server/mashup_presets/slowed_mashup.json
    ../sidecar/server/mashup_presets/nightcore_mashup.json
    ../sidecar/server/mashup_presets/dub_echo.json
    ../sidecar/server/mashup_presets/instrumental_layer.json
    ../sidecar/server/mashup_presets/bass_swap.json
    ../sidecar/server/mashup_presets/frankenstein.json
)
set_target_properties(AutoRemixPresetsData PROPERTIES POSITION_INDEPENDENT_CODE ON)

juce_add_plugin(AutoRemix
  COMPANY_NAME "LAViD-UFPB"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  PLUGIN_MANUFACTURER_CODE Lavd
  PLUGIN_CODE Armx
  FORMATS VST3 AU LV2 Standalone
  LV2URI "https://github.com/dobidu/autoremix"
  PRODUCT_NAME "AutoRemix"
  NEEDS_CURL TRUE   # model download via juce::URL; system libcurl on Linux
)

target_sources(AutoRemix PRIVATE
  src/AutoRemixProcessor.cpp
  src/AutoRemixEditor.cpp
  src/separators/AlgorithmicSeparator.cpp
  src/engines/ChoppedAndScrewedEngine.cpp
  src/engines/SlowedReverbEngine.cpp
  src/engines/DrumAndBassEngine.cpp
)

target_include_directories(AutoRemix PRIVATE
  include
  ${CMAKE_SOURCE_DIR}/submodules/JUCE/modules
)

target_compile_definitions(AutoRemix PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_USE_MP3AUDIOFORMAT=1
  $<$<PLATFORM_ID:Windows>:NOMINMAX WIN32_LEAN_AND_MEAN>
  $<$<BOOL:${AUTOREMIX_GPU}>:AUTOREMIX_GPU=1>
  $<$<AND:$<BOOL:${AUTOREMIX_GPU}>,$<PLATFORM_ID:Darwin>>:AUTOREMIX_COREML=1>
)

target_link_libraries(AutoRemix PRIVATE
  AutoRemixFonts
  AutoRemixPresetsData
  juce::juce_audio_utils
  juce::juce_audio_processors
  juce::juce_gui_extra
  juce::juce_dsp
  juce::juce_cryptography
  nlohmann_json::nlohmann_json
  rubberband
  onnxruntime
  juce::juce_recommended_config_flags
  juce::juce_recommended_lto_flags
  juce::juce_recommended_warning_flags
)

# ── ONNX Runtime inside every plugin format (34.5-07, R-29) ─────────────────
# Each format gets its own copy of the ORT shared libraries next to its
# binary, and finds them by a relative path only, so a release zip loads on a
# machine without the build tree:
#   Linux    RUNPATH $ORIGIN
#   macOS    @loader_path/../Frameworks (bundles) or @loader_path (LV2)
#   Windows  onnxruntime.dll delay-loaded and loaded by full path from the
#            plugin's folder (OrtLoader.h)
# The copy runs PRE_LINK: the LV2 helper executes the LV2 binary right after
# linking, so ORT must already sit next to it.
if(WIN32)
  file(GLOB _ort_libs "${ORT_LIB_DIR}/*.dll")
elseif(APPLE)
  # Only the versioned file: its install name (@rpath/libonnxruntime.<ver>.dylib)
  # is what the plugin binary references; the unversioned name is a symlink.
  set(_ort_libs "${ORT_LIB_DIR}/libonnxruntime.${ORT_VERSION}.dylib")
else()
  # The binary NEEDs the SONAME (libonnxruntime.so.1); providers are dlopen'ed.
  file(GLOB _ort_libs "${ORT_LIB_DIR}/libonnxruntime_providers_*.so")
endif()

function(autoremix_bundle_ort fmt_target _kind)
  if(NOT TARGET ${fmt_target})
    return()
  endif()

  if(APPLE AND NOT _kind STREQUAL "LV2")
    set(_dest "$<TARGET_FILE_DIR:${fmt_target}>/../Frameworks")
    set(_rpath "@loader_path/../Frameworks")
  elseif(APPLE)
    set(_dest "$<TARGET_FILE_DIR:${fmt_target}>")
    set(_rpath "@loader_path")
  else()
    set(_dest "$<TARGET_FILE_DIR:${fmt_target}>")
    set(_rpath "$ORIGIN")
  endif()

  add_custom_command(TARGET ${fmt_target} PRE_LINK
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_dest}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_ort_libs} "${_dest}"
    COMMENT "Bundling ONNX Runtime into ${fmt_target}"
    VERBATIM)
  if(NOT WIN32 AND NOT APPLE)
    # Copy the real file under its SONAME (no symlinks inside release zips).
    add_custom_command(TARGET ${fmt_target} PRE_LINK
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ORT_LIB_DIR}/libonnxruntime.so.${ORT_VERSION}" "${_dest}/libonnxruntime.so.1"
      VERBATIM)
  endif()

  if(WIN32)
    target_link_options(${fmt_target} PRIVATE "/DELAYLOAD:onnxruntime.dll")
    target_link_libraries(${fmt_target} PRIVATE delayimp)
  else()
    # Only the relative path: no absolute build directory in the binary.
    set_target_properties(${fmt_target} PROPERTIES
      BUILD_WITH_INSTALL_RPATH ON
      INSTALL_RPATH "${_rpath}")
    if(NOT APPLE)
      target_link_options(${fmt_target} PRIVATE "LINKER:--enable-new-dtags")
    endif()
  endif()

  if(APPLE AND NOT _kind STREQUAL "LV2")
    # Copying a dylib into a signed bundle invalidates the ad-hoc signature.
    add_custom_command(TARGET ${fmt_target} POST_BUILD
      COMMAND codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:${fmt_target}>"
      VERBATIM)
  endif()
endfunction()

foreach(_fmt VST3 AU LV2 Standalone)
  autoremix_bundle_ort(AutoRemix_${_fmt} ${_fmt})
endforeach()
