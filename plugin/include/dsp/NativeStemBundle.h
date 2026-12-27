#pragma once
// NativeStemBundle — a folder of WAVs a DAW lines up at zero (plan 37-02,
// EX-01): the mix and one file per stem, all the same length, the same format,
// the render's markers / tempo / key, bext time reference 0.
//
// The files go to a hidden temp folder next to the destination, which is
// renamed to "<base> stems" (or "<base> stems (2)", ...) only when every file
// is written: a failed or cancelled export leaves nothing behind.

#include "NativeWavWriter.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace autoremix::dsp::stems {

struct NamedBuffer {
    std::string              name;     // "mix", "vocals", "A drums", "fx", ...
    juce::AudioBuffer<float> buffer;
};

struct BundleResult {
    bool                    ok = false;
    std::string             error;
    juce::File              folder;
    std::vector<juce::File> files;
};

/** The first of "<base> stems", "<base> stems (2)", ... that does not exist in `parent`. */
inline juce::File free_folder(const juce::File& parent, const juce::String& base)
{
    const juce::String stem = base + " stems";
    auto f = parent.getChildFile(stem);
    for (int i = 2; f.exists(); ++i)
        f = parent.getChildFile(stem + " (" + juce::String(i) + ")");
    return f;
}

/** Pads every buffer with zeros to the longest one (channels to the most). */
inline void pad_to_longest(std::vector<NamedBuffer>& files)
{
    int len = 0, chans = 0;
    for (const auto& f : files) {
        len = std::max(len, f.buffer.getNumSamples());
        chans = std::max(chans, f.buffer.getNumChannels());
    }
    for (auto& f : files) {
        const int n = f.buffer.getNumSamples(), c = f.buffer.getNumChannels();
        if (n == len && c == chans) continue;
        juce::AudioBuffer<float> p(chans, len);
        p.clear();
        for (int ch = 0; ch < chans && c > 0; ++ch)
            p.copyFrom(ch, 0, f.buffer, std::min(ch, c - 1), 0, n);
        f.buffer = std::move(p);
    }
}

/** Writes the bundle into `parent` (which must be a folder). The buffers are
 *  written as they are: the caller has already applied the output stage. */
inline BundleResult write_bundle(const juce::File& parent, const juce::String& base,
                                 std::vector<NamedBuffer> files, double sr, const wav::WavOptions& opts)
{
    BundleResult r;
    if (files.empty()) { r.error = "Nothing to export"; return r; }
    if (!parent.isDirectory()) { r.error = "Export folder not found: " + parent.getFullPathName().toStdString(); return r; }

    pad_to_longest(files);

    const auto tmp = parent.getNonexistentChildFile(".autoremix_stems_tmp", "", false);
    if (!tmp.createDirectory().wasOk()) {
        r.error = "Could not create a folder in " + parent.getFullPathName().toStdString();
        return r;
    }
    std::vector<juce::String> names;
    for (const auto& f : files) {
        const juce::String name = base + " - " + juce::String::fromUTF8(f.name.c_str()) + ".wav";
        if (!wav::write(tmp.getChildFile(name), f.buffer, sr, opts)) {
            tmp.deleteRecursively();
            r.error = "WAV write failed: " + name.toStdString();
            return r;
        }
        names.push_back(name);
    }

    const auto dest = free_folder(parent, base);
    if (!tmp.moveFileTo(dest)) {
        tmp.deleteRecursively();
        r.error = "Could not rename the stem folder to " + dest.getFullPathName().toStdString();
        return r;
    }
    r.ok = true;
    r.folder = dest;
    for (const auto& n : names) r.files.push_back(dest.getChildFile(n));
    return r;
}

} // namespace autoremix::dsp::stems
