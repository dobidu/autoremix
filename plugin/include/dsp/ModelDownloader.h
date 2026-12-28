#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ModelDownloader — Phase 26-02
//
// First-launch download of htdemucs_fp16.onnx into the user cache dir
// (plan 37-04: the fp16-weights model, 185.6 MB instead of 370 MB; stems
// within -69.8 dB of the fp32 model's, see tools/convert_fp16_weights.py).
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
// constants. To bump the model: export with tools/export_demucs_onnx.py,
// convert with tools/convert_fp16_weights.py, upload to a new
// vX.Y.Z-models release tag, and update the URL, SHA-256 and size bounds.
// The fp32 file of older versions (htdemucs.onnx) is deleted from the cache
// once the fp16 one is verified.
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
    "v5.0.0-models/htdemucs_fp16.onnx";

// SHA256 of tools/convert_fp16_weights.py's output for the Phase 26-01
// export (185 613 583 bytes; plan 37-04).
inline constexpr const char* kHtdemucsSHA256 =
    "d326162faa76d8b00d9ada21ac622c78854d3f12b9ecbf892382518afc45e243";

// Sanity-check file-size bound. Catches truncated downloads quickly
// before running an SHA256 over hundreds of MB.
// About ±20 % around the fp16 file (177 MiB); the old 370 MB fp32 file is out.
inline constexpr std::int64_t kHtdemucsMinBytes = 140LL * 1024 * 1024;   // 140 MiB
inline constexpr std::int64_t kHtdemucsMaxBytes = 215LL * 1024 * 1024;   // 215 MiB

/** True when `bytes` is within the model's size bounds (plan 37-04). */
inline bool size_plausible(std::int64_t bytes)
{
    return bytes >= kHtdemucsMinBytes && bytes <= kHtdemucsMaxBytes;
}

/** Deletes the fp32 model older versions cached in `dir` (htdemucs.onnx and
 *  its .tmp). True when nothing of it is left; never touches the fp16 file. */
inline bool remove_legacy_model(const juce::File& dir)
{
    bool ok = true;
    for (const char* name : { "htdemucs.onnx", "htdemucs.onnx.tmp" }) {
        const auto f = dir.getChildFile(name);
        if (f.existsAsFile()) ok = f.deleteFile() && ok;
    }
    return ok;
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
           .getChildFile("htdemucs_fp16.onnx");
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
    return size_plausible(sz);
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
        remove_legacy_model(status.path.getParentDirectory());   // best effort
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

    juce::File tmp = status.path.getSiblingFile("htdemucs_fp16.onnx.tmp");

    for (int attempt = 0; attempt < 3; ++attempt) {
        tmp.deleteFile();

        const bool got = detail::download_with_progress(
            kHtdemucsURL, tmp, progress_cb);

        if (got
            && detail::size_is_plausible(tmp)
            && detail::sha256_of_file(tmp).equalsIgnoreCase(kHtdemucsSHA256))
        {
            tmp.moveFileTo(status.path);
            remove_legacy_model(dir);   // best effort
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
