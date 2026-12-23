#pragma once

// Deterministic synthetic test signals for AutoRemix tests.
// Every function is pure: same arguments -> bit-identical output. Anything
// random takes an explicit seed.

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace autoremix::test {

/** Sample index of click n for a click track at `bpm` and sample rate `sr`. */
inline int64_t click_position(int64_t n, double bpm, double sr)
{
    return (int64_t) std::llround((double) n * 60.0 / bpm * sr);
}

/** Click track: a short exponentially-decaying impulse at every beat.
 *  The first sample of each click is the peak (1.0, or 0.5 on non-downbeats
 *  when accent_downbeat is true, i.e. downbeats are +6 dB). Bars are 4/4. */
inline juce::AudioBuffer<float> click_track(double bpm, double seconds, double sr,
                                            int channels = 2, int click_len = 64,
                                            bool accent_downbeat = true)
{
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    buf.clear();
    for (int64_t n = 0;; ++n) {
        const int64_t start = click_position(n, bpm, sr);
        if (start >= total) break;
        const float peak = (!accent_downbeat || n % 4 == 0) ? 1.0f : 0.5f;
        for (int i = 0; i < click_len && start + i < total; ++i) {
            const float v = peak * std::exp(-6.0f * (float) i / (float) click_len);
            for (int ch = 0; ch < channels; ++ch)
                buf.setSample(ch, (int) (start + i), v);
        }
    }
    return buf;
}

/** Sum of sines at the given frequencies, normalised so the peak is <= amp. */
inline juce::AudioBuffer<float> sine_chord(const std::vector<double>& freqs_hz, double seconds,
                                           double sr, float amp = 0.5f, int channels = 2)
{
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    buf.clear();
    if (freqs_hz.empty()) return buf;
    const double scale = (double) amp / (double) freqs_hz.size();
    constexpr double twoPi = 6.283185307179586476925286766559;
    for (int i = 0; i < total; ++i) {
        double v = 0.0;
        for (double f : freqs_hz) v += std::sin(twoPi * f * (double) i / sr);
        for (int ch = 0; ch < channels; ++ch)
            buf.setSample(ch, i, (float) (v * scale));
    }
    return buf;
}

/** All-zero buffer. */
inline juce::AudioBuffer<float> silence(double seconds, double sr, int channels = 2)
{
    juce::AudioBuffer<float> buf(channels, (int) std::llround(seconds * sr));
    buf.clear();
    return buf;
}

/** Concatenate buffers (channel count = max of inputs; missing channels are
 *  zero). Returns the joined buffer and the start sample of every section
 *  after the first (the boundaries). */
inline std::pair<juce::AudioBuffer<float>, std::vector<int>>
splice_sections(const std::vector<juce::AudioBuffer<float>>& parts)
{
    int channels = 0, total = 0;
    for (const auto& p : parts) {
        channels = std::max(channels, p.getNumChannels());
        total += p.getNumSamples();
    }
    juce::AudioBuffer<float> out(std::max(channels, 1), total);
    out.clear();
    std::vector<int> boundaries;
    int pos = 0;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) boundaries.push_back(pos);
        const auto& p = parts[k];
        for (int ch = 0; ch < p.getNumChannels(); ++ch)
            out.copyFrom(ch, pos, p, ch, 0, p.getNumSamples());
        pos += p.getNumSamples();
    }
    return { std::move(out), std::move(boundaries) };
}

/** Pink-ish noise (Paul Kellet's economy filter over a seeded LCG). */
inline juce::AudioBuffer<float> pink_noise(double seconds, double sr, uint32_t seed,
                                           float amp = 0.25f, int channels = 2)
{
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    uint32_t state = seed ? seed : 1u;
    double b0 = 0, b1 = 0, b2 = 0;
    for (int i = 0; i < total; ++i) {
        state = state * 1664525u + 1013904223u;
        const double white = ((double) (state >> 8) / (double) (1u << 24)) * 2.0 - 1.0;
        b0 = 0.99765 * b0 + white * 0.0990460;
        b1 = 0.96300 * b1 + white * 0.2965164;
        b2 = 0.57000 * b2 + white * 1.0526913;
        const float v = (float) ((b0 + b1 + b2 + white * 0.1848) * 0.2 * amp);
        for (int ch = 0; ch < channels; ++ch) buf.setSample(ch, i, v);
    }
    return buf;
}

/** Drum-like pattern in 4/4: kick (decaying 55 Hz sine, 150 ms) on beats 1 and
 *  3, snare (noise burst, 100 ms) on 2 and 4, closed hat (short noise, 25 ms,
 *  -14 dB) on every eighth note. Deterministic (fixed LCG seed). */
