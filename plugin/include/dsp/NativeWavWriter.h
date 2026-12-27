#pragma once
// NativeWavWriter — plan 37-01 (EX-02, EX-03, REVIEW R-41).
//
// The WAV writer for renders:
//   - format: 24-bit PCM (default), 16-bit PCM or 32-bit float;
//   - TPDF dither on PCM: the sum of two uniform draws, ±1 LSB peak, added
//     before rounding. Total error = rounding Δ²/12 + dither Δ²/6 = Δ²/4, and it
//     no longer depends on the signal (no truncation harmonics on fades and
//     quiet passages). The generator is NativeRandom seeded from the length,
//     format and channel, so the same render gives the same bytes. 32-bit float
//     is written as is (no dither);
//   - markers DAWs read: `cue ` points with `LIST/adtl/labl` names, an `acid`
//     chunk (tempo, root note, 4/4) and a `bext` description ("128.0 BPM,
//     A minor"). JUCE's WAV writer builds the chunks from its metadata keys.
// Stems for the cache are written without dither (they are intermediate).

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "NativeAnalysis.h"   // analysis::parse_key
#include "NativeRandom.h"

namespace autoremix::dsp::wav {

enum class Format { pcm24, pcm16, float32 };

struct Marker {
    std::string name;
    long long   sample = 0;   // position in the written file
};

struct WavOptions {
    Format              format = Format::pcm24;
    bool                dither = true;     // PCM only
    std::vector<Marker> markers;
    double              tempo_bpm = 0.0;   // 0 = unknown
    std::string         key;               // "Am", "C#", "" = unknown
    std::string         description;       // extra text for bext
};

inline Format format_from_id(std::string_view id)
{
    if (id == "wav16")  return Format::pcm16;
    if (id == "wav32f") return Format::float32;
    return Format::pcm24;
}

inline const char* format_id(Format f)
{
    switch (f) {
        case Format::pcm16:   return "wav16";
        case Format::float32: return "wav32f";
        case Format::pcm24:   break;
    }
    return "wav24";
}

inline const char* format_label(Format f)
{
    switch (f) {
        case Format::pcm16:   return "WAV 16-bit";
        case Format::float32: return "WAV 32-bit float";
        case Format::pcm24:   break;
    }
    return "WAV 24-bit";
}

inline int format_bits(Format f) { return f == Format::pcm16 ? 16 : f == Format::pcm24 ? 24 : 32; }

namespace detail {

inline void quantize_block(const float* in, int* out, int n, int bits, ar_rand::Rng& rng, bool dither)
{
    const double scale = std::ldexp(1.0, bits - 1);
    const double lo = -scale, hi = scale - 1.0;
    const int shift = 32 - bits;
    for (int i = 0; i < n; ++i) {
        double v = (double) in[i] * scale;
        if (dither) v += rng.uniform01() - rng.uniform01();   // TPDF, ±1 LSB
        const double q = std::clamp(std::nearbyint(v), lo, hi);
        out[i] = (int) ((std::int64_t) q * ((std::int64_t) 1 << shift));
    }
}

inline const char* key_root_name(int root)
{
    static const char* const kNames[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return kNames[((root % 12) + 12) % 12];
}

} // namespace detail

/** Float → left-justified 32-bit ints at `bits` (what JUCE's int writers take),
 *  with TPDF dither when asked. Samples beyond full scale are clamped here. */
inline void quantize(const float* in, int* out, int n, int bits, std::uint64_t seed, bool dither)
{
    ar_rand::Rng rng(seed);
    detail::quantize_block(in, out, n, bits, rng, dither);
}

/** A key name moved by `semis` ("Am" + 2 → "Bm"); "" stays "". */
inline std::string shift_key(const std::string& key, int semis)
{
    int root = 0;
    bool minor = false;
    if (key.empty() || !analysis::parse_key(key, root, minor)) return {};
    return std::string(detail::key_root_name(root + semis)) + (minor ? "m" : "");
}

/** "128.0 BPM, A minor" (parts left out when unknown). */
inline std::string tempo_key_words(double tempo_bpm, const std::string& key)
{
    std::string s;
    if (tempo_bpm > 0.0) s = juce::String(tempo_bpm, 1).toStdString() + " BPM";
    int root = 0;
    bool minor = false;
    if (!key.empty() && analysis::parse_key(key, root, minor)) {
        if (!s.empty()) s += ", ";
        s += std::string(detail::key_root_name(root)) + (minor ? " minor" : " major");
    }
    return s;
}

inline bool write(const juce::File& dest, const juce::AudioBuffer<float>& buf, double sr,
                  const WavOptions& o = {})
{
    const int n = buf.getNumSamples(), ch = buf.getNumChannels();
    if (ch <= 0 || sr <= 0.0) return false;

    std::unordered_map<juce::String, juce::String> meta;
    std::vector<Marker> marks;
    for (const auto& m : o.markers)
        if (m.sample >= 0 && m.sample < (long long) std::max(1, n)) marks.push_back(m);
    std::stable_sort(marks.begin(), marks.end(), [](const Marker& a, const Marker& b) { return a.sample < b.sample; });
    if (!marks.empty()) {
        meta["NumCuePoints"] = juce::String((int) marks.size());
        meta["NumCueLabels"] = juce::String((int) marks.size());
        for (size_t i = 0; i < marks.size(); ++i) {
            const auto c = "Cue" + juce::String((int) i), l = "CueLabel" + juce::String((int) i);
            meta[c + "Identifier"] = juce::String((int) i + 1);
            meta[c + "Offset"]     = juce::String(marks[i].sample);
            meta[l + "Identifier"] = juce::String((int) i + 1);
            meta[l + "Text"]       = juce::String::fromUTF8(marks[i].name.c_str());
        }
    }
    int root = 0;
    bool minor = false;
    const bool key_known = !o.key.empty() && analysis::parse_key(o.key, root, minor);
    if (o.tempo_bpm > 0.0 || key_known) {
        meta[juce::WavAudioFormat::acidNumerator]   = "4";
        meta[juce::WavAudioFormat::acidDenominator] = "4";
        if (o.tempo_bpm > 0.0) meta[juce::WavAudioFormat::acidTempo] = juce::String(o.tempo_bpm);
        if (key_known) {
            meta[juce::WavAudioFormat::acidRootSet]  = "1";
            meta[juce::WavAudioFormat::acidRootNote] = juce::String(48 + root);   // ACID: 48 = C
        }
    }
    std::string desc = "AutoRemix render";
    if (const auto tk = tempo_key_words(o.tempo_bpm, o.key); !tk.empty()) desc += ": " + tk;
    if (!o.description.empty()) desc += ". " + o.description;
    meta[juce::WavAudioFormat::bwavDescription]   = juce::String::fromUTF8(desc.c_str());
    meta[juce::WavAudioFormat::bwavOriginator]    = "AutoRemix";
    meta[juce::WavAudioFormat::bwavTimeReference] = "0";

    dest.deleteFile();
    std::unique_ptr<juce::OutputStream> os(dest.createOutputStream());
    if (!os) return false;
    const bool fl = o.format == Format::float32;
    const int bits = format_bits(o.format);
    const auto opts = juce::AudioFormatWriterOptions{}
                          .withSampleRate(sr)
                          .withNumChannels(ch)
                          .withBitsPerSample(bits)
                          .withSampleFormat(fl ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                               : juce::AudioFormatWriterOptions::SampleFormat::integral)
                          .withMetadataValues(meta);
    juce::WavAudioFormat wavfmt;
    auto writer = wavfmt.createWriterFor(os, opts);
    if (!writer) return false;
    if (fl) return writer->writeFromAudioSampleBuffer(buf, 0, n);

    // PCM: dither + round per channel, in blocks, one generator per channel.
    const std::uint64_t base = 0x37a1u ^ ((std::uint64_t) n << 8) ^ (std::uint64_t) bits;
    std::vector<ar_rand::Rng> rngs;
    for (int c = 0; c < ch; ++c) rngs.emplace_back(base + 0x9e3779b97f4a7c15ull * (std::uint64_t) (c + 1));
    constexpr int kBlock = 16384;
    std::vector<std::vector<int>> q((size_t) ch, std::vector<int>(kBlock));
    std::vector<const int*> ptrs((size_t) ch + 1, nullptr);
    for (int pos = 0; pos < n; pos += kBlock) {
        const int len = std::min(kBlock, n - pos);
        for (int c = 0; c < ch; ++c) {
            detail::quantize_block(buf.getReadPointer(c, pos), q[(size_t) c].data(), len, bits, rngs[(size_t) c], o.dither);
            ptrs[(size_t) c] = q[(size_t) c].data();
        }
        if (!writer->write(ptrs.data(), len)) return false;
    }
    return true;
}

} // namespace autoremix::dsp::wav
