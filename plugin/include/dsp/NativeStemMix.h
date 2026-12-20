#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NativeStemMix — Phase 34.5-06 (REVIEW R-28)
//
// The one weighted mixer behind every "sum the stems" step (remix engines,
// mashup, effect chain). It replaces five copies that each read a stem with
// channels but zero samples out of bounds.
//
// Rules: buffers with no samples or no channels are skipped; the output has
// the largest channel count and the shortest length among the rest; a mono
// buffer is broadcast to every output channel. Nothing to mix → empty buffer.
// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <climits>
#include <span>

#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp {

inline juce::AudioBuffer<float>
mix_weighted(std::span<const juce::AudioBuffer<float>* const> bufs,
             std::span<const float> weights)
{
    const auto usable = [](const juce::AudioBuffer<float>* b) {
        return b != nullptr && b->getNumChannels() > 0 && b->getNumSamples() > 0;
    };

    int out_ch = 0, out_n = INT_MAX;
    for (const auto* b : bufs) {
        if (!usable(b)) continue;
        out_ch = std::max(out_ch, b->getNumChannels());
        out_n  = std::min(out_n, b->getNumSamples());
    }
    if (out_ch == 0) return {};

    juce::AudioBuffer<float> out(out_ch, out_n);
    out.clear();
    for (std::size_t k = 0; k < bufs.size(); ++k) {
        const auto* b = bufs[k];
        if (!usable(b)) continue;
        const float w   = k < weights.size() ? weights[k] : 1.0f;
        const int   bCh = b->getNumChannels();
        for (int c = 0; c < out_ch; ++c) {
            const int src_c = (bCh == 1) ? 0 : std::min(c, bCh - 1);
            juce::FloatVectorOperations::addWithMultiply(
                out.getWritePointer(c), b->getReadPointer(src_c), w, out_n);
        }
    }
    return out;
}

} // namespace autoremix::dsp