inline juce::AudioBuffer<float> drum_pattern(double bpm, double seconds, double sr,
                                             int channels = 2)
{
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    buf.clear();
    constexpr double twoPi = 6.283185307179586476925286766559;
    uint32_t state = 0x1234567u;
    auto noise = [&state] {
        state = state * 1664525u + 1013904223u;
        return (float) (((double) (state >> 8) / (double) (1u << 24)) * 2.0 - 1.0);
    };
    auto add = [&](int at, int len, auto&& gen) {
        for (int i = 0; i < len && at + i < total; ++i) {
            const float v = gen(i);
            for (int ch = 0; ch < channels; ++ch) buf.addSample(ch, at + i, v);
        }
    };
    const double eighth = 30.0 / bpm * sr;
    for (int64_t n = 0;; ++n) {
        const int at = (int) std::llround((double) n * eighth);
        if (at >= total) break;
        const int64_t beat = n / 2;
        const bool on_beat = (n % 2) == 0;
        if (on_beat && (beat % 2) == 0) {                         // kick: beats 1, 3
            const int len = (int) (0.150 * sr);
            add(at, len, [&](int i) {
                const double t = (double) i / sr;
                return (float) (0.9 * std::exp(-t * 25.0) * std::sin(twoPi * 55.0 * t));
            });
        } else if (on_beat) {                                     // snare: beats 2, 4
            const int len = (int) (0.100 * sr);
            add(at, len, [&](int i) {
                return 0.5f * std::exp(-(float) i / (float) (0.025 * sr)) * noise();
            });
        }
        const int hl = (int) (0.025 * sr);                        // hat: every eighth
        float prev = 0.0f;
        add(at, hl, [&](int i) {
            const float w = noise();
            const float hp = w - prev;                            // crude high-pass
            prev = w;
            return 0.1f * std::exp(-(float) i / (float) (0.006 * sr)) * hp;
        });
    }
    return buf;
}

/** One stereo sine segment for loudness tests: amplitude in dBFS (peak, per
 *  channel) and duration in seconds. */
struct SineSegment { double dbfs; double seconds; };

/** Concatenated sine segments at `freq_hz` with a continuous phase: the EBU
 *  Tech 3341 minimum-requirement signals are built from these. */
inline juce::AudioBuffer<float> sine_segments(const std::vector<SineSegment>& segs, double sr,
                                              double freq_hz = 1000.0, int channels = 2)
{
    int total = 0;
    for (const auto& s : segs) total += (int) std::llround(s.seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    constexpr double twoPi = 6.283185307179586476925286766559;
    int pos = 0;
    for (const auto& s : segs) {
        const int n = (int) std::llround(s.seconds * sr);
        const double amp = std::pow(10.0, s.dbfs / 20.0);
        for (int i = 0; i < n; ++i) {
            const float v = (float) (amp * std::sin(twoPi * freq_hz * (double) (pos + i) / sr));
            for (int ch = 0; ch < channels; ++ch) buf.setSample(ch, pos + i, v);
        }
        pos += n;
    }
    return buf;
}

/** Frequency of a MIDI note (A4 = 69 = 440 Hz). */
inline double midi_hz(int note) { return 440.0 * std::pow(2.0, (note - 69) / 12.0); }

/** Sustained chord of MIDI notes, each with 3 decaying harmonics, so the
 *  pitch-class content resembles an instrument rather than pure sines. */
inline juce::AudioBuffer<float> triad(const std::vector<int>& midi_notes, double seconds,
                                      double sr, float amp = 0.5f, int channels = 2)
{
    std::vector<double> freqs;
    for (int n : midi_notes) freqs.push_back(midi_hz(n));
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> buf(channels, total);
    buf.clear();
    constexpr double twoPi = 6.283185307179586476925286766559;
    const double scale = (double) amp / (double) (freqs.size() * 2);
    for (int i = 0; i < total; ++i) {
        const double t = (double) i / sr;
        double v = 0.0;
        for (double f : freqs)
            v += std::sin(twoPi * f * t) + 0.5 * std::sin(twoPi * 2 * f * t)
               + 0.25 * std::sin(twoPi * 3 * f * t);
        for (int ch = 0; ch < channels; ++ch) buf.setSample(ch, i, (float) (v * scale));
    }
    return buf;
}

/** Bytes of an ID3v2.3 tag holding one GEOB frame that ends right after the
 *  (empty) filename terminator, i.e. the frame has no description bytes at
 *  all. Reproduces REVIEW R-05 (description length underflow). */
inline std::vector<uint8_t> truncated_geob_id3()
{
    std::vector<uint8_t> frame_data;
    frame_data.push_back(0x00);                                   // text encoding
    const std::string mime = "application/octet-stream";
    frame_data.insert(frame_data.end(), mime.begin(), mime.end());
    frame_data.push_back(0x00);                                   // MIME terminator
    frame_data.push_back(0x00);                                   // empty filename terminator
    // (description intentionally missing)

    std::vector<uint8_t> frame = { 'G', 'E', 'O', 'B' };
    const uint32_t fs = (uint32_t) frame_data.size();
    frame.push_back((uint8_t) (fs >> 24)); frame.push_back((uint8_t) (fs >> 16));
    frame.push_back((uint8_t) (fs >> 8));  frame.push_back((uint8_t) fs);
    frame.push_back(0x00); frame.push_back(0x00);                 // flags
    frame.insert(frame.end(), frame_data.begin(), frame_data.end());

    const uint32_t ts = (uint32_t) frame.size();                  // tag body size, syncsafe
    std::vector<uint8_t> tag = { 'I', 'D', '3', 0x03, 0x00, 0x00,
                                 (uint8_t) ((ts >> 21) & 0x7f), (uint8_t) ((ts >> 14) & 0x7f),
                                 (uint8_t) ((ts >> 7) & 0x7f),  (uint8_t) (ts & 0x7f) };
    tag.insert(tag.end(), frame.begin(), frame.end());
    return tag;
}

/** Frequency of a (near-)pure tone from linearly-interpolated upward zero
 *  crossings of channel 0 between `from` and `to` (seconds). Accurate to far
 *  better than 1 cent on a clean sine over >= 1 s. Returns 0 if < 2 crossings. */
inline double tone_hz(const juce::AudioBuffer<float>& buf, double sr,
                      double from = 0.25, double to = -1.0)
{
    const int n  = buf.getNumSamples();
    const int i0 = std::max(1, (int) (from * sr));
    const int i1 = (to < 0.0) ? n - 1 : std::min(n - 1, (int) (to * sr));
    const float* x = buf.getReadPointer(0);
    double first = -1.0, last = -1.0;
    int count = 0;
    for (int i = i0; i <= i1; ++i) {
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            const double t = (double) (i - 1) + (double) (-x[i - 1]) / (double) (x[i] - x[i - 1]);
            if (first < 0.0) first = t;
            last = t;
            ++count;
        }
    }
    if (count < 2) return 0.0;
    return (double) (count - 1) * sr / (last - first);
}

