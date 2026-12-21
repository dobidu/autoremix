#pragma once
// Temp job-dir cleanup (plan 34.5-09, decision D8).
// Job outputs live in <tmp>/autoremix/<kind>/<job>/. At processor start, a
// background job deletes job dirs older than max_age that no live session
// references. Nothing outside <root>/<kind>/<job> is touched, and symbolic
// links are never followed.

#include "session/StemCache.h"   // LiveRefs, is_referenced

#include <juce_core/juce_core.h>

#include <set>
#include <string>

namespace autoremix::session {

inline juce::File temp_root()
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("autoremix");
}

inline constexpr int kTempMaxAgeDays = 7;

/** Deletes <root>/<kind>/<job> dirs last modified before now - max_age and not
 *  referenced. Returns how many were deleted. */
inline int cleanup_temp(const juce::File& root, juce::RelativeTime max_age,
                        const std::set<std::string>& referenced,
                        juce::Time now = juce::Time::getCurrentTime())
{
    if (!root.isDirectory() || root.isSymbolicLink()) return 0;
    const auto cutoff = now - max_age;
    int deleted = 0;
    for (const auto& kind : root.findChildFiles(juce::File::findDirectories, false)) {
        if (kind.isSymbolicLink()) continue;
        for (const auto& job : kind.findChildFiles(juce::File::findDirectories, false)) {
            if (job.isSymbolicLink()) continue;
            if (job.getLastModificationTime() >= cutoff) continue;
            if (is_referenced(job, referenced)) continue;
            if (job.deleteRecursively(false)) ++deleted;
        }
    }
    return deleted;
}

} // namespace autoremix::session
