#pragma once
// Phase 23-01 — Native time-stretch + pitch-shift wrapper around RubberBand.
// Header-only. Offline (whole-buffer) API for use by remix/mashup engines.
// Replaces librosa.effects.time_stretch + librosa.effects.pitch_shift used
// by the v3 Python sidecar.
//
// Quality (plan 37-03, TS-01): stretchers read the thread's stretch::Scope.
// Jobs open Quality::best around final renders and stem exports, which builds
// the R3 (finer) engine; previews, effect ops, the sample engine and anything
// outside a job stay on R2 (faster).

#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <rubberband/RubberBandStretcher.h>

namespace autoremix::dsp {

namespace stretch {

/** Stretch quality (plan 37-03, TS-01). fast = R2, best = R3. */
enum class Quality { fast, best };

namespace detail {
inline Quality& current()
{
    thread_local Quality q = Quality::fast;
    return q;
}
} // namespace detail

/** Quality of stretchers built on this thread with no forced quality. */
inline Quality current() { return detail::current(); }

/** RAII: sets the thread's stretch quality, restores the previous one. */
class Scope {
public:
    explicit Scope(Quality q) : prev_(detail::current()) { detail::current() = q; }
    ~Scope() { detail::current() = prev_; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    Quality prev_;
};

/** Test hook: stretchers built per engine version, all threads. */
struct Counts {
    std::atomic<int> r2{ 0 }, r3{ 0 };
    void reset() { r2 = 0; r3 = 0; }
};
inline Counts& counts()
{
    static Counts c;
    return c;
}

} // namespace stretch

class TimePitchStretcher {
public:
    /** `force` overrides the thread's stretch::Scope (effect ops and the
        sample engine pass Quality::fast: D14 keeps them on R2). */
    TimePitchStretcher(int sampleRate, int channels, std::optional<stretch::Quality> force = std::nullopt)
        : sampleRate_(sampleRate),
          channels_(channels),
          stretcher_(std::make_unique<RubberBand::RubberBandStretcher>(
              (size_t) sampleRate, (size_t) channels,
              options(force.value_or(stretch::current()))))
    {
        if (stretcher_->getEngineVersion() == 3) stretch::counts().r3++;
        else                                     stretch::counts().r2++;
    }

    /** RubberBand engine in use: 2 (R2, faster) or 3 (R3, finer). */
    int engine_version() const { return stretcher_->getEngineVersion(); }

    /** Time ratio = output duration / input duration (RubberBand semantics).
        ratio < 1.0 = output shorter (faster); ratio > 1.0 = output longer
        (slower). To move material from `src_bpm` to `target_bpm` use
        src_bpm / target_bpm (the inverse of librosa's `rate`). */
    void setTimeRatio(double ratio)
    {
        stretcher_->setTimeRatio(ratio);
    }

    /** Pitch scale. 1.0 = no shift; 2.0 = +octave; 0.5 = -octave. */
    void setPitchScale(double scale)
    {
        stretcher_->setPitchScale(scale);
    }

    /** Convenience: shift by semitones. Positive = up, negative = down. */
    void setPitchSemitones(double semitones)
    {
        setPitchScale(std::pow(2.0, semitones / 12.0));
    }

    /** Offline process: feeds the whole input buffer through RubberBand,
        returns the stretched + pitched output. Single-shot. */
    juce::AudioBuffer<float> process(const juce::AudioBuffer<float>& input)
    {
        const int   numInput  = input.getNumSamples();
        const int   ch        = std::min(channels_, input.getNumChannels());
        const size_t blockSize = 1024;

        // Tell RubberBand how much we'll feed it (helps offline planning)
        stretcher_->setExpectedInputDuration((size_t) numInput);

        // ── Study pass ────────────────────────────────────────────────────
        {
            std::vector<const float*> studyPtrs((size_t) ch);
            int pos = 0;
            while (pos < numInput) {
                const int remaining = numInput - pos;
                const int n = std::min((int) blockSize, remaining);
                for (int c = 0; c < ch; ++c)
                    studyPtrs[(size_t) c] = input.getReadPointer(c, pos);
                stretcher_->study(studyPtrs.data(), (size_t) n, n == remaining);
                pos += n;
            }
        }

        // ── Process pass ──────────────────────────────────────────────────
        // Collect output per-channel in std::vector then copy to AudioBuffer.
        std::vector<std::vector<float>> outCh((size_t) ch);

        std::vector<const float*> procPtrs((size_t) ch);
        std::vector<float*>       outPtrs ((size_t) ch);
        std::vector<std::vector<float>> outScratch((size_t) ch);
        for (int c = 0; c < ch; ++c) outScratch[(size_t) c].resize(blockSize * 4);

        int pos = 0;
        // RubberBand offline: available() returns -1 when all output has been
        // retrieved. Condition must be `> 0` not `!= 0` to avoid infinite spin
        // once the stretcher signals EOF with -1.
        while (pos < numInput || stretcher_->available() > 0) {
            // Feed input chunk if anything left
            if (pos < numInput) {
                const int remaining = numInput - pos;
                const int n = std::min((int) blockSize, remaining);
                for (int c = 0; c < ch; ++c)
                    procPtrs[(size_t) c] = input.getReadPointer(c, pos);
                stretcher_->process(procPtrs.data(), (size_t) n, n == remaining);
                pos += n;
            }

            // Pull any available output
            int avail = stretcher_->available();
            while (avail > 0) {
                const int n = std::min(avail, (int) outScratch[0].size());
                for (int c = 0; c < ch; ++c) outPtrs[(size_t) c] = outScratch[(size_t) c].data();
                const size_t got = stretcher_->retrieve(outPtrs.data(), (size_t) n);
                if (got == 0) break;  // retrieve made no progress — stop draining
                for (int c = 0; c < ch; ++c)
                    outCh[(size_t) c].insert(outCh[(size_t) c].end(),
                                             outScratch[(size_t) c].begin(),
                                             outScratch[(size_t) c].begin() + (long) got);
                avail = stretcher_->available();
            }
        }

        // Copy to juce::AudioBuffer<float>
        const int outNumSamples = ch > 0 ? (int) outCh[0].size() : 0;
        juce::AudioBuffer<float> output(channels_, outNumSamples);
        output.clear();
        for (int c = 0; c < ch; ++c)
            output.copyFrom(c, 0, outCh[(size_t) c].data(), outNumSamples);
        return output;
    }

private:
    static RubberBand::RubberBandStretcher::Options options(stretch::Quality q)
    {
        using RB = RubberBand::RubberBandStretcher;
        // fast = R2 (Faster): previews, effect ops, and every call outside a
        // final-render scope. Unchanged since Phase 23: golden renders rely on it.
        if (q == stretch::Quality::fast)
            return RB::OptionEngineFaster | RB::OptionProcessOffline;
        // best = R3 (Finer), channels together (keeps the stereo image):
        // final renders (plan 37-03, TS-01).
        return RB::OptionEngineFiner | RB::OptionProcessOffline | RB::OptionChannelsTogether;
    }

    int sampleRate_;
    int channels_;
    std::unique_ptr<RubberBand::RubberBandStretcher> stretcher_;
};

} // namespace autoremix::dsp
