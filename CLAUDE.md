# AutoRemix — Claude Code Context

## Project
Native JUCE 8 audio plugin (VST3 / AU / LV2 / Standalone), C++20. Stem separation
(algorithmic IIR split or Demucs via ONNX Runtime), remix styles driven by JSON
presets, and two-track mashups. All processing runs inside the plugin: no Python,
no IPC, no child processes.
AGPL-3.0-or-later (JUCE 8 under AGPLv3). Build: CMake + Ninja.

## Architecture
- plugin/include/dsp/ → header-only DSP, no UI:
  - separators: NativeAlgorithmicSeparator, NativeDemucsSeparator (+ OrtLoader, ModelDownloader: htdemucs_fp16.onnx from the v5.0.0-models release, SHA-pinned)
  - engines: NativeRemixEngines (C&S, slowed+reverb, DnB), NativeEffectChainEngine + NativeEffectOps (preset op chains), NativeStructuredRemixEngine (slots by label / cue anchors), NativeMashupEngine (overlay, A→B transition: NativeTransitionRender over NativeTransitions, arrangements: NativeArrangementRender over NativeArrangements)
  - analysis: NativeTrackAnalysis (TrackAnalysis result, stage 1 mix / stage 2 stems, JSON) over NativeAnalysis (tempo, beats, onsets), NativeRhythm (bar 1, meter, phrases), NativeHarmony (HPSS, tuning, key, wheel), NativeLoudness (R128), NativeTimbre (per-bar curves), NativeStructure (sections, labels, groups); NativeCompatibility (pair score + reasons, key shift, tempo ratio, roles, gain), NativeSuggestions (seven ranked suggestion types with the settings Apply writes); NativeCueReader / NativeCueSidecar
  - output: NativeOutputStage (true-peak ceiling, −1 dBTP; ops never clamp at ±1), NativeWavWriter (24/16-bit with TPDF dither or 32-bit float; cue/labl, acid tempo + root, bext); jobs write every render through io::write_render; NativeRenderTape (decisions of the mix render replayed by solo stem renders, additive generators gated) + NativeStemBundle (equal-length stem folder) for export_remix_stems / export_mashup_stems
  - support: TimePitchStretcher (RubberBand; R2 by default, R3 inside a stretch::Scope, which jobs open for final renders and stem exports), NativeResample (Kaiser sinc, ~100 dB), NativeStemMix, NativeRandom, NativeSampleEngine/Library, NativePresetLoaders/Types
- plugin/include/jobs/ → JobRunner (background jobs, cancel tokens) + NativeJobs (separate / remix / mashup jobs)
- plugin/include/audio/ClipPlayer.h → preview playback on the audio thread
- plugin/include/session/ → SessionState, StemCache, AnalysisCache (analysis.json by SHA-256), TempCleanup
- plugin/include/Screen*.h → editor screens (Empty / Separating / StemsReady / ModeParams / Render / Mashup)
- plugin/src/ → AutoRemixProcessor, AutoRemixEditor, legacy registry stubs (separators/, engines/)
- sidecar/server/presets/, sidecar/server/mashup_presets/ → built-in preset JSON, embedded at build time (AutoRemixPresetsData); schema.json. The Python code in sidecar/ is the retired v3 prototype, kept for reference.

## Build
```
cmake --preset debug && cmake --build --preset debug     # also: release, asan, tsan
```
ONNX Runtime is fetched pre-built and copied into every plugin format with a
relative RUNPATH (plugin/CMakeLists.txt, autoremix_bundle_ort). Release zips:
tools/package.sh / package.ps1, checked by tools/verify_bundle.sh.

## Tests
- autoremix_tests: pure DSP (does not link the plugin target)
- autoremix_plugin_tests: links the AutoRemix shared code (jobs, editor, processor)
- `ctest --preset debug|asan|tsan`; TSan binaries need `setarch x86_64 -R`; editor tests need a display (`xvfb-run -a`)
- See TESTING.md

## Key types
- PluginTypes.h: RemixParams, MashupParams, MashupResult, PresetInfo, FileAnalysis
- dsp/NativePresetTypes.h: NativeRemixPreset (engine, effect chain, StructureConfig), NativeMashupPreset
- dsp/NativeAlgorithmicSeparator.h: separators::NativeStems (vocals / drums / bass / other buffers)
- dsp/NativeTrackAnalysis.h: TrackAnalysis (kAnalysisVersion; bump it when the analysis changes so cached JSON is redone); engines read its SongStructure view (to_song_structure)

## Conventions
- C++: explicit std::, snake_case files for DSP headers, PascalCase classes, JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR
- DSP headers are header-only and UI-free; heavy work runs in JobRunner jobs, never on the message or audio thread
- Errors: never throw across the plugin boundary; return juce::Result or an error string
- Naming rule: no commercial product, company or artist names in code, identifiers or docs (licence attributions in THIRD_PARTY_NOTICES.md excepted; the genre names "Chop & Screw" and "Nightcore" stay)
- New bugs get a failing Catch2 test first

## Current phase: see .paul/STATE.md
## Codebase graph: see graphify-out/GRAPH_REPORT.md (after /graphify .)
