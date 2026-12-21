#pragma once
// Session state owned by the processor (plan 34.5-09, REVIEW R-12).
// What the user loaded and made: source file(s) with a content hash, analysis
// results, stems, the last output. Saved in the plugin state next to the
// host parameters, so a reopened project or editor comes back where it was.
// UI-free; no JUCE GUI types.

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <string>

namespace autoremix::session {

/** State versions: 1 = host parameters only (34.5-08), 2 = + SESSION child. */
inline constexpr int kStateVersion = 2;

/** Size, modification time and SHA-256 of a file's content. */
struct FileStamp {
    std::string sha256;
    int64_t     size     = -1;
    int64_t     mtime_ms = 0;

    bool known() const { return !sha256.empty(); }
    bool operator==(const FileStamp&) const = default;
};

/** Reads size and time only (cheap). */
inline FileStamp quick_stamp(const juce::File& f)
{
    FileStamp s;
    if (!f.existsAsFile()) return s;
    s.size     = f.getSize();
    s.mtime_ms = f.getLastModificationTime().toMilliseconds();
    return s;
}

/** Streaming SHA-256 (FIPS 180-4). In-tree: juce_cryptography is not linked. */
class Sha256 {
public:
    void update(const uint8_t* p, size_t n)
    {
        len_ += n;
        while (n > 0) {
            const size_t take = std::min(n, (size_t) 64 - fill_);
            std::memcpy(buf_ + fill_, p, take);
            fill_ += take; p += take; n -= take;
            if (fill_ == 64) { block(buf_); fill_ = 0; }
        }
    }

    std::string hex()
    {
        const uint64_t bits = len_ * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (fill_ != 56) update(&zero, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; ++i) l[i] = (uint8_t) (bits >> (56 - 8 * i));
        update(l, 8);
        static const char* d = "0123456789abcdef";
        std::string out;
        for (uint32_t w : h_)
            for (int i = 28; i >= 0; i -= 4) out += d[(w >> i) & 0xf];
        return out;
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void block(const uint8_t* p)
    {
        static const uint32_t k[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t) p[4*i] << 24 | (uint32_t) p[4*i+1] << 16 | (uint32_t) p[4*i+2] << 8 | p[4*i+3];
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ (w[i-15] >> 3);
            const uint32_t s1 = rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], dd = h_[3], e = h_[4], f = h_[5], g = h_[6], hh = h_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = dd + t1; dd = c; c = b; b = a; a = t1 + t2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += dd; h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += hh;
    }

    uint32_t h_[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    uint8_t  buf_[64] {};
    size_t   fill_ = 0;
    uint64_t len_  = 0;
};

/** Hashes the whole file in 1 MB blocks. Call from a job, never on the
 *  message thread. `cancelled` (optional) stops early: no hash then. */
inline FileStamp stamp_file(const juce::File& f, const std::function<bool()>& cancelled = {})
{
    auto s = quick_stamp(f);
    if (s.size < 0) return s;
    juce::FileInputStream in(f);
    if (!in.openedOk()) return {};
    Sha256 h;
    juce::HeapBlock<uint8_t> block(1 << 20);
    for (;;) {
        if (cancelled && cancelled()) return {};
        const int n = in.read(block.get(), 1 << 20);
        if (n <= 0) break;
        h.update(block.get(), (size_t) n);
    }
    s.sha256 = h.hex();
    return s;
}

/** One loaded track (A, or B in a mashup). */
struct TrackSession {
    std::string path;            // source audio file
    FileStamp   stamp;           // of the source when it was loaded
    float       bpm = 0.0f;      // 0 = unknown
    std::string key;
    std::string separator_id;    // stems were made with this separator
    std::string stems_dir;       // folder holding vocals/drums/bass/other.wav

    bool empty() const { return path.empty(); }
    bool operator==(const TrackSession&) const = default;
};

struct Session {
    TrackSession a, b;
    std::string  output_path;        // last render (remix or mashup)
    bool         output_is_mashup = false;

    bool empty() const { return a.empty() && b.empty() && output_path.empty(); }
    bool operator==(const Session&) const = default;

