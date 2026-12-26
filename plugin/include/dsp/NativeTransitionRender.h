#pragma once
// Sequential A→B transition render (plan 36-02): STUB for the red run.
// Included by NativeMashupEngine.h after MashupParams, MashupResult and
// mashup_detail; do not include it on its own.

#include "dsp/NativeTransitions.h"

namespace autoremix::dsp::engines {

inline MashupResult mashup_transition(const separators::NativeStems& a, const separators::NativeStems& b,
                                      double sr, const MashupParams& p)
{
    (void) a; (void) b; (void) sr; (void) p;
    return {};
}

} // namespace autoremix::dsp::engines
