# AutoRemix

> Stem-based remix and mashup plugin: **VST3 · AU · LV2 · Standalone**.
> Native C++20 on JUCE 8. No Python. Each plugin bundle carries its own ONNX Runtime library.

[![CI](https://github.com/dobidu/autoremix/actions/workflows/ci.yml/badge.svg)](https://github.com/dobidu/autoremix/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/dobidu/autoremix)](https://github.com/dobidu/autoremix/releases)
[![License: AGPL-3.0-or-later](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue)](LICENSE)

Drop in a track. AutoRemix splits it into four stems (vocals, drums, bass, other), lets you
audition and balance them, then renders a remix in one of 16 styles: Chop & Screw, Slowed +
Reverb, Phonk, Jersey Club, structure-aware trap edits and more. Add a second track to build a
**mashup**: AutoRemix matches tempo and key for you.

![AutoRemix: remix rendered, comparing original and remix](docs/screenshots/07_render_done.png)

- **Two separators.** Instant algorithmic band-split, or the htdemucs neural network (ONNX Runtime) on CPU or GPU (CUDA, DirectML, CoreML).
- **16 remix styles, 8 mashup templates.** All are plain JSON, so you can write your own.
- **23 effect ops** you can chain per stem: chops (beat, onset, bar, energy-gated, structural), delays, reverbs, saturation, bitcrush, vinyl, sidechain, filter sweeps.
- **Structure-aware remixes.** Finds sections where the sound or the harmony changes, labels them (intro, verse, build, drop, breakdown, outro) and marks repeats, then rebuilds the arrangement bar by bar, and can drop your own risers and impacts at the drop.
- **Analysis built in.** BPM, beats that follow tempo drift, bar 1 and 3/4 vs 4/4, key (tuning-aware, from the sustained spectrum, with a position on the wheel of fifths), loudness (EBU R128: integrated, short-term, range, true peak), and per-bar curves: low/mid/high balance, percussive share, energy and vocal presence. Audio with no attacks (pads, a held chord) reports its tempo with low confidence.
- **Works in a DAW.** It passes your track's audio through and adds previews on top. Drag any stem from the plugin straight onto a DAW track.

> **Status.** Latest release: **v4.3.0**. `main` is moving toward **v5.0.0** (Creative DJ Suite).
> Phases 31–33 (song structure, effects expansion, samples) and the release audit are merged. The new
> [track analysis](#track-analysis) (tempo, bars, key, timbre curves, sections) is in progress.
> See [Known limitations](#known-limitations).

---

## Contents

- [Install](#install)
- [Walkthrough](#walkthrough)
- [Remix styles](#remix-styles)
- [Mashup templates](#mashup-templates)
- [Custom presets](#custom-presets)
- [Stem separators and GPU](#stem-separators-and-gpu)
- [Architecture](#architecture)
- [Build from source](#build-from-source)
- [Tests](#tests)
- [Known limitations](#known-limitations)
- [License](#license)

---

## Install

Download the zip for your platform from [Releases](https://github.com/dobidu/autoremix/releases):

| Platform | CPU build | GPU build |
|---|---|---|
| Linux x64 | `AutoRemix-linux-vX.Y.Z.zip` | `AutoRemix-linux-gpu-vX.Y.Z.zip` (CUDA 12 + cuDNN 9) |
| Windows x64 | `AutoRemix-windows-vX.Y.Z.zip` | `AutoRemix-windows-gpu-vX.Y.Z.zip` (DirectML, any DX12 GPU) |
| macOS (universal) | `AutoRemix-macos-vX.Y.Z.zip` | `AutoRemix-macos-gpu-vX.Y.Z.zip` (CoreML, Apple Silicon) |

Copy the plugin bundle to your plugin folder, or run the Standalone app directly:

| Format | Linux | macOS | Windows |
|---|---|---|---|
| VST3 | `~/.vst3/` | `~/Library/Audio/Plug-Ins/VST3/` | `C:\Program Files\Common Files\VST3\` |
| AU | n/a | `~/Library/Audio/Plug-Ins/Components/` | n/a |
| LV2 | `~/.lv2/` | `~/Library/Audio/Plug-Ins/LV2/` | `%APPDATA%\LV2\` |

Copy each bundle as a whole: the ONNX Runtime library inside it (`libonnxruntime.so.1`,
`libonnxruntime.dylib` or `onnxruntime.dll`) must stay next to the plugin binary. The Linux
Standalone is the `Standalone/` folder; keep its files together.

**Runtime requirements.** Linux: x86-64 with glibc 2.35 or newer (Ubuntu 22.04, Debian 12 or
later), ALSA, and `libcurl4` for the model download. macOS: 12 or newer. Windows: 10 or newer, x64.

The first time you pick **Demucs ML**, the plugin downloads the htdemucs model (about 186 MB; its weights are stored as 16-bit floats, and the stems match the full-precision model's to within -69 dB).
It checks the SHA-256 and caches the model. See [Stem separators and GPU](#stem-separators-and-gpu).

---

## Walkthrough

The window is 960 × 600. The header holds the **separator** selector and the **MODEL** status dot.
The footer is the status bar. The middle is one of six screens:

```mermaid
stateDiagram-v2
    direction LR
    [*] --> Empty
    Empty --> Separating: Prepare Stems
    Separating --> StemsReady: done
    Separating --> Empty: cancel / error
    StemsReady --> Separating: Separate again (other method)
    StemsReady --> ModeParams: Remix
    StemsReady --> Separating: Mashup (pick track B)
    Separating --> Mashup: track B done
    ModeParams --> Render: Render
    Mashup --> Render: Generate
    Render --> ModeParams: New Remix
    Render --> Mashup: New Mashup
    Render --> Empty: New File
    StemsReady --> Empty: Back
```

*The screenshots below come from the real editor running the real pipeline: Demucs separation,
a Phonk remix and a Vocal Acapella mashup of two 75-second music excerpts.
[`tests/plugin/docs_screenshots.cpp`](tests/plugin/docs_screenshots.cpp) regenerates them.
See [Tests](#tests).*

### 1. Load a file

Drag an audio file onto the window, or click **Load File**. Supported: WAV, AIFF, FLAC, MP3, OGG, and M4A on macOS and Windows (Linux has no system AAC decoder).

![Drop zone](docs/screenshots/01_drop.png)

AutoRemix analyses the file in the background. It shows the waveform, BPM and key;
a value it can't detect shows as `--`. **Prepare Stems >** turns on once the analysis is done.
Pick the separation method next to it (**Fast split (FFT)** or **Demucs ML (higher quality)**), then click it. The analysis also finds the beats, bar 1 and the meter
(3 or 4 beats per bar). After separation the analysis is refined from the stems: the key is measured again on the vocals, bass and other stems (drums left out), and vocal presence per bar comes from the vocal stem. Section labels are worked out again from the drums, bass and vocal stems. Bar 1 is also measured on the drums and bass stems and saved; bars still follow the mix.

![File loaded and analysed](docs/screenshots/02_loaded.png)

### 2. Separate

Separation runs on a background job and can be cancelled. The fast FFT split takes about a second.
Demucs on CPU takes roughly 30–120 s per track, and 3–10× less on a GPU build.
The **MODEL** dot shows the model state: green = cached, amber = downloading, blue = GPU active, red = missing or error.

![Separating with Demucs](docs/screenshots/03_separating.png)

### 3. Audition and balance stems

Each stem row has a waveform, **▶** play/stop, **M**ute, **S**olo and a gain slider from 0 to 2×.
Several stems can play at once. Click a waveform to seek.
**Drag a row** out of the window to drop that stem's WAV onto a DAW track or into a folder.
The header shows which method made the stems. To try the other one, pick it there and click
**Separate again**. Stems made before come from the cache at once, so you can switch back and forth;
cancelling keeps the stems you had.

![Stems ready, vocals playing](docs/screenshots/04_stems_ready.png)

From here, **Remix >** goes to a single-track remix and **Mashup >** opens track B.

### 4. Pick a style

Choose one of the [16 remix styles](#remix-styles). Each one sets defaults you can override.
Every control is a host parameter, so it can be automated and is saved with the project.
Ctrl+Z / Cmd+Z undoes a change (Shift for redo); picking a style is one undo step.

| Control | Range | Notes |
|---|---|---|
| Target BPM | 0.5–2 × detected BPM | Shown in BPM; starts at the style's tempo factor |
| Pitch | −12 to +12 semitones | |
| Reverb mix | 0–1 | Not used by Drum & Bass |
| Chop mode | Off · Fixed · Beat · Onset · Bar · Energy · Structural | Runs on the mixed result; Chop & Screw's Fixed mode is its own chop |
| Chop length | 0.25–8 beats | For Fixed and Beat modes |
| Bass boost | −12 to +12 dB | Drum & Bass and effect-chain styles |
| Drums tempo | 0.5–2 × | Drum & Bass only |

Controls a style does not use are greyed out. Stem gain, mute and solo (step 3) apply to
playback and to the render; solo wins over mute. On effect-chain styles the sliders adjust the
chain's own steps, so at the style's defaults the render is the style unchanged.
**Save as Preset** stores the current values as a new style in your
[modes folder](#custom-presets), based on the selected one.

![Mode and parameters with the Phonk style](docs/screenshots/05_mode_params.png)

### 5. Render and compare

**Render >** starts an offline render, which you can cancel.

![Rendering](docs/screenshots/06_rendering.png)

When it finishes, the original and the remix sit as two waveforms. **▶ Original** and **▶ Remix**
switch between them; click either waveform to seek. **Save** writes the WAV wherever you choose; the dialog proposes the rendered file's name
(`<song>_remix.wav`), and `.wav` is added when the name has no extension.
**New Remix** keeps your stems and goes back to the style screen.

Every render (remix, mashup, preview) ends the same way:

- **Peaks.** The true peak (4× oversampled) is held at −1 dBTP by a gain trim. Effects no longer
  clip at full scale along the way.
- **Format.** WAV 24-bit by default, or 16-bit or 32-bit float, set by the `export_format` host
  parameter. 24-bit and 16-bit are dithered (TPDF), so fades and quiet passages carry no
  truncation distortion. The format is shown next to **Save**.
- **Markers.** The WAV carries markers that DAWs read:
  - cue points with names;
  - tempo and root key (ACID chunk);
  - tempo and key in words in the BWF description.

  Which markers appear depends on the render:
  - **Structured styles:** one marker per arrangement slot.
  - **Overlay mashups and arrangements:** track A's sections and cues.
  - **Transitions:** A's sections before the window, `Transition start` / `Transition end`, then
    B's sections (`B drop` and so on).
  - **Previews:** the markers inside the preview window.

**Export stems...** (next to **Save**) writes a folder `<name> stems` with the mix and one WAV per
stem, all the same length and format, so they line up at zero in a DAW. Remixes give vocals,
drums, bass and other; mashups give track A's four stems and track B's four. The export runs in the
background; click the button again to cancel it, and nothing is left behind.

- **post-FX on** (the default): each stem as it sounds in the render, plus an `fx` file for the
  sounds the render adds itself (samples, the transition riser, vinyl crackle). The files add up
  to the mix. Each stem render takes the mix render's decisions (tempo, beats, gates, random seeds,
  loudness and the peak trim), and engines that stretch or shift pitch do it per stem.
- **post-FX off**: the separated stems as they are, next to the mix.

Final renders and stem exports time-stretch and pitch-shift with the slower, higher-quality engine
of the stretch library. Previews, the `time_stretch` / `pitch_shift` ops of the effect chains and
sample stretching use the faster one. Files at another sample rate (a 48 kHz track B, the 44.1 kHz
Demucs path, samples) are converted with a band-limited resampler: flat to 0.9 of the lower Nyquist,
with images, aliases and noise at least 100 dB down.

![Remix done, remix playing](docs/screenshots/07_render_done.png)

### 6. Mashup two tracks

From *Stems ready*, click **Mashup >** and pick track B. AutoRemix analyses and separates it, then
opens a two-column, eight-stem mixer.

**Suggestions.** With both tracks analysed, the top row lists up to five ideas for the pair, best first,
each with a score and its reasons underneath (hover for all of them):

| Suggestion | What it sets | Shown when |
|---|---|---|
| Harmonic blend | Both tracks together, B matched to A in key, tempo and loudness; the vocal track gives vocals and other, the other drums and bass | Always |
| Key-shifted blend | The same, naming B's key shift | B needs a shift |
| Vocal over instrumental | One track's vocal over the other's music, with room carved for the voice; swaps the tracks when B has the vocal | One track clearly sings more |
| Drum swap | B's drums in A's drops | A has drops |
| Energy transition | A hands over to B: bass swap, echo-out or crossfade, a riser when B is louder | Always |
| Half-time | B at half or double A's tempo | Within a 25 % stretch |
| Breakdown to drop | A's build-up leads into B's drop | A has a build or breakdown before a drop |

**Apply** writes the suggestion into the plugin's parameters (Mode, Arrangement and Transition, the
eight stem levels and the auto-match switches); **Ctrl+Z** undoes it in one step, and the host saves it
with the project. Apply also sets the target BPM and key back to A's, so the auto tempo and key match
can run; the target BPM counts only when you move it off A's tempo. **Preview** renders just the
transition with 8 bars on each side (or 16 bars around A's first drop for an overlay) and plays it
without leaving the screen; it takes about a third of the full render's time.

You can also set the mix by hand: choose a [template](#mashup-templates) or **Free mix**,
set the target BPM and key, and open **Advanced ▾** for five feel knobs:

| Knob | Range | Effect |
|---|---|---|
| Tempo mod | 0.5–2× | On top of the target BPM. 0.75 sounds slowed, 1.3 sounds nightcore |
| Master pitch | −12 to +12 semitones | Applied after key matching |
| Reverb mix / room | 0–1 | Master reverb |
| HPF track B | 0–2000 Hz | Keeps two bass lines from fighting |

![Mashup mixer with the top suggestion applied](docs/screenshots/08_mashup.png)

**Generate >** renders the mashup. The result screen plays Track A, Track B and the Mashup.

![Mashup done, mashup playing](docs/screenshots/09_mashup_done.png)

### 7. Sessions

The project, or a closed and reopened plugin window, comes back where you left it. Along with the
parameters, the plugin state saves the loaded file(s), the analysis, the stems and the last render.
On reopen it goes to the furthest step still on disk: the finished render, the stem mixer, or the
loaded file.

- **Stem cache.** Stems are kept by the source file's content (SHA-256) and separator, in
  `~/.config/autoremix/cache/` (macOS `~/Library/autoremix/cache/`, Windows
  `%APPDATA%\autoremix\cache\`). Loading the same song again, even from another path or project,
  skips separation. The least recently used stems are removed above 2 GB.
- **Analysis cache.** The file's analysis (tempo, beats, key, loudness, curves, sections, auto cue points)
  is saved as `analysis.json` in the same cache folder, by content. A song is analysed once; a
  restored session gets its structure and cue points back from there. Set `AUTOREMIX_CACHE_DIR`
  to an absolute path to keep the stem and analysis cache somewhere else.
- **Moved files.** If the source file is gone, a panel offers **Locate...** (pick the file; the
  same content restores the session, other content is loaded as a new file) or **Forget**.
  A source file whose content changed is loaded as a new file.
- **Temp files.** Renders and in-progress stems live under the system temp folder in `autoremix/`.
  When the plugin starts, folders older than 7 days that no open session uses are deleted. Use
  **Save** to keep a render.

---

## Remix styles

| Style | Engine | Character |
|---|---|---|
| Chop & Screw | `chopped_screwed` | Houston-style: tempo down, pitch down, periodic chops |
| Slowed + Reverb | `slowed_reverb` | Slowed tempo with a heavy reverb wash |
| Drum & Bass | `drum_and_bass` | Drums doubled in tempo, heavy bass boost |
| Trap Stutter | effect chain | Half-beat vocal stutter, onset-locked drums, bass boost |
| Onset Drill | effect chain | Tight onset chops on vocals, energy-gated atmosphere |
| Structural Loop | effect chain | Plays the song's sections in reverse order |
| Phonk | effect chain | Slow and dark: saturated bass, vinyl dust, cavernous reverb |
| Jersey Club | effect chain | Sped-up rhythm section, rapid vocal chops, 808 forward |
| Nightcore | effect chain | Sped up and pitched up |
| Lo-Fi Banger | effect chain | Tape warmth, vinyl crackle, bitcrush, sidechain pump |
| Tape Dream | effect chain | Wobbly tape delay, plate reverb wash, vinyl |
| Bitcrush Bounce | effect chain | Half-beat stutter into ping-pong delay, crushed synths |
| Dub Wise | effect chain | Tape echo on vocals, dotted delay throws, heavy bass |
| Trap Banger (Structured) | `structured_remix` | Sparse intro → verse → heavy drop → filtered outro |
| Trap Banger (With Samples) | `structured_remix` | Same, plus your riser and impact samples placed automatically |
| Festival Lift (Structured) | `structured_remix` | Stripped intro, full verse, doubled drop on the labelled drop |

## Mashup templates

| Template | Idea |
|---|---|
| Vocal Acapella | A's voice over B's instrumental |
| Drum Swap | A's track with B's drums |
| Bass Swap | A's track with B's bass line |
| Dub Echo | A's vocals over B's drums and bass, heavy reverb |
| Instrumental Layer | A's instruments thickened with B's pads and drums |
| Frankenstein | A's voice and harmony, B's drums and bass |
| Slowed Mashup | Both tracks slowed, drenched in reverb |
| Nightcore Mashup | Both tracks sped up and pitched up |

How a mashup is built:

```mermaid
flowchart LR
    A[Track A stems] --> G[Per-stem gains A]
    B[Track B stems] --> T["Time-stretch B<br/>to target BPM × tempo mod<br/>(clamped 0.5–2×)"]
    T --> K["Pitch-shift B<br/>shortest path to target key"]
    K --> H[HPF track B]
    H --> GB[Per-stem gains B]
    G --> S((Σ 8 stems))
    GB --> S
    S --> M["Master pitch + reverb<br/>(if set)"]
    M --> L[LUFS normalise] --> O[(mashup.wav)]
```

When a track has been analysed (see [Track analysis](#track-analysis)), the mashup takes its tempo
and key from that analysis instead of estimating them again from the stems.

**Compatibility and auto match (engine only, no UI yet).** `NativeCompatibility.h` compares two
analyses and returns a 0–1 score with one plain-language reason for each of five terms: harmony
(chroma match after the suggested key shift), rhythm (stretch needed and onsets per beat), low-end
clash, vocal fit and energy of the main sections (the drops, or the loudest third of the sections).
It also suggests a key shift for B within ±3 semitones on the wheel of fifths, a tempo ratio
(½, ¾, 1, 4⁄3 or 2, so an 85 BPM track plays against a 170 BPM one without being stretched), which
track gives the vocal, and a gain for B that matches the two tracks' main sections. The mashup
engine applies the tempo ratio, key shift and gain only when `auto_tempo_ratio`, `auto_key_shift`
or `auto_gain_match` is on; all three are off by default and a target BPM or key set by the user
wins. The weights are set by hand. The mashup screen shows the score through the suggestions above,
and their Apply switches the auto match on.

**Transition mode.** Besides the overlay above, the mashup engine can render a
DJ-style transition (`mode = "transition"`): A plays, and B takes over on phrase-aligned bars, with B's
first downbeat on the window's first downbeat. The window covers A's outro and B's intro (16 bars when
either is missing), snapped down to 32, 16 or 8 bars. Transition types: crossfade (linear,
equal-power, S-curve or cut), bass swap on the middle downbeat, echo-out (or vocal-only echo-out) of
A, and a filter sweep (A high-passed out, B low-passed in); a synthesised riser and impact can lead
into B. B stays at A's tempo after the window. Both tracks need an analysis; `NativeTransitions.h`
holds the primitives.

**Arrangements.** `arrangement` picks a template, and each one needs both
analyses. Every template except breakdown-to-drop keeps A's timeline, and B is phrase-locked onto it.
The lock anchors on the first of: a user cue with the same name on both tracks, then B's first main
bar on A's, then bar 0 on bar 0. The overlay can use the same lock with `phrase_lock`. The templates:
- `drum_swap`: B's drums under A's main sections, switched on 8-bar phrase edges; A's drums elsewhere.
- `vocal_over_instrumental`: A's vocal over B's drums, bass and other. The instrumental gets a dynamic
  cut around 2 kHz that follows the vocal, and the vocal is ridden up or down by at most 6 dB.
- `half_time`: B at half or double A's tempo, so one B bar spans two A bars. If that needs more than a
  25 % stretch, nothing is rendered.
- `breakdown_to_drop`: A's last build or breakdown before a drop, with a riser. A's low end is filtered
  out and A echoes out, and B lands on its drop.

---

## Custom presets

Styles and templates are JSON. The built-ins are embedded in the binary. Your own files load at
start-up, next to them:

| Kind | Linux | macOS | Windows |
|---|---|---|---|
| Remix styles | `~/.config/autoremix/modes/` | `~/Library/autoremix/modes/` | `%APPDATA%\autoremix\modes\` |
| Mashup templates | `~/.config/autoremix/mashup/` | `~/Library/autoremix/mashup/` | `%APPDATA%\autoremix\mashup\` |
| Samples | `~/.config/autoremix/samples/` | `~/Library/autoremix/samples/` | `%APPDATA%\autoremix\samples\` |

Files are validated as they load. A file without an `id` is skipped. Unknown ops are dropped,
and out-of-range values are clamped to the ranges of the plugin's controls. A style saved with
**Save as Preset** names the style it was made from in `"base"` and keeps only its values and
`"chop"` setting; it is skipped if that base style is gone. The full schema is
[`sidecar/server/presets/schema.json`](sidecar/server/presets/schema.json). The built-in presets in the
same folder make good starting points.

**Effect-chain style.** Ops run in order. Each op targets `"all"`, one stem, or a list of stems.

```json
{
  "id": "my_chain",
  "version": "2.0",
  "name": "My Chain",
  "params":   { "tempo_factor": 0.85, "pitch_shift_semi": -2.0, "reverb_mix": 0.1 },
  "stem_mix": { "vocals": 1.0, "drums": 1.0, "bass": 1.2, "other": 0.8 },
  "effects": [
    { "op": "time_stretch",   "stems": "all",      "params": { "factor": 0.85 } },
    { "op": "chop_beats",     "stems": ["vocals"], "params": { "division": 2, "repeat": 2 } },
    { "op": "delay_tape",     "stems": ["vocals"], "params": { "mix": 0.3 } },
    { "op": "saturation",     "stems": ["bass"],   "params": { "drive": 0.5 } },
    { "op": "sidechain",      "stems": ["other"],  "params": { "depth": 0.6 } }
  ]
}
```

**Structured style.** It arranges song sections. `anchor` is one of the following:
- `first`, `second`, `last`, `energy_peak` or `bar:N`;
- a section label (`intro`, `verse`, `build`, `drop`, `breakdown`, `outro`), optionally `:N` for the
  N-th one (`drop:2`);
- `cue:NAME`, which matches a user cue first, then an auto cue.

Labels and cues come from the track's cached analysis. When an anchor is not found, the slot falls back
to the older positions: a drop to the energy peak, a verse to `second`, an outro to the last bars. With
`length_bars` 0, a label slot takes its section's length. With `"chop_at_cues": true`, a slot with
length 0 ends at the next cue. `layer` sets the stem gains for that slot.

```json
"engine": "structured_remix",
"structure": {
  "enabled": true,
  "arrangement": [
    { "section": "intro", "length_bars": 4, "anchor": "first",       "layer": { "vocals": 0.3, "drums": 0.8 } },
    { "section": "drop",  "length_bars": 8, "anchor": "drop",        "layer": { "drums": 1.5, "bass": 1.5 } }
  ],
  "samples": [
    { "category": "riser",  "placement": "pre_drop", "gain": 0.8, "fade_ms": 200 },
    { "category": "impact", "placement": "drop",     "gain": 1.0, "fade_ms": 10 }
  ]
}
```

A sample's category comes from its file or folder name: `riser`, `impact`, `loop`, `adlib`,
`stab`, `fx` or `one_shot`. Each sample is analysed for BPM and key, and stretched to the remix tempo.

**The 23 effect ops**

| Group | Ops |
|---|---|
| Time / pitch | `time_stretch`, `pitch_shift` |
| Chops | `chop`, `chop_beats`, `chop_onsets`, `chop_bars`, `gate_energy`, `structural_cut` |
| Tone | `bass_boost`, `eq_highpass`, `filter_sweep`, `saturation`, `bitcrusher`, `vinyl_sim` |
| Delay | `delay_pingpong`, `delay_tape`, `delay_reverse`, `delay_dotted` |
| Reverb | `reverb`, `reverb_plate`, `reverb_gated`, `reverb_reverse` |
| Dynamics | `sidechain` |

Parameter names and ranges for each op are in `schema.json`.

---

## Stem separators and GPU

| Separator | Method | Quality | Speed (3-min track) |
|---|---|---|---|
| Fast split (FFT) | 4-band IIR split | Rough: bands bleed into each other | About 1 s |
| Demucs ML (higher quality) | htdemucs, ONNX Runtime 1.21 | Clean isolation | 30–120 s on CPU, 3–10× faster on GPU |

The model is downloaded on demand. It is checked against a pinned SHA-256, retried up to 3 times, and cached at:

- Linux: `~/.config/autoremix/models/htdemucs_fp16.onnx`
- macOS: `~/Library/autoremix/models/htdemucs_fp16.onnx`
- Windows: `%APPDATA%\autoremix\models\htdemucs_fp16.onnx`

The 370 MB `htdemucs.onnx` that earlier versions cached in the same folder is deleted once the new
file is verified.

GPU builds (`-DAUTOREMIX_GPU=ON`) pick the execution provider at run time. If no compatible GPU is
present, they fall back to CPU:

| Platform | Execution provider | Requires |
|---|---|---|
| Linux | CUDA | CUDA 12 runtime + cuDNN 9 (ONNX Runtime 1.21) |
| Windows | DirectML | Windows 10 1903+, DX12 GPU |
| macOS | CoreML | macOS 12+, Apple Silicon |

---

## Architecture

All processing is native C++ inside the plugin. There is no IPC and there are no child processes.
The `sidecar/` folder holds the preset JSON sources that are embedded at build time. It also holds
the retired v3 Python prototype, kept for reference.

```mermaid
flowchart TB
    subgraph Editor["Editor (message thread)"]
        direction LR
        S1[ScreenEmpty] --> S2[ScreenSeparating] --> S3[ScreenStemsReady]
        S3 --> S4[ScreenModeParams] --> S5[ScreenRender]
        S3 --> S6[ScreenMashup] --> S5
        CTX[(ScreenContext)]
    end

    subgraph Jobs["JobRunner pool (background)"]
        AN["Track analysis<br/>BPM · beats · bars · key · LUFS · curves · sections"]
        SEP["Separators<br/>Algorithmic IIR · Demucs ONNX"]
        ENG["Remix engines<br/>C&S · Slowed · DnB · EffectChain · Structured"]
        MX[NativeMashupEngine]
        SMP["SampleLibrary + SampleEngine"]
        TPS["TimePitchStretcher<br/>(RubberBand)"]
    end

    subgraph Audio["Audio thread"]
        CP["ClipPlayer<br/>lock-free voices: 4 stems + preview"]
    end

    PL["NativePresetLoaders<br/>embedded JSON + user dirs"] --> CTX
    MD["ModelDownloader<br/>SHA-256 · retry · cache"] --> SEP
    Editor -- "submit (inputs copied)" --> Jobs
    Jobs -- "guarded completion" --> Editor
    Editor -- "play / stop / seek" --> CP
    ENG --> TPS
    MX --> TPS
    ENG --> SMP
```

**Remix pipeline**

```mermaid
flowchart LR
    F[Audio file] --> A[Analyse<br/>BPM · key] --> SP[Separate<br/>4 stems] --> MIX[Stem gains<br/>mute / solo]
    MIX --> E{Engine}
    E -->|legacy| L["C&S / Slowed / DnB"]
    E -->|effect_chain| C[Ops in order, per stem]
    E -->|structured_remix| ST[Cached analysis or structure pass → arrange bars by label / cue → layer gains → place samples]
    L --> N[LUFS normalise] 
    C --> N
    ST --> N
    N --> W[(remix.wav)]
```

### Track analysis

Every consumer (the UI, the engines, the cue overlay, the session) reads one result,
`TrackAnalysis` ([`NativeTrackAnalysis.h`](plugin/include/dsp/NativeTrackAnalysis.h)). It is
worked out in two stages, both on background jobs, and every estimate carries a confidence
(0 means unknown, shown as `--`):

```mermaid
flowchart LR
    F[Audio file] --> H{SHA-256 in<br/>analysis cache?}
    H -->|yes| R[(analysis.json)]
    H -->|no| S1["Stage 1: the mix<br/>tempo · beats · bar 1 · meter<br/>key · loudness · per-bar curves<br/>sections + labels · cues"]
    S1 --> R
    R --> SEP[Separate] --> S2["Stage 2: the stems<br/>key without drums · vocal presence<br/>bar 1 from drums + bass (recorded)<br/>section labels from stem energy"]
    S2 --> R
```

| Area | What is measured | Header |
|---|---|---|
| Rhythm | Tempo with an octave alternative, beats tracked by dynamic programming (they follow drift), bar 1, 3/4 vs 4/4, 4-bar phrases. Audio with no attacks gets a low tempo confidence | `NativeAnalysis.h`, `NativeRhythm.h` |
| Harmony | Tuning offset from A = 440 Hz, key from the harmonic part of the spectrum (after a harmonic/percussive split), its place on the wheel of fifths, the mean chroma (12 pitch classes) | `NativeHarmony.h` |
| Loudness | EBU R128 integrated, short-term maximum, loudness range, true peak | `NativeLoudness.h` |
| Timbre | Per bar: low / mid / high shares, percussive share, level, onsets per second, an energy score, vocal presence | `NativeTimbre.h` |
| Structure | Section boundaries where the harmony, timbre or level changes for good (bar self-similarity, snapped to phrases), repeated sections grouped, labels: intro, verse, build, drop, breakdown, outro. One auto cue per section | `NativeStructure.h` |

Stage 2 replaces the mix's key with the stems' key and the mix's vocal guess with the vocal
stem, and labels the same sections again from the drums, bass and vocal stems' energy. The mix's
values stay in the result next to them. The JSON in the cache is versioned: a result from
another analysis version is worked out again.

Two analyses can be compared for a mashup (`NativeCompatibility.h`): see
[Mashup templates](#mashup-templates).

**Threading rules.** These were enforced during the v5.0 release audit:

- The **message thread** owns the UI and `ScreenContext`. It never waits on the audio thread.
- **Jobs** run on a pool the processor owns. They get their inputs by value and never capture a
  UI object. Completions reach the message thread only while the receiver is still alive. Every
  job has a cancel token, and shutdown cancels the jobs and waits for them.
- The **audio thread** runs only `ClipPlayer::render()`: no allocation, no locks, no file I/O.
  Clips are published as atomic pointers and freed on the message thread once the audio thread
  has moved past them. Input audio passes through, and previews are mixed on top.

**Extending.** To add a separator or engine, implement `IStemSeparator` or `IRemixEngine` and
register it in `SeparatorRegistry` or `RemixRegistry`. Existing code does not change. To add a
new effect op, add it to `op_table()` in `NativeEffectChainEngine.h` and to `schema.json`.

```
plugin/
  include/          interfaces, screens, look-and-feel
    dsp/            analysis, separators, engines, effects, presets, samples, cues
    jobs/           JobRunner + job bodies (NativeJobs.h)
    audio/          ClipPlayer (real-time playback)
    session/        session state, stem and analysis caches, temp cleanup
  src/              processor, editor, registries
sidecar/server/     preset + template JSON (embedded), schema.json, v3 prototype
tests/              Catch2 suites (DSP, analysis, presets, jobs, clip player, editor, sessions)
  scratch/          listening and accuracy tools, not run by ctest (see TESTING.md)
tools/              release packaging + bundle check, Demucs → ONNX export
```

---

## Build from source

**Requirements**

- CMake 3.22 or newer, plus Ninja. A C++20 compiler: GCC 12+, Clang 14+, Xcode 14+ or Visual Studio 2022.
- Linux packages: `libasound2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxinerama-dev libxcursor-dev libxrandr-dev libgl1-mesa-dev libcurl4-openssl-dev`

JUCE comes in as a git submodule. CMake fetches RubberBand, ONNX Runtime (SHA-256 pinned),
nlohmann/json and Catch2. The model download uses JUCE's own HTTP client (the system libcurl on Linux).

```bash
git clone --recurse-submodules https://github.com/dobidu/autoremix.git
cd autoremix
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release      # add -DAUTOREMIX_GPU=ON for GPU
cmake --build build --parallel
./build/plugin/AutoRemix_artefacts/Release/Standalone/AutoRemix
```

On Windows, use a Developer Command Prompt and drop `-G Ninja` (the default generator is Visual Studio).
Pass `--config Release` to the build command.

Build output is in `build/plugin/AutoRemix_artefacts/Release/`, in the folders `Standalone/`, `VST3/`,
`LV2/` and `AU/` (`AU/` on macOS only).

---

## Tests

The suite uses Catch2 and runs from CMake presets. Each preset builds into its own `build-<preset>/` folder:

```bash
cmake --preset debug && cmake --build --preset debug && ctest --preset debug

# Linux / macOS: AddressSanitizer + UBSan, and ThreadSanitizer
cmake --preset asan && cmake --build --preset asan --target autoremix_tests autoremix_plugin_tests && ctest --preset asan
cmake --preset tsan && cmake --build --preset tsan --target autoremix_tests autoremix_plugin_tests && ctest --preset tsan
```

Tests tagged `[editor]` need a display. On a headless Linux box, run `xvfb-run -a ctest --preset debug`.
CI runs the debug, ASan and TSan suites on every push.

**Regenerate the README screenshots.** This needs a display and, for Demucs, the cached model:

```bash
cmake --build --preset debug --target autoremix_plugin_tests
AUTOREMIX_DEMO_A=/path/song_a.wav AUTOREMIX_DEMO_B=/path/song_b.wav \
  xvfb-run -a -s "-screen 0 1280x800x24" ./build-debug/tests/autoremix_plugin_tests "[.screenshots]"
```

Without `AUTOREMIX_DEMO_A` and `AUTOREMIX_DEMO_B`, the test synthesises two demo grooves. Demucs
does not hear their synthetic lead and bass as voice and bass, so for screenshots, use real recordings.

---

## Known limitations

- **Offline rendering only.** Remixes are rendered, not processed live. Previews are not synced to the host transport.
- **Algorithmic separator** gives rough stems. Use Demucs for anything you plan to release.
- **Cue points.** Cues are read from `.cue` sidecars and DJ-software ID3 tags, and placed automatically at each section, but the UI does not show them yet.
- **Sections.** Labels come from rules over loudness, percussion and low end, not from a trained model; songs that change little get few sections, and a label can be wrong. Structured styles place slots by label when the track has been analysed; a wrong label puts the slot in the wrong place. A quieter first chorus is labelled a drop when a later section of its group is one.
- **Suggestions** are rules over the analysis, not a trained model, and the weights are set by hand; a wrong section label or key estimate gives a wrong suggestion. They pick from seven types and do not pair sections of B with sections of A yet.
- **Memory.** Preview clips are fully decoded in memory. Up to six clips are cached, about 100 MB each for a 5-minute stereo stem.
- **macOS.** The AU and VST3 bundles are not notarised. On macOS 13+, allow them in *System Settings → Privacy & Security*.

---

## License

AutoRemix is licensed under the **GNU Affero General Public License, version 3 or (at your option) any later version** (AGPL-3.0-or-later). See [LICENSE](LICENSE). JUCE 8 is used under its AGPLv3 option.

Every release zip ships [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and the full licence texts in [`licenses/`](licenses/). They cover JUCE and the codecs inside it, ONNX Runtime, Rubber Band, nlohmann/json, the bundled fonts (SIL OFL 1.1) and the downloaded model weights.
