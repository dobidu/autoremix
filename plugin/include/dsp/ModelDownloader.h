#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ModelDownloader — Phase 26-02
//
// First-launch download of htdemucs.onnx into the user cache dir.
// SHA256-verified, retried up to 3 times. If the cached file exists and
// the SHA matches the pinned constant, ensure_htdemucs() returns
// immediately without touching the network.
//
// Public API:
//   autoremix::dsp::models::DownloadStatus
//   autoremix::dsp::models::htdemucs_cache_path() → juce::File
//   autoremix::dsp::models::ensure_htdemucs(progress_cb) → DownloadStatus
//
// Hosting URL + SHA256 of the ONNX file are pinned compile-time
// constants. To bump the model, regenerate via tools/export_demucs_onnx.py,
// upload to a new release tag, and update both constants.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <juce_core/juce_core.h>
#include <juce_cryptography/juce_cryptography.h>

namespace autoremix::dsp::models {

// Hosting URL — pinned to a specific release tag so old plugin
// versions keep finding their model even after the next ship.
inline constexpr const char* kHtdemucsURL =
    "https://github.com/dobidu/autoremix/releases/download/"
    "v4.0.0-models/htdemucs.onnx";

// SHA256 of the .onnx file produced by tools/export_demucs_onnx.py
// at Phase 26-01.
inline constexpr const char* kHtdemucsSHA256 =
    "83a570fb273a411348a94564fb726d67b483f6c30f09fb95d1d7ef4dacc17c36";

// Sanity-check file-size bound. Catches truncated downloads quickly
// before running an SHA256 over hundreds of MB.
inline constexpr std::int64_t kHtdemucsMinBytes = 300LL * 1024 * 1024;   // 300 MB
inline constexpr std::int64_t kHtdemucsMaxBytes = 450LL * 1024 * 1024;   // 450 MB

/** True when `bytes` is within the model's size bounds (plan 37-04). */
inline bool size_plausible(std::int64_t bytes)
{
    return bytes >= kHtdemucsMinBytes && bytes <= kHtdemucsMaxBytes;
}

/** 37-04 red stub: removes nothing yet. */
inline bool remove_legacy_model(const juce::File& dir)
{
    (void) dir;
    return false;
}

struct DownloadStatus {
    bool         ok = false;
    juce::String error;
    juce::File   path;
};

inline juce::File htdemucs_cache_path()
{
    return juce::File::getSpecialLocation(
               juce::File::userApplicationDataDirectory)
           .getChildFile("autoremix")
           .getChildFile("models")
           .getChildFile("htdemucs.onnx");
}

namespace detail {

inline juce::String sha256_of_file(const juce::File& f)
{
    juce::FileInputStream stream(f);
    if (!stream.openedOk())
        return {};
    juce::SHA256 hash(stream);
    return hash.toHexString();
}

inline bool size_is_plausible(const juce::File& f)
{
    const auto sz = f.getSize();
    return sz >= kHtdemucsMinBytes && sz <= kHtdemucsMaxBytes;
}

// Streaming download via juce::URL (34.5-07, R-29): NSURLSession on macOS,
// WinINet on Windows, the system libcurl on Linux. No bundled curl/OpenSSL.
// Writes straight to `out_file` and reports the fraction done when the size
// is known; returns false on any network, HTTP or file error.
inline bool download_with_progress(
    const std::string& url,
    const juce::File&  out_file,
    std::function<void(double)> progress_cb)
{
    int status_code = 0;
    const auto opts = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                          .withConnectionTimeoutMs(15000)
                          .withNumRedirectsToFollow(8)
                          .withStatusCode(&status_code);
    std::unique_ptr<juce::InputStream> in;
    try {
        in = juce::URL(juce::String(url)).createInputStream(opts);
    } catch (...) {
        return false;
    }
    if (in == nullptr)
        return false;
    // file:// streams have no HTTP status; anything else must be 2xx.
    if (status_code != 0 && (status_code < 200 || status_code >= 300))
        return false;

    out_file.deleteFile();
    juce::FileOutputStream out(out_file);
    if (!out.openedOk())
        return false;

    const std::int64_t total = in->getTotalLength();
    std::int64_t done = 0;
    juce::HeapBlock<char> chunk(1 << 20);
    for (;;) {
        const int n = in->read(chunk.get(), 1 << 20);
        if (n < 0) return false;
        if (n == 0) {
            if (in->isExhausted()) break;
            continue;
        }
        if (!out.write(chunk.get(), (size_t) n))
            return false;
        done += n;
        if (progress_cb && total > 0)
            progress_cb(std::min(1.0, (double) done / (double) total));
    }
    out.flush();
    if (out.getStatus().failed())
        return false;
    if (total > 0 && done != total)
        return false;
    if (progress_cb && total <= 0)
        progress_cb(1.0);
    return true;
}

} // namespace detail

inline DownloadStatus
ensure_htdemucs(std::function<void(double)> progress_cb = {})
{
    DownloadStatus status;
    status.path = htdemucs_cache_path();

    // Fast path: cached + valid.
    if (status.path.existsAsFile()
        && detail::size_is_plausible(status.path)
        && detail::sha256_of_file(status.path).equalsIgnoreCase(kHtdemucsSHA256))
    {
        status.ok = true;
        return status;
    }

    // Cached but corrupted / wrong SHA → wipe and re-download.
    if (status.path.existsAsFile())
        status.path.deleteFile();

    auto dir = status.path.getParentDirectory();
    if (!dir.exists() && !dir.createDirectory().wasOk()) {
        status.error = "Could not create model cache directory: "
                       + dir.getFullPathName();
        return status;
    }

    juce::File tmp = status.path.getSiblingFile("htdemucs.onnx.tmp");

    for (int attempt = 0; attempt < 3; ++attempt) {
        tmp.deleteFile();

        const bool got = detail::download_with_progress(
            kHtdemucsURL, tmp, progress_cb);

        if (got
            && detail::size_is_plausible(tmp)
            && detail::sha256_of_file(tmp).equalsIgnoreCase(kHtdemucsSHA256))
        {
            tmp.moveFileTo(status.path);
            status.ok = true;
            return status;
        }

        // Attempt failed — clean up and retry.
        tmp.deleteFile();
    }

    status.error = "Download failed after 3 attempts (URL=" +
                   juce::String(kHtdemucsURL) + ")";
    return status;
}

} // namespace autoremix::dsp::models
