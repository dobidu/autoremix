#pragma once
// NativeWavWriter — plan 37-01 (EX-02, EX-03, R-41). STUB: red tests.

#include <juce_audio_formats/juce_audio_formats.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace autoremix::dsp::wav {

enum class Format { pcm24, pcm16, float32 };

struct Marker {
    std::string name;
    long long   sample = 0;
};

struct WavOptions {
    Format              format = Format::pcm24;
    std::vector<Marker> markers;
    double              tempo_bpm = 0.0;   // 0 = unknown
    std::string         key;               // "Am", "C#", "" = unknown
    std::string         description;       // extra text for bext
};

inline Format format_from_id(std::string_view) { return Format::pcm24; }
inline const char* format_id(Format) { return "wav24"; }
inline const char* format_label(Format) { return ""; }

/** Float → left-justified 32-bit ints at `bits`, with TPDF dither when asked. */
inline void quantize(const float* in, int* out, int n, int /*bits*/, std::uint64_t /*seed*/, bool /*dither*/)
{
    for (int i = 0; i < n; ++i) out[i] = (int) (in[i] * 2147483647.0f);
}

inline bool write(const juce::File&, const juce::AudioBuffer<float>&, double, const WavOptions& = {})
{
    return false;
}

} // namespace autoremix::dsp::wav
