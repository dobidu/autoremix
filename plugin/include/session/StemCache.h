#pragma once
// Stem cache keyed by source content (plan 34.5-09, decision D8).
//   <root>/<sha256>/<separator_id>/{vocals,drums,bass,other}.wav + manifest.json
// A reopened session finds its stems here instead of separating again.
// Least-recently-used entries are evicted above a size cap; entries a live
// session points at are never evicted. Never throws.

#include "PluginTypes.h"
#include "session/SessionState.h"

#include <juce_core/juce_core.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace autoremix::session {

/** Paths every live session in this process points at (all instances).
 *  Temp cleanup and cache eviction keep anything at or under these paths. */
class LiveRefs {
public:
    static void set(const void* owner, std::set<std::string> paths)
    {
        std::lock_guard<std::mutex> lk(mutex());
        map()[owner] = std::move(paths);
    }
    static void remove(const void* owner)
    {
        std::lock_guard<std::mutex> lk(mutex());
        map().erase(owner);
    }
    static std::set<std::string> snapshot()
    {
        std::lock_guard<std::mutex> lk(mutex());
        std::set<std::string> all;
        for (auto& [_, s] : map()) all.insert(s.begin(), s.end());
        return all;
    }

private:
    static std::mutex& mutex() { static std::mutex m; return m; }
    static std::map<const void*, std::set<std::string>>& map()
    {
        static std::map<const void*, std::set<std::string>> m;
        return m;
    }
};

/** True if `dir` is one of `refs` or contains one of them. */
inline bool is_referenced(const juce::File& dir, const std::set<std::string>& refs)
{
    for (const auto& r : refs) {
        const juce::File f(r);
        if (f == dir || f.isAChildOf(dir)) return true;
    }
    return false;
}

inline const char* const kStemNames[4] = { "vocals", "drums", "bass", "other" };

inline autoremix::StemPaths stems_in(const juce::File& dir)
{
    autoremix::StemPaths p;
    auto at = [&](int i) { return std::filesystem::path(dir.getChildFile(juce::String(kStemNames[i]) + ".wav")
                                                            .getFullPathName().toStdString()); };
    p.vocals = at(0); p.drums = at(1); p.bass = at(2); p.other = at(3);
    p.valid  = true;
    for (int i = 0; i < 4; ++i)
        if (!dir.getChildFile(juce::String(kStemNames[i]) + ".wav").existsAsFile()) p.valid = false;
    return p;
}

class StemCache {
public:
    static constexpr int64_t kDefaultCap = 2LL * 1024 * 1024 * 1024;   // 2 GB

    /** <appdata>/autoremix/cache, or the absolute path in AUTOREMIX_CACHE_DIR
     *  (the tests use it to keep the user's cache clean). */
    static juce::File default_root()
    {
        const auto env = juce::SystemStats::getEnvironmentVariable("AUTOREMIX_CACHE_DIR", {});
        if (env.isNotEmpty() && juce::File::isAbsolutePath(env)) return juce::File(env);
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("autoremix").getChildFile("cache");
    }

    explicit StemCache(juce::File root = default_root(), int64_t cap = kDefaultCap)
        : root_(std::move(root)), cap_(cap) {}

    juce::File entry_dir(const std::string& sha256, const std::string& separator_id) const
    {
        return root_.getChildFile(juce::String(sha256)).getChildFile(juce::String(separator_id));
    }

    /** Stems for this content and separator, or nothing. A damaged entry is removed. */
    std::optional<autoremix::StemPaths> lookup(const std::string& sha256, const std::string& separator_id) const
    {
        if (sha256.empty() || separator_id.empty()) return std::nullopt;
        std::lock_guard<std::mutex> lk(mutex());
        const auto dir = entry_dir(sha256, separator_id);
        const auto manifest = read_manifest(dir);
        if (!manifest) return std::nullopt;
        if (!entry_intact(dir, *manifest)) {
            dir.deleteRecursively(false);
            return std::nullopt;
        }
        touch(dir, *manifest);
        auto p = stems_in(dir);
        p.source_hash  = sha256;
        p.separator_id = separator_id;
        p.from_cache   = true;
        return p;
    }