    /** Files and folders this session points at (kept by temp cleanup and cache eviction). */
    std::set<std::string> referenced_paths() const
    {
        std::set<std::string> out;
        for (const auto* p : { &a.stems_dir, &b.stems_dir, &output_path, &a.path, &b.path })
            if (!p->empty()) out.insert(*p);
        if (!output_path.empty())
            out.insert(juce::File(output_path).getParentDirectory().getFullPathName().toStdString());
        return out;
    }
};

inline const juce::Identifier kSessionTag { "SESSION" };
inline const juce::Identifier kTrackTag   { "TRACK" };

namespace detail {

inline juce::ValueTree track_to_tree(const TrackSession& t, const char* which)
{
    juce::ValueTree v(kTrackTag);
    v.setProperty("which",        which, nullptr);
    v.setProperty("path",         juce::String(t.path), nullptr);
    v.setProperty("sha256",       juce::String(t.stamp.sha256), nullptr);
    v.setProperty("size",         juce::String((juce::int64) t.stamp.size), nullptr);
    v.setProperty("mtime_ms",     juce::String((juce::int64) t.stamp.mtime_ms), nullptr);
    v.setProperty("bpm",          juce::String(t.bpm, 3), nullptr);
    v.setProperty("key",          juce::String(t.key), nullptr);
    v.setProperty("separator_id", juce::String(t.separator_id), nullptr);
    v.setProperty("stems_dir",    juce::String(t.stems_dir), nullptr);
    return v;
}

inline TrackSession track_from_tree(const juce::ValueTree& v)
{
    TrackSession t;
    if (!v.isValid()) return t;
    t.path           = v.getProperty("path").toString().toStdString();
    t.stamp.sha256   = v.getProperty("sha256").toString().toStdString();
    t.stamp.size     = v.getProperty("size", "-1").toString().getLargeIntValue();
    t.stamp.mtime_ms = v.getProperty("mtime_ms", "0").toString().getLargeIntValue();
    t.bpm            = v.getProperty("bpm", "0").toString().getFloatValue();
    t.key            = v.getProperty("key").toString().toStdString();
    t.separator_id   = v.getProperty("separator_id").toString().toStdString();
    t.stems_dir      = v.getProperty("stems_dir").toString().toStdString();
    return t;
}

} // namespace detail

/** Every value is written as a string, so a save → load → save is byte-identical. */
inline juce::ValueTree to_tree(const Session& s)
{
    juce::ValueTree v(kSessionTag);
    v.setProperty("output_path",      juce::String(s.output_path), nullptr);
    v.setProperty("output_is_mashup", s.output_is_mashup ? "1" : "0", nullptr);
    v.appendChild(detail::track_to_tree(s.a, "a"), nullptr);
    v.appendChild(detail::track_to_tree(s.b, "b"), nullptr);
    return v;
}

inline Session from_tree(const juce::ValueTree& v)
{
    Session s;
    if (!v.hasType(kSessionTag)) return s;
    s.output_path      = v.getProperty("output_path").toString().toStdString();
    s.output_is_mashup = v.getProperty("output_is_mashup").toString() == "1";
    s.a = detail::track_from_tree(v.getChildWithProperty("which", "a"));
    s.b = detail::track_from_tree(v.getChildWithProperty("which", "b"));
    return s;
}

/** Splits a saved plugin state into its parameter tree and session.
 *  Version 1 (or none) has no session; a version newer than this build loads
 *  what it can and logs a warning. The returned tree no longer holds SESSION. */
inline Session take_session(juce::ValueTree& state)
{
    const int version = (int) state.getProperty("state_version", 1);
    if (version > kStateVersion)
        juce::Logger::writeToLog("AutoRemix: plugin state version " + juce::String(version)
                                 + " is newer than this build (" + juce::String(kStateVersion)
                                 + "); loading what it knows");
    Session s;
    auto node = state.getChildWithName(kSessionTag);
    if (node.isValid()) {
        if (version >= 2) s = from_tree(node);
        state.removeChild(node, nullptr);
    }
    return s;
}

// ── Restore decision ─────────────────────────────────────────────────────────

/** What the editor finds when it opens on a saved session. */
struct RestoreFacts {
    bool has_file        = false;   // session names a source file
    bool file_exists     = false;
    bool file_same       = false;   // its content matches the stored hash
    bool stems_valid     = false;   // track A stems on disk
    bool output_exists   = false;
    bool output_mashup   = false;
    bool b_stems_valid   = false;   // track B stems on disk (mashup)
};

enum class RestoreTarget {
    Empty,          // nothing to restore
    Relink,         // source file missing: ask the user
    NewFile,        // source file changed: load it as a new file
    FileLoaded,     // Empty screen with the file and its analysis
    StemsReady,
    RemixDone,
    MashupDone,
};

/** Furthest valid screen for a saved session (decision D8). */
inline RestoreTarget restore_target(const RestoreFacts& f)
{
    if (!f.has_file)    return RestoreTarget::Empty;
    if (!f.file_exists) return RestoreTarget::Relink;
    if (!f.file_same)   return RestoreTarget::NewFile;
    if (!f.stems_valid) return RestoreTarget::FileLoaded;
    if (f.output_exists) {
        if (!f.output_mashup) return RestoreTarget::RemixDone;
        if (f.b_stems_valid)  return RestoreTarget::MashupDone;
    }
    return RestoreTarget::StemsReady;
}

} // namespace autoremix::session