/** Pitch difference in cents. */
inline double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }

/** RMS of channel 0 in dB (full scale = 0 dB) between `from` and `to` seconds. */
inline double rms_db(const juce::AudioBuffer<float>& buf, double sr, double from = 0.25,
                     double to = -1.0)
{
    const int n  = buf.getNumSamples();
    const int i0 = std::min(n, (int) (from * sr));
    const int i1 = (to < 0.0) ? n : std::min(n, (int) (to * sr));
    if (i1 <= i0) return -300.0;
    double acc = 0.0;
    const float* x = buf.getReadPointer(0);
    for (int i = i0; i < i1; ++i) acc += (double) x[i] * x[i];
    return 10.0 * std::log10(acc / (double) (i1 - i0) + 1e-30);
}

/** Pure sine, peak `amp`, same content in every channel. */
inline juce::AudioBuffer<float> sine(double hz, double seconds, double sr, float amp = 0.5f,
                                     int channels = 2)
{
    return sine_chord({ hz }, seconds, sr, amp, channels);
}

/** FNV-1a 64 over the float bit patterns of every channel: equal hash means
 *  bit-identical audio. */
inline uint64_t audio_hash(const juce::AudioBuffer<float>& buf)
{
    uint64_t h = 0xcbf29ce484222325ull;
    auto mix = [&h](uint32_t v) {
        for (int k = 0; k < 4; ++k) {
            h ^= (v >> (8 * k)) & 0xffu;
            h *= 0x100000001b3ull;
        }
    };
    mix((uint32_t) buf.getNumChannels());
    mix((uint32_t) buf.getNumSamples());
    for (int c = 0; c < buf.getNumChannels(); ++c) {
        const float* x = buf.getReadPointer(c);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
            uint32_t bits;
            std::memcpy(&bits, &x[i], sizeof bits);
            mix(bits);
        }
    }
    return h;
}

/** Largest |x[i] - x[i-1]| on channel `ch` over samples [i0, i1). */
inline double max_step(const juce::AudioBuffer<float>& buf, int ch, int i0, int i1)
{
    i0 = std::max(1, i0);
    i1 = std::min(buf.getNumSamples(), i1);
    const float* x = buf.getReadPointer(ch);
    double m = 0.0;
    for (int i = i0; i < i1; ++i) m = std::max(m, (double) std::abs(x[i] - x[i - 1]));
    return m;
}

