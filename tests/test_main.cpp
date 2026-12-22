// Catch2 entry point for autoremix_tests.
// JUCE's GUI subsystem is created lazily by tests that need it (see
// TestHelpers.h) and torn down here, before static destruction, so the JUCE
// leak detector and X11 shutdown run in a defined order.

#include <catch2/catch_session.hpp>

#include "TestHelpers.h"

#include <cstdlib>

int main(int argc, char* argv[])
{
    // Stem and analysis caches go to a test folder, never the user's cache.
    const auto cache = juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("autoremix_tests_cache");
#if defined(_WIN32)
    _putenv_s("AUTOREMIX_CACHE_DIR", cache.getFullPathName().toRawUTF8());
#else
    setenv("AUTOREMIX_CACHE_DIR", cache.getFullPathName().toRawUTF8(), 1);
#endif
    const int result = Catch::Session().run(argc, argv);
    autoremix::test::shutdown_gui();
    return result;
}
