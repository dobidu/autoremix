#pragma once
// Analysis cache (plan 35-01, decision D9): <cache>/<sha256>/analysis.json,
// next to the stem cache entries for the same content. Results of another
// analysis version, or unreadable JSON, are misses. Never throws.

#include "dsp/NativeTrackAnalysis.h"
#include "session/StemCache.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <string>

namespace autoremix::session {

class AnalysisCache {
public:
    explicit AnalysisCache(juce::File root = StemCache::default_root()) : root_(std::move(root)) {}

    juce::File file_for(const std::string& sha256) const
    {
        return root_.getChildFile(juce::String(sha256)).getChildFile("analysis.json");
    }

    std::optional<autoremix::dsp::analysis::TrackAnalysis> lookup(const std::string& sha256) const
    {
        if (sha256.empty()) return std::nullopt;
        const auto f = file_for(sha256);
        if (!f.existsAsFile()) return std::nullopt;
        auto j = nlohmann::json::parse(f.loadFileAsString().toStdString(), nullptr, false);
        if (j.is_discarded()) return std::nullopt;
        return autoremix::dsp::analysis::from_json(j);
    }

    juce::Result store(const std::string& sha256, const autoremix::dsp::analysis::TrackAnalysis& a) const
    {
        if (sha256.empty() || !a.valid()) return juce::Result::fail("nothing to cache");
        const auto f = file_for(sha256);
        if (!f.getParentDirectory().createDirectory().wasOk())
            return juce::Result::fail("cannot create " + f.getParentDirectory().getFullPathName());
        juce::TemporaryFile tmp(f);
        if (!tmp.getFile().replaceWithText(juce::String(autoremix::dsp::analysis::to_json(a).dump())))
            return juce::Result::fail("cannot write " + tmp.getFile().getFullPathName());
        if (!tmp.overwriteTargetFileWithTemporary())
            return juce::Result::fail("cannot replace " + f.getFullPathName());
        return juce::Result::ok();
    }

private:
    juce::File root_;
};

} // namespace autoremix::session
