#pragma once
// Save as Preset (plan 34.5-08).
//
// A saved preset is a small JSON file in the user modes dir that names the
// preset it was made from ("base") and stores the parameter values and chop
// mode. The loader copies the base's engine, effects and structure back in
// (presets::detail::resolve_derived), so a saved preset renders exactly like
// its base with those values, for every engine kind.

#include "PluginTypes.h"
#include "dsp/NativePresetTypes.h"
#include "params/ParamSpec.h"

#include <juce_core/juce_core.h>
#include <nlohmann/json.hpp>

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace autoremix::dsp::presets {

/** Lower-case slug of `name`, suffixed _2, _3, … until no loaded preset uses it. */
inline std::string unique_preset_id(std::string_view name, const std::vector<NativeRemixPreset>& existing)
{
    std::string slug;
    for (char c : name) {
        const auto u = (unsigned char) c;
        if (std::isalnum(u)) slug += (char) std::tolower(u);
        else if (!slug.empty() && slug.back() != '_') slug += '_';
    }
    while (!slug.empty() && slug.back() == '_') slug.pop_back();
    if (slug.empty()) slug = "preset";

    auto taken = [&existing](const std::string& id) {
        for (const auto& p : existing) if (p.id == id) return true;
        return false;
    };
    if (!taken(slug)) return slug;
    for (int n = 2;; ++n) {
        const auto candidate = slug + "_" + std::to_string(n);
        if (!taken(candidate)) return candidate;
    }
}

inline nlohmann::json user_preset_json(const NativeRemixPreset& base, const autoremix::RemixParams& p,
                                       const std::string& name, const std::string& id)
{
    namespace P = autoremix::params;
    const int mode = (p.chop_mode >= 0 && p.chop_mode < P::kNumChopModes) ? p.chop_mode : 0;
    return {
        { "id",          id },
        { "version",     "1.0" },
        { "name",        name },
        { "author",      "User" },
        { "description", "Saved from " + base.name },
        { "base",        base.base_id.empty() ? base.id : base.base_id },
        { "params", {
            { "tempo_factor",       p.tempo_factor },
            { "pitch_shift_semi",   p.pitch_shift_semi },
            { "reverb_mix",         p.reverb_mix },
            { "chop_interval_ms",   base.baseline.chop_interval_ms },
            { "bass_boost_db",      p.bass_boost_db },
            { "drums_tempo_factor", p.drums_tempo_factor },
        } },
        { "chop", { { "mode", P::kChopModeNames[(size_t) mode] }, { "beats", p.chop_beats } } },
    };
}

/** Writes `<dir>/<id>.json` atomically. Never throws. */
inline juce::Result write_user_preset(const NativeRemixPreset& base, const autoremix::RemixParams& p,
                                      const std::string& name, const std::string& id,
                                      const juce::File& dir)
{
    try {
        if (!dir.isDirectory() && !dir.createDirectory().wasOk())
            return juce::Result::fail("Cannot create " + dir.getFullPathName());
        if (!dir.isDirectory())
            return juce::Result::fail(dir.getFullPathName() + " is not a folder");

        const auto target = dir.getChildFile(juce::String(id) + ".json");
        juce::TemporaryFile tmp(target);
        if (!tmp.getFile().replaceWithText(juce::String(user_preset_json(base, p, name, id).dump(2))))
            return juce::Result::fail("Cannot write " + tmp.getFile().getFullPathName());
        if (!tmp.overwriteTargetFileWithTemporary())
            return juce::Result::fail("Cannot replace " + target.getFullPathName());
        return juce::Result::ok();
    } catch (const std::exception& e) {
        return juce::Result::fail(juce::String("Preset not saved: ") + e.what());
    }
}

} // namespace autoremix::dsp::presets
