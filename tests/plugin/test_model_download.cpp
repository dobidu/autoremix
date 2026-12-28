// Model download without cpr (REVIEW R-29; plan 34.5-07).
//
// download_with_progress streams a URL to a file. A local file:// URL keeps
// the test offline; an unreachable local port checks the failure path.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/ModelDownloader.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace models = autoremix::dsp::models;

namespace {

juce::File scratch(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests")
                 .getChildFile(name);
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

} // namespace

TEST_CASE("Model download streams a URL to a file with progress", "[download][R-29]")
{
    const auto dir = scratch("download");
    const auto src = dir.getChildFile("source.bin");
    juce::MemoryBlock data(5 * 1024 * 1024 + 123);
    juce::Random rnd(1234);
    rnd.fillBitsRandomly(data.getData(), data.getSize());
    REQUIRE(src.replaceWithData(data.getData(), data.getSize()));

    const auto out = dir.getChildFile("out.bin");
    std::vector<double> progress;
    const bool ok = models::detail::download_with_progress(
        juce::URL(src).toString(false).toStdString(), out,
        [&progress](double p) { progress.push_back(p); });

    REQUIRE(ok);
    juce::MemoryBlock got;
    REQUIRE(out.loadFileAsData(got));
    CHECK(got == data);

    REQUIRE(!progress.empty());
    for (size_t i = 1; i < progress.size(); ++i)
        CHECK(progress[i] >= progress[i - 1]);
    CHECK(progress.back() == 1.0);
}

TEST_CASE("Model download fails cleanly on an unreachable host", "[download][R-29]")
{
    const auto dir = scratch("download_fail");
    const auto out = dir.getChildFile("out.bin");
    bool ok = true;
    CHECK_NOTHROW(ok = models::detail::download_with_progress(
                      "http://127.0.0.1:9/htdemucs.onnx", out, {}));
    CHECK_FALSE(ok);
}

// ── Plan 37-04 (ST-01): fp16-weights model ──────────────────────────────────

TEST_CASE("ST-01: the fp16 model has its own cache file", "[download][ST-01]")
{
    const auto p = models::htdemucs_cache_path();
    CHECK(p.getFileName() == "htdemucs_fp16.onnx");
    CHECK(p.getParentDirectory().getFileName() == "models");
    CHECK(juce::String(models::kHtdemucsURL).endsWith("/htdemucs_fp16.onnx"));
    CHECK(juce::String(models::kHtdemucsSHA256).length() == 64);
}

TEST_CASE("ST-01: size bounds accept the fp16 model and reject the old fp32 one", "[download][ST-01]")
{
    const std::int64_t mid = (models::kHtdemucsMinBytes + models::kHtdemucsMaxBytes) / 2;
    CHECK(models::size_plausible(mid));
    CHECK_FALSE(models::size_plausible(370081531));          // the v4 fp32 file
    CHECK_FALSE(models::size_plausible(10LL * 1024 * 1024));  // truncated
    CHECK(models::kHtdemucsMaxBytes < 300LL * 1024 * 1024);
}

TEST_CASE("ST-01: the legacy fp32 cache file is removed, the fp16 one kept", "[download][ST-01]")
{
    const auto dir = scratch("legacy");
    const auto old_file = dir.getChildFile("htdemucs.onnx");
    const auto new_file = dir.getChildFile("htdemucs_fp16.onnx");
    REQUIRE(old_file.replaceWithText("old"));
    REQUIRE(new_file.replaceWithText("new"));
    CHECK(models::remove_legacy_model(dir));
    CHECK_FALSE(old_file.exists());
    CHECK(new_file.existsAsFile());
    // Nothing left to remove: still fine.
    CHECK(models::remove_legacy_model(dir));
}
