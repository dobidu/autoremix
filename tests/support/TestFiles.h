#pragma once

// Scratch files for tests that need real audio files on disk.

#include <juce_audio_formats/juce_audio_formats.h>

#include <memory>
#include <utility>

namespace autoremix::test {

/** Fresh empty directory under the system temp dir for one test. */
inline juce::File scratch_dir(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests")
                 .getChildFile(name);
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

/** Write `buf` as a 24-bit WAV. */
inline bool write_wav(const juce::File& f, const juce::AudioBuffer<float>& buf, double sr)
{
    f.deleteFile();
    auto os = f.createOutputStream();
    if (!os) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(os.get(), sr, (unsigned) buf.getNumChannels(), 24, {}, 0));
    if (!w) return false;
    os.release();
    return w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
}

/** Read a whole file; returns an empty buffer and 0 Hz on failure. */
inline std::pair<juce::AudioBuffer<float>, double> read_wav(juce::AudioFormatManager& fmt,
                                                            const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return { {}, 0.0 };
    juce::AudioBuffer<float> b((int) r->numChannels, (int) r->lengthInSamples);
    r->read(&b, 0, (int) r->lengthInSamples, 0, true, true);
    return { std::move(b), r->sampleRate };
}

} // namespace autoremix::test
