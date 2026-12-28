# AutoRemix — licence and third-party notices

## AutoRemix

Copyright (C) 2024–2026 LAViD-UFPB and AutoRemix contributors.

AutoRemix is free software: you can redistribute it and/or modify it under the
terms of the GNU Affero General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option) any
later version.

AutoRemix is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE. See the GNU Affero General Public License for more
details. The full text is in [`LICENSE`](LICENSE) and
[`licenses/AGPL-3.0.txt`](licenses/AGPL-3.0.txt). The source code of every
release is available at <https://github.com/dobidu/autoremix>.

## Components shipped in the release binaries

| Component | Version | Licence | Copyright | Source | Licence text |
|---|---|---|---|---|---|
| JUCE framework | 8.0.13 | AGPL-3.0 (used under AGPLv3) | Raw Material Software Limited | <https://github.com/juce-framework/JUCE> | [`licenses/JUCE-LICENSE.md`](licenses/JUCE-LICENSE.md), [`licenses/AGPL-3.0.txt`](licenses/AGPL-3.0.txt) |
| ONNX Runtime | 1.21.0 | MIT | Microsoft Corporation | <https://github.com/microsoft/onnxruntime> | [`licenses/ONNXRuntime-LICENSE.txt`](licenses/ONNXRuntime-LICENSE.txt), [`licenses/ONNXRuntime-ThirdPartyNotices.txt`](licenses/ONNXRuntime-ThirdPartyNotices.txt) |
| Rubber Band Library | 3.3.0 | GPL-2.0-or-later (used under GPL-3.0) | Particular Programs Ltd. | <https://github.com/breakfastquay/rubberband> | [`licenses/RubberBand-GPL-2.0.txt`](licenses/RubberBand-GPL-2.0.txt) |
| nlohmann/json | 3.11.3 | MIT | Niels Lohmann | <https://github.com/nlohmann/json> | [`licenses/nlohmann-json-MIT.txt`](licenses/nlohmann-json-MIT.txt) |
| Inter (font) | bundled | SIL OFL 1.1 | The Inter Project Authors | <https://github.com/rsms/inter> | [`licenses/Font-Inter-OFL-1.1.txt`](licenses/Font-Inter-OFL-1.1.txt) |
| JetBrains Mono (font) | bundled | SIL OFL 1.1 | The JetBrains Mono Project Authors | <https://github.com/JetBrains/JetBrainsMono> | [`licenses/Font-JetBrainsMono-OFL-1.1.txt`](licenses/Font-JetBrainsMono-OFL-1.1.txt) |
| Space Grotesk (font) | bundled | SIL OFL 1.1 | The Space Grotesk Project Authors | <https://github.com/floriankarsten/space-grotesk> | [`licenses/Font-SpaceGrotesk-OFL-1.1.txt`](licenses/Font-SpaceGrotesk-OFL-1.1.txt) |

Rubber Band is licensed under "GPL version 2 or (at your option) any later
version". AutoRemix uses it under GPL-3.0, which section 13 of the AGPL-3.0
permits combining with AGPL-licensed code.

### Code inside JUCE that ends up in the binaries

These come with the JUCE modules the plugin links. Each one's licence text is
copied from the JUCE tree.

| Component | Licence | Licence text |
|---|---|---|
| FLAC | BSD-3-Clause | [`licenses/JUCE-dep-FLAC.txt`](licenses/JUCE-dep-FLAC.txt) |
| Ogg Vorbis | BSD-3-Clause | [`licenses/JUCE-dep-OggVorbis.txt`](licenses/JUCE-dep-OggVorbis.txt) |
| libjpeg (Independent JPEG Group) | IJG | [`licenses/JUCE-dep-jpeglib-README.txt`](licenses/JUCE-dep-jpeglib-README.txt) |
| libpng | libpng / zlib | [`licenses/JUCE-dep-libpng.txt`](licenses/JUCE-dep-libpng.txt) |
| zlib | zlib | [`licenses/JUCE-dep-zlib-README.txt`](licenses/JUCE-dep-zlib-README.txt) |
| HarfBuzz | Old MIT | [`licenses/JUCE-dep-HarfBuzz.txt`](licenses/JUCE-dep-HarfBuzz.txt) |
| SheenBidi | Apache-2.0 | [`licenses/JUCE-dep-SheenBidi.txt`](licenses/JUCE-dep-SheenBidi.txt) |
| LV2 SDK | ISC | [`licenses/JUCE-dep-LV2.txt`](licenses/JUCE-dep-LV2.txt) |
| VST3 SDK | MIT | [`licenses/JUCE-dep-VST3-SDK.txt`](licenses/JUCE-dep-VST3-SDK.txt) |
| AudioUnitSDK (macOS only) | Apache-2.0 | [`licenses/JUCE-dep-AudioUnitSDK.txt`](licenses/JUCE-dep-AudioUnitSDK.txt) |

## Downloaded at first use (not in the zip)

| Component | Licence | Copyright | Source | Licence text |
|---|---|---|---|---|
| htdemucs model weights (exported to ONNX by `tools/export_demucs_onnx.py`, stored as float16 by `tools/convert_fp16_weights.py`) | MIT | Meta Platforms, Inc. and affiliates | <https://github.com/facebookresearch/demucs> | [`licenses/htdemucs-MIT.txt`](licenses/htdemucs-MIT.txt) |

## System libraries used but not shipped

| Component | Where | Licence | Licence text |
|---|---|---|---|
| libcurl | Linux only, for the model download (`libcurl.so.4` from the distribution) | curl (MIT-style) | [`licenses/curl-COPYING.txt`](licenses/curl-COPYING.txt) |

## Build and test tools (not shipped)

Catch2 (BSL-1.0) is fetched only for the test suite and is never linked into
the plugin.
