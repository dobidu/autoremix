#pragma once
// STUB for the red run of 34.5-06 (replaced by the real implementation).
#include <cstdint>
#include <string_view>
#include <vector>
#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp::ar_rand {

class Rng {
public:
    explicit Rng(std::uint64_t) {}
    std::uint64_t next_u64() { return 0; }
    double uniform01() { return 0.0; }
    double uniform(double a, double) { return a; }
    std::uint64_t bounded(std::uint64_t) { return 0; }
};

template <class T>
void shuffle(std::vector<T>&, Rng&) {}

inline std::uint64_t hash_string(std::string_view) { return 0; }
inline std::uint64_t content_seed(const juce::AudioBuffer<float>&) { return 0; }

} // namespace autoremix::dsp::ar_rand