    /** Copies `src` stems into the cache, then evicts down to the cap. On
     *  success `out` points at the cached copies. */
    juce::Result store(const std::string& sha256, const std::string& separator_id,
                       const autoremix::StemPaths& src, autoremix::StemPaths& out,
                       const std::set<std::string>& protected_refs = LiveRefs::snapshot())
    {
        if (sha256.empty() || separator_id.empty() || !src.valid)
            return juce::Result::fail("nothing to cache");
        {
            std::lock_guard<std::mutex> lk(mutex());
            const auto dir = entry_dir(sha256, separator_id);
            dir.deleteRecursively(false);
            if (!dir.createDirectory().wasOk())
                return juce::Result::fail("cannot create " + dir.getFullPathName());

            nlohmann::json files = nlohmann::json::object();
            const std::filesystem::path* srcs[4] = { &src.vocals, &src.drums, &src.bass, &src.other };
            for (int i = 0; i < 4; ++i) {
                const juce::File from(juce::String(srcs[i]->string()));
                const auto to = dir.getChildFile(juce::String(kStemNames[i]) + ".wav");
                if (!from.existsAsFile() || !from.copyFileTo(to)) {
                    dir.deleteRecursively(false);
                    return juce::Result::fail("cannot copy " + from.getFullPathName());
                }
                files[kStemNames[i]] = to.getSize();
            }
            nlohmann::json m;
            m["source_sha256"] = sha256;
            m["separator_id"]  = separator_id;
            m["files"]         = files;
            m["last_used_ms"]  = juce::Time::currentTimeMillis();
            if (!write_manifest(dir, m)) {
                dir.deleteRecursively(false);
                return juce::Result::fail("cannot write manifest");
            }
            out = stems_in(dir);
            out.source_hash  = sha256;
            out.separator_id = separator_id;
        }
        auto keep = protected_refs;
        keep.insert(entry_dir(sha256, separator_id).getFullPathName().toStdString());
        evict(keep);
        return juce::Result::ok();
    }

    /** Removes least-recently-used entries until the cache fits the cap. */
    void evict(const std::set<std::string>& protected_refs = LiveRefs::snapshot()) const
    {
        std::lock_guard<std::mutex> lk(mutex());
        struct Entry { juce::File dir; int64_t bytes; int64_t last_used; };
        std::vector<Entry> entries;
        int64_t total = 0;
        for (const auto& hash_dir : root_.findChildFiles(juce::File::findDirectories, false)) {
            if (hash_dir.isSymbolicLink()) continue;
            for (const auto& dir : hash_dir.findChildFiles(juce::File::findDirectories, false)) {
                if (dir.isSymbolicLink()) continue;
                int64_t bytes = 0;
                for (const auto& f : dir.findChildFiles(juce::File::findFiles, false)) bytes += f.getSize();
                const auto m = read_manifest(dir);
                const int64_t used = m ? m->value("last_used_ms", (int64_t) 0) : 0;
                entries.push_back({ dir, bytes, used });
                total += bytes;
            }
        }
        std::sort(entries.begin(), entries.end(),
                  [](const Entry& x, const Entry& y) { return x.last_used < y.last_used; });
        for (const auto& e : entries) {
            if (total <= cap_) break;
            if (is_referenced(e.dir, protected_refs)) continue;
            if (e.dir.deleteRecursively(false)) {
                total -= e.bytes;
                auto parent = e.dir.getParentDirectory();
                if (parent.findChildFiles(juce::File::findFilesAndDirectories, false).isEmpty())
                    parent.deleteFile();
            }
        }
    }

    const juce::File& root() const { return root_; }

private:
    static std::mutex& mutex() { static std::mutex m; return m; }   // all caches in this process

    static std::optional<nlohmann::json> read_manifest(const juce::File& dir)
    {
        const auto f = dir.getChildFile("manifest.json");
        if (!f.existsAsFile()) return std::nullopt;
        auto j = nlohmann::json::parse(f.loadFileAsString().toStdString(), nullptr, false);
        if (j.is_discarded() || !j.is_object() || !j.contains("files")) return std::nullopt;
        return j;
    }

    static bool write_manifest(const juce::File& dir, const nlohmann::json& m)
    {
        const auto f = dir.getChildFile("manifest.json");
        juce::TemporaryFile tmp(f);
        if (!tmp.getFile().replaceWithText(juce::String(m.dump(2)))) return false;
        return tmp.overwriteTargetFileWithTemporary();
    }

    static bool entry_intact(const juce::File& dir, const nlohmann::json& m)
    {
        const auto& files = m["files"];
        for (const auto* name : kStemNames) {
            const auto f = dir.getChildFile(juce::String(name) + ".wav");
            if (!files.contains(name) || !f.existsAsFile()) return false;
            if (f.getSize() != files[name].get<int64_t>()) return false;
        }
        return true;
    }

    static void touch(const juce::File& dir, nlohmann::json m)
    {
        m["last_used_ms"] = juce::Time::currentTimeMillis();
        write_manifest(dir, m);
    }

    juce::File root_;
    int64_t    cap_;
};

} // namespace autoremix::session
