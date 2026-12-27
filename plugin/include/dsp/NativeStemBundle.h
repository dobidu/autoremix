#pragma once
// Stem export bundle (plan 37-02, EX-01): STUB for the red tests.

#include "NativeWavWriter.h"

#include <string>
#include <utility>
#include <vector>

namespace autoremix::dsp::stems {

struct NamedBuffer {
    std::string              name;
    juce::AudioBuffer<float> buffer;
};

struct BundleResult {
    bool                    ok = false;
    std::string             error;
    juce::File              folder;
    std::vector<juce::File> files;
};

inline BundleResult write_bundle(const juce::File&, const juce::String&, std::vector<NamedBuffer>,
                                 double, const wav::WavOptions&)
{
    BundleResult r;
    r.error = "not implemented";
    return r;
}

} // namespace autoremix::dsp::stems
