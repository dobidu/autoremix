# Testing AutoRemix

## 1. Automated suite

Catch2 v3, run through CMake presets. Each preset builds into `build-<preset>/`.

```bash
cmake --preset debug && cmake --build --preset debug && ctest --preset debug

# AddressSanitizer + UBSan
cmake --preset asan && cmake --build --preset asan --target autoremix_tests autoremix_plugin_tests
ctest --preset asan

# ThreadSanitizer (Linux): binaries must run with ASLR reduced
cmake --preset tsan && setarch x86_64 -R cmake --build --preset tsan
ctest --preset tsan          # the preset already wraps each test in setarch -R
```

- `autoremix_tests`: DSP and analysis on synthetic signals (`tests/support/SignalFactory.h`);
  `[output]` covers the output stage, dither and WAV markers (plan 37-01); `[stems]` the render
  tape, the fx pass and the stem bundle writer (plan 37-02); `[TS-01]` the stretch quality scope
  (R3 in final renders, R2 elsewhere) and `[EX-04]` the resampler's ~100 dB measure (plan 37-03).
- `autoremix_plugin_tests`: processor, editor lifetime, background jobs, model download.
- Editor tests need a display. On a headless Linux machine, prefix with `xvfb-run -a`.
- `R-17` (lock-free `processBlock`) is skipped by design; it is a manual check.
- New bugs get a failing test first, committed before the fix.

Scratch tools (not run by ctest):

```bash
./build-debug/tests/scratch/preset_smoke                      # every built-in preset renders
./build-debug/tests/scratch/demucs_smoke in.wav htdemucs.onnx # real Demucs on a 44.1 kHz WAV
# Listening check for beats and bar 1: <out>/<name>_stage1.wav and _stage2.wav, the
# first 120 s with a click on every beat and a high click on bar 1 ("-" skips Demucs)
./build-release/tests/scratch/beat_overlay out_dir htdemucs.onnx song1.flac song2.mp3 ...
# Key accuracy against reference keys (MIREX weighted score per estimator variant).
# list.tsv: "<audio path>\t<key>" per line; key as "Am"/"F#" or wheel notation "8A".
# With a model, the first N files are also scored on vocals + other + bass stems
# (cached as WAV next to list.tsv). --time prints the stage-1 analysis cost.
./build-release/tests/scratch/key_eval list.tsv [htdemucs.onnx N]
./build-release/tests/scratch/key_eval --time song.flac
# Listening check for sections: <out>/<name>_sections.wav (the song with a short tone
# at each section start, pitched by label) and the section table for stage 1 and, with
# a model, stage 2 (Demucs stems cached in <out>/<name>_stems/).
./build-release/tests/scratch/section_overlay out_dir song.flac [htdemucs.onnx]
# Tempo, confidence, onset skew and active-frame share per file of a list.
./build-release/tests/scratch/section_overlay --tempo list.tsv
# Stage-1 section labels of the first N files (default 25) with and without the
# quieter-first-chorus rule, and the sections it changes.
./build-release/tests/scratch/section_overlay --labels list.tsv [N]
# Compatibility of track pairs: score, the five terms with their reasons, key shift,
# tempo ratio, roles and gain for B. list.tsv: "<A path>\t<B path>" per line; stage-1
# analyses are cached as JSON in out_dir.
./build-release/tests/scratch/pair_report out_dir list.tsv
# A->B transitions on real music: one WAV per transition type (+ crossfade with a riser)
# in out_dir; Demucs stems cached in out_dir/<name>_stems/ (algorithmic split without a
# model); --auto switches on the auto tempo ratio, key shift and gain. --arr writes the
# arrangements instead (phrase lock, drum swap, vocal over instrumental both ways,
# half-time, breakdown-to-drop); a template that does not fit reports why. --suggest prints
# every suggestion with its reasons and renders the top three plus a preview of the first.
./build-release/tests/scratch/transition_render out_dir a.flac b.flac [htdemucs.onnx] [--auto] [--arr] [--suggest]
```

## 2. Release bundle check

A release zip must load on a machine that never saw the build tree.

```bash
cmake --preset release && cmake --build --preset release
tools/package.sh linux build-release/plugin/AutoRemix_artefacts/Release dev /tmp/ar-dist
mkdir -p /tmp/ar-clean && unzip -q /tmp/ar-dist/AutoRemix-linux-dev.zip -d /tmp/ar-clean
tools/verify_bundle.sh /tmp/ar-clean/AutoRemix-linux "$PWD"
xvfb-run -a pluginval --strictness-level 5 --validate /tmp/ar-clean/AutoRemix-linux/AutoRemix.vst3
```

CI runs this on every push (Linux). The Release workflow runs the same checks on
Linux, macOS and Windows; start it by hand with
`gh workflow run release.yml --ref main` (no tag, so nothing is published).

## 3. Manual pass in a host

Before a release, in any VST3 host on each platform:

- [ ] The plugin scans and opens; the editor shows the drop zone.
- [ ] Load a WAV and an MP3; the analysis line shows BPM and key.
- [ ] Prepare Stems with the algorithmic separator, then with Demucs (first run downloads the model; the status dot turns green).
- [ ] Solo and mute each stem; previews play in the host's output.
- [ ] Render one style of each kind (simple, op chain, structured); the result plays and drags into the host.
- [ ] Mashup two files with different sample rates; the result keeps the pitch.
- [ ] Drag a structured remix and a transition into the host: the WAV's markers show on the timeline; a 16-bit render (export_format) plays.
- [ ] Export stems (post-FX) of a remix and of a mashup; drag the folder into the host: every file starts at 0 and has the same length; with the mix muted, the stems together sound like the mix. Cancel an export: no folder is left.
- [ ] Close and reopen the editor during a render; no crash, the render finishes.
- [ ] The track's own audio passes through while the plugin is inserted.