/** Mean power of the `hz` component on channel 0 over [from, to) seconds
 *  (Goertzel, normalised so a sine of peak A gives about A^2 / 4). */
inline double tone_power(const juce::AudioBuffer<float>& buf, double sr, double hz,
                         double from, double to)
{
    const int n  = buf.getNumSamples();
    const int i0 = std::clamp((int) (from * sr), 0, n);
    const int i1 = std::clamp((int) (to * sr), 0, n);
    const int len = i1 - i0;
    if (len <= 0) return 0.0;
    constexpr double twoPi = 6.283185307179586476925286766559;
    const double coeff = 2.0 * std::cos(twoPi * hz / sr);
    double s1 = 0.0, s2 = 0.0;
    const float* x = buf.getReadPointer(0);
    for (int i = i0; i < i1; ++i) {
        const double s0 = (double) x[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double p = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return p / ((double) len * (double) len);
}


// ── Rhythm test signals (plan 35-02) ────────────────────────────────────────

/** A rhythm test signal with its ground truth, and the parts as stems. */
struct BeatSignal {
    juce::AudioBuffer<float> mix, drums, bass, other;
    std::vector<double> beats;       // true beat times (s)
    std::vector<double> downbeats;   // true bar starts (s)
};

namespace detail {

inline uint32_t lcg(uint32_t& state)
{
    state = state * 1664525u + 1013904223u;
    return state;
}

inline void add_kick(juce::AudioBuffer<float>& b, int at, double sr, float amp = 0.8f)
{
    constexpr double twoPi = 6.283185307179586476925286766559;
    const int len = (int) (0.150 * sr);
    for (int i = 0; i < len && at + i < b.getNumSamples(); ++i) {
        const double t = (double) i / sr;
        const float v = (float) (amp * std::exp(-t * 25.0) * std::sin(twoPi * 55.0 * t));
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample(c, at + i, v);
    }
}

/** Noise burst; `bright` = high-passed (hat), else full band (snare / rim). */
inline void add_noise(juce::AudioBuffer<float>& b, int at, double sr, float amp, double decay_s,
                      bool bright, uint32_t& state)
{
    const int len = (int) (decay_s * 5.0 * sr);
    float prev = 0.0f;
    for (int i = 0; i < len && at + i < b.getNumSamples(); ++i) {
        const float w = (float) (((double) (lcg(state) >> 8) / (double) (1u << 24)) * 2.0 - 1.0);
        const float x = bright ? w - prev : w;
        prev = w;
        const float v = amp * std::exp(-(float) i / (float) (decay_s * sr)) * x;
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample(c, at + i, v);
    }
}

/** Notes (MIDI) with 3 harmonics from `at` for `len` samples, 10 ms attack,
 *  exponential decay with time constant `decay_s` (0 = sustained). */
inline void add_notes(juce::AudioBuffer<float>& b, int at, int len, double sr,
                      const std::vector<int>& notes, float amp, double decay_s)
{
    constexpr double twoPi = 6.283185307179586476925286766559;
    const int attack = (int) (0.010 * sr);
    const double scale = (double) amp / (double) (notes.size() * 1.75);
    for (int i = 0; i < len && at + i < b.getNumSamples(); ++i) {
        const double t = (double) i / sr;
        double env = i < attack ? (double) i / attack : 1.0;
        if (decay_s > 0.0) env *= std::exp(-t / decay_s);
        const int rel = len - i;                                  // 5 ms release, no click
        if (rel < (int) (0.005 * sr)) env *= (double) rel / (0.005 * sr);
        double v = 0.0;
        for (int n : notes) {
            const double f = 440.0 * std::pow(2.0, (n - 69) / 12.0);
            v += std::sin(twoPi * f * t) + 0.5 * std::sin(twoPi * 2 * f * t)
               + 0.25 * std::sin(twoPi * 3 * f * t);
        }
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample(c, at + i, (float) (v * scale * env));
    }
}

inline void finish(BeatSignal& s)
{
    s.mix.makeCopyOf(s.drums);
    for (int c = 0; c < s.mix.getNumChannels(); ++c) {
        s.mix.addFrom(c, 0, s.bass, c, 0, s.mix.getNumSamples());
        s.mix.addFrom(c, 0, s.other, c, 0, s.mix.getNumSamples());
    }
}

inline void alloc(BeatSignal& s, int total)
{
    for (auto* b : { &s.drums, &s.bass, &s.other }) { b->setSize(2, total); b->clear(); }
}

} // namespace detail

/** Drums whose tempo moves linearly from bpm0 to bpm1 over `seconds`: kick on
 *  even beats, snare on odd beats, hat on every beat. Beat k sits where the
 *  integrated tempo reaches k beats (first beat at 0.2 s). */
inline BeatSignal tempo_ramp(double bpm0, double bpm1, double seconds, double sr)
{
    BeatSignal s;
    const int total = (int) std::llround(seconds * sr);
    detail::alloc(s, total);
    const double T = seconds, t0 = 0.2;
    const double a = (bpm1 - bpm0) / (2.0 * T * 60.0), b = bpm0 / 60.0;   // beats(t) = a t² + b t
    uint32_t st = 0x2468ACEu;
    for (int k = 0;; ++k) {
        const double t = a != 0.0 ? (-b + std::sqrt(b * b + 4.0 * a * k)) / (2.0 * a) : k / b;
        const double at_s = t0 + t;
        if (at_s >= seconds - 0.3) break;
        const int at = (int) std::llround(at_s * sr);
        s.beats.push_back((double) at / sr);
        if (k % 4 == 0) s.downbeats.push_back((double) at / sr);
        if (k % 2 == 0) detail::add_kick(s.drums, at, sr);
        else            detail::add_noise(s.drums, at, sr, 0.45f, 0.025, false, st);
        detail::add_noise(s.drums, at, sr, 0.12f, 0.006, true, st);
    }
    detail::finish(s);
    return s;
}

/** Options for bar_pattern. */
struct BarSpec {
    double bpm            = 120.0;
    int    beats_per_bar  = 4;
    int    pickup_beats   = 0;       // the audio starts this many beats before bar 1
    double seconds        = 30.0;
    bool   kick_every_beat = true;   // else kick on beat 1 only, rim on the others
    bool   bass_on_one    = true;    // a new bass note on every beat 1
    bool   chord_on_one   = true;    // a new chord on every beat 1
    bool   pads_mid_bar   = false;   // loud pad chords changing in the middle of the bar
};

/** Bars of drums, bass and chords with a known downbeat (first beat at 0.2 s).
 *  Chords cycle Am F C G; pads cycle chords far from them. */
inline BeatSignal bar_pattern(const BarSpec& spec, double sr)
{
    BeatSignal s;
    const int total = (int) std::llround(spec.seconds * sr);
    detail::alloc(s, total);
    const int m = spec.beats_per_bar;
    const double period = 60.0 / spec.bpm;
    const int bar_len = (int) std::llround(m * period * sr);
    uint32_t st = 0x13579BDu;
    static const std::vector<std::vector<int>> chords = { { 57, 60, 64 }, { 53, 57, 60 },
                                                          { 60, 64, 67 }, { 55, 59, 62 } };
    static const std::vector<std::vector<int>> pads   = { { 63, 66, 70 }, { 61, 65, 68 },
                                                          { 66, 70, 73 }, { 68, 71, 75 } };
    static const std::vector<int> bass_notes = { 33, 29, 36, 31 };   // A1 F1 C2 G1
    const int first = (m - spec.pickup_beats % m) % m;              // bar position of the first beat
    int bar = 0;
    for (int k = 0;; ++k) {
        const double t = 0.2 + k * period;
        if (t >= spec.seconds - 0.3) break;
        const int at = (int) std::llround(t * sr);
        const int pos = (first + k) % m;
        s.beats.push_back((double) at / sr);
        if (pos == 0) {
            s.downbeats.push_back((double) at / sr);
            if (spec.bass_on_one)
                detail::add_notes(s.bass, at, bar_len, sr, { bass_notes[(size_t) (bar % 4)] }, 0.5f, 0.6);
            if (spec.chord_on_one)
                detail::add_notes(s.other, at, bar_len, sr, chords[(size_t) (bar % 4)], 0.25f, 0.0);
            ++bar;
        }
        if (spec.pads_mid_bar && pos == m / 2)
            detail::add_notes(s.other, at, bar_len, sr, pads[(size_t) ((k / m) % 4)], 0.9f, 0.0);
        if (spec.kick_every_beat || pos == 0) detail::add_kick(s.drums, at, sr);
        else detail::add_noise(s.drums, at, sr, 0.3f, 0.020, false, st);
        detail::add_noise(s.drums, at, sr, 0.10f, 0.006, true, st);
    }
    detail::finish(s);
    return s;
}


// ── Harmony + timbre test signals (plan 35-03) ──────────────────────────────

/** A I–IV–V–I progression (minor: i–iv–V–i, V major) in the key with root pitch
 *  class `root` (0 = C), two bars per chord at `bpm`, sustained triads with the
 *  bass note an octave below, every note shifted by `detune_cents`. When
 *  `drums_db` is finite, drum_pattern is added at that level relative to the
 *  chords' RMS (+6 = drums 6 dB louder). */
inline juce::AudioBuffer<float> chord_progression(int root, bool minor, double bpm, double sr,
                                                  double detune_cents = 0.0,
                                                  double drums_db = -HUGE_VAL)
{
    const double bar = 4.0 * 60.0 / bpm;
    const double seconds = 8.0 * bar + 0.5;
    const int total = (int) std::llround(seconds * sr);
    juce::AudioBuffer<float> chords(2, total);
    chords.clear();
    const int r = 48 + root;                                         // root in octave 3
    const int third = minor ? 3 : 4;
    const std::vector<std::vector<int>> prog = {
        { r, r + third, r + 7 },                                    // I / i
        { r + 5, r + 5 + third, r + 12 },                           // IV / iv
        { r + 7, r + 11, r + 14 },                                  // V (major in both modes)
        { r, r + third, r + 7 } };
    constexpr double twoPi = 6.283185307179586476925286766559;
    const double shift = std::pow(2.0, detune_cents / 1200.0);
    const int len = (int) std::llround(2.0 * bar * sr);
    for (size_t c = 0; c < prog.size(); ++c) {
        const int at = (int) std::llround((double) c * 2.0 * bar * sr);
        std::vector<int> notes = prog[c];
        notes.push_back(prog[c][0] - 12);                            // bass
        for (int i = 0; i < len && at + i < total; ++i) {
            const double t = (double) i / sr;
            double env = std::min(1.0, t / 0.01) * std::min(1.0, (double) (len - i) / (0.005 * sr));
            double v = 0.0;
            for (int n : notes) {
                const double f = 440.0 * std::pow(2.0, (n - 69) / 12.0) * shift;
                v += std::sin(twoPi * f * t) + 0.5 * std::sin(twoPi * 2 * f * t)
                   + 0.25 * std::sin(twoPi * 3 * f * t);
            }
            const float x = (float) (0.06 * env * v);
            chords.addSample(0, at + i, x);
            chords.addSample(1, at + i, x);
        }
    }
    if (!std::isfinite(drums_db)) return chords;
    auto drums = drum_pattern(bpm, seconds, sr);
    const double gain = std::pow(10.0, (rms_db(chords, sr, 0.0) + drums_db - rms_db(drums, sr, 0.0)) / 20.0);
    for (int c = 0; c < 2; ++c) chords.addFrom(c, 0, drums, c, 0, total, (float) gain);
    return chords;
}

/** Bars of fixed length `bar_sec` (starting at 0) as bar_times. */
inline std::vector<double> fixed_bars(double bar_sec, double seconds)
{
    std::vector<double> bars;
    for (double t = 0.0; t + bar_sec <= seconds + 1e-9; t += bar_sec) bars.push_back(t);
    return bars;
}

/** One bar per entry of `bands`: 0 = low (80/120/180 Hz), 1 = mid (600/1200/2500 Hz),
 *  2 = high (6/9/12 kHz) sine clusters, equal peak level. */
inline juce::AudioBuffer<float> band_bars(const std::vector<int>& bands, double bar_sec, double sr)
{
    static const double hz[3][3] = { { 80, 120, 180 }, { 600, 1200, 2500 }, { 6000, 9000, 12000 } };
    const int len = (int) std::llround(bar_sec * sr);
    juce::AudioBuffer<float> b(2, len * (int) bands.size());
    b.clear();
    constexpr double twoPi = 6.283185307179586476925286766559;
    for (size_t k = 0; k < bands.size(); ++k)
        for (int i = 0; i < len; ++i) {
            const double t = (double) i / sr;
            double v = 0.0;
            for (double f : hz[bands[k]]) v += std::sin(twoPi * f * t);
            const float x = (float) (0.15 * v);
            b.setSample(0, (int) k * len + i, x);
            b.setSample(1, (int) k * len + i, x);
        }
    return b;
}

/** Voice-like stem: a 200–260 Hz glide with 5 Hz vibrato and 12 harmonics shaped
 *  by two formants (≈700 Hz and ≈1200 Hz), present only in the bars listed
 *  (0-based) of a `bars`-bar timeline with bars of `bar_sec`. */
inline juce::AudioBuffer<float> vocal_like_stem(const std::vector<int>& present, int bars,
                                                double bar_sec, double sr)
{
    const int len = (int) std::llround(bar_sec * sr);
    juce::AudioBuffer<float> b(2, len * bars);
    b.clear();
    constexpr double twoPi = 6.283185307179586476925286766559;
    for (int k : present) {
        double phase = 0.0;
        for (int i = 0; i < len; ++i) {
            const double t = (double) i / sr;
            const double f0 = 200.0 + 60.0 * (t / bar_sec) + 4.0 * std::sin(twoPi * 5.0 * t);
            phase += twoPi * f0 / sr;
            double v = 0.0;
            for (int h = 1; h <= 12; ++h) {
                const double f = h * f0;
                const double g = std::exp(-std::pow((f - 700.0) / 250.0, 2)) + 0.6 * std::exp(-std::pow((f - 1200.0) / 300.0, 2)) + 0.05;
                v += g * std::sin(h * phase);
            }
            const double env = std::min(1.0, t / 0.03) * std::min(1.0, (bar_sec - t) / 0.03);
            const float x = (float) (0.2 * env * v);
            b.setSample(0, k * len + i, x);
            b.setSample(1, k * len + i, x);
        }
    }
    return b;
}

// ── Song-form test signals (plan 35-04) ─────────────────────────────────────

/** A song with known sections, its stems and the truth. */
struct SongForm {
    juce::AudioBuffer<float> mix, drums, bass, other, vocals;
    std::vector<double>      section_starts;   // seconds (first = first beat)
    std::vector<std::string> labels;           // one per section
    std::vector<double>      downbeats;        // every bar start
    double bar_sec = 0.0;
};

struct SectionSpec {
    std::string label;      // intro | verse | build | drop | breakdown | outro
    int  bars = 8;
    int  key_shift = 0;     // semitones added to every note of the section
    int  fill_bar = -1;     // bar (0-based, within the section) with a snare/tom fill
};

namespace detail {

/** Voice-like tone (see vocal_like_stem) from `at` for `len` samples. */
inline void add_voice(juce::AudioBuffer<float>& b, int at, int len, double sr, double f0_base)
{
    constexpr double twoPi = 6.283185307179586476925286766559;
    double phase = 0.0;
    for (int i = 0; i < len && at + i < b.getNumSamples(); ++i) {
        const double t = (double) i / sr;
        const double f0 = f0_base * (1.0 + 0.1 * t / ((double) len / sr)) + 4.0 * std::sin(twoPi * 5.0 * t);
        phase += twoPi * f0 / sr;
        double v = 0.0;
        for (int h = 1; h <= 12; ++h) {
            const double f = h * f0;
            const double g = std::exp(-std::pow((f - 700.0) / 250.0, 2)) + 0.6 * std::exp(-std::pow((f - 1200.0) / 300.0, 2)) + 0.05;
            v += g * std::sin(h * phase);
        }
        const double env = std::min(1.0, t / 0.03) * std::min(1.0, ((double) len / sr - t) / 0.03);
        const float x = (float) (0.12 * env * v);
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample(c, at + i, x);
    }
}

} // namespace detail

/** Builds a song from section specs at `bpm` (4/4, first beat at 0.2 s).
 *  intro: pads only. verse: kick 1+3, snare 2+4, hats, bass on 1, plucked chords A, voice.
 *  build: snare roll doubling every 2 bars, rising bright noise, chords A, no kick or bass.
 *  drop: kick every beat, bass on every beat, hats on 8ths, loud chords B, voice.
 *  breakdown: pads on chords B, voice. outro: pads + hats. Chords A = Am F C G,
 *  chords B = F G Em Am (A minor), every note shifted by the section's key_shift. */
inline SongForm song_form(const std::vector<SectionSpec>& sections, double bpm, double sr)
{
    SongForm f;
    const double beat = 60.0 / bpm, bar = 4.0 * beat;
    f.bar_sec = bar;
    int total_bars = 0;
    for (const auto& s : sections) total_bars += s.bars;
    const double t0 = 0.2;
    const int total = (int) std::llround((t0 + total_bars * bar + 1.0) * sr);
    for (auto* b : { &f.mix, &f.drums, &f.bass, &f.other, &f.vocals }) { b->setSize(2, total); b->clear(); }
    static const std::vector<std::vector<int>> chords_a = { { 57, 60, 64 }, { 53, 57, 60 }, { 60, 64, 67 }, { 55, 59, 62 } };
    static const std::vector<std::vector<int>> chords_b = { { 53, 57, 60 }, { 55, 59, 62 }, { 52, 55, 59 }, { 57, 60, 64 } };
    static const std::vector<int> bass_a = { 33, 29, 36, 31 }, bass_b = { 29, 31, 28, 33 };
    uint32_t st = 0xC0FFEEu;
    int bar_index = 0;
    for (const auto& sec : sections) {
        f.section_starts.push_back(t0 + bar_index * bar);
        f.labels.push_back(sec.label);
        const bool is_b = sec.label == "drop" || sec.label == "breakdown";
        const auto& chords = is_b ? chords_b : chords_a;
        const auto& basses = is_b ? bass_b : bass_a;
        auto shift = [&](std::vector<int> v) { for (auto& n : v) n += sec.key_shift; return v; };
        for (int k = 0; k < sec.bars; ++k, ++bar_index) {
            const double tb = t0 + bar_index * bar;
            const int at = (int) std::llround(tb * sr), len = (int) std::llround(bar * sr);
            f.downbeats.push_back((double) at / sr);
            const auto chord = shift(chords[(size_t) (k % 4)]);
            const int bass_note = basses[(size_t) (k % 4)] + sec.key_shift;
            auto beat_at = [&](double b) { return (int) std::llround((tb + b * beat) * sr); };
            const std::string& L = sec.label;
            if (L == "intro" || L == "breakdown" || L == "outro")
                detail::add_notes(f.other, at, len, sr, chord, L == "outro" ? 0.12f : 0.2f, 0.0);
            if (L == "verse") {
                for (int b = 0; b < 4; ++b) {
                    if (b % 2 == 0) detail::add_kick(f.drums, beat_at(b), sr);
                    else            detail::add_noise(f.drums, beat_at(b), sr, 0.4f, 0.025, false, st);
                }
                detail::add_notes(f.bass, at, len, sr, { bass_note }, 0.45f, 0.6);
                for (int b = 0; b < 4; ++b)
                    detail::add_notes(f.other, beat_at(b), (int) (beat * sr), sr, chord, 0.2f, 0.25);
                detail::add_voice(f.vocals, at, (int) (len * 0.9), sr, 220.0 * std::pow(2.0, sec.key_shift / 12.0));
            }
            if (L == "build") {
                const int per_beat = 2 << std::min(2, k / 2);                 // 2, 4, 8 hits per beat
                for (int h = 0; h < 4 * per_beat; ++h)
                    detail::add_noise(f.drums, beat_at((double) h / per_beat), sr, 0.15f + 0.25f * (float) (k + 1) / (float) sec.bars, 0.02, false, st);
                for (int h = 0; h < 16; ++h)
                    detail::add_noise(f.other, beat_at(h / 4.0), sr, 0.03f + 0.1f * (float) (k * 16 + h) / (float) (sec.bars * 16), 0.05, true, st);
                detail::add_notes(f.other, at, len, sr, chord, 0.15f, 0.0);
            }
            if (L == "drop") {
                for (int b = 0; b < 4; ++b) {
                    detail::add_kick(f.drums, beat_at(b), sr, 0.9f);
                    if (b % 2 == 1) detail::add_noise(f.drums, beat_at(b), sr, 0.45f, 0.025, false, st);
                    detail::add_notes(f.bass, beat_at(b), (int) (beat * sr), sr, { bass_note }, 0.5f, 0.3);
                }
                detail::add_notes(f.other, at, len, sr, chord, 0.35f, 0.0);
                detail::add_voice(f.vocals, at, (int) (len * 0.9), sr, 260.0 * std::pow(2.0, sec.key_shift / 12.0));
            }
            if (L == "breakdown")
                detail::add_voice(f.vocals, at, (int) (len * 0.9), sr, 200.0);
            if (L == "verse" || L == "drop" || L == "outro")
                for (int h = 0; h < 8; ++h)
                    detail::add_noise(f.drums, beat_at(h / 2.0), sr, L == "drop" ? 0.12f : 0.08f, 0.006, true, st);
            if (k == sec.fill_bar)                                            // one-bar fill on top
                for (int h = 0; h < 16; ++h)
                    detail::add_noise(f.drums, beat_at(h / 4.0), sr, 0.35f, 0.03, false, st);
        }
    }
    f.mix.makeCopyOf(f.drums);
    for (auto* b : { &f.bass, &f.other, &f.vocals })
        for (int c = 0; c < 2; ++c) f.mix.addFrom(c, 0, *b, c, 0, total);
    return f;
}

/** The standard test form: intro 4, verse 8, build 4, drop 8, breakdown 4, drop 8, outro 4. */
inline std::vector<SectionSpec> standard_form()
{
    return { { "intro", 4 }, { "verse", 8 }, { "build", 4 }, { "drop", 8 },
             { "breakdown", 4 }, { "drop", 8 }, { "outro", 4 } };
}

/** Slow pads with no percussion (a beatless intro or ambient piece). */
inline juce::AudioBuffer<float> beatless_pads(double seconds, double sr)
{
    juce::AudioBuffer<float> b(2, (int) std::llround(seconds * sr));
    b.clear();
    static const std::vector<std::vector<int>> chords = { { 57, 60, 64 }, { 53, 57, 60 }, { 60, 64, 67 }, { 55, 59, 62 } };
    const int len = (int) (3.7 * sr);                                // changes off any beat grid
    for (int k = 0; k * len < b.getNumSamples(); ++k)
        detail::add_notes(b, k * len, len, sr, chords[(size_t) (k % 4)], 0.25f, 0.0);
    return b;
}

} // namespace autoremix::test
