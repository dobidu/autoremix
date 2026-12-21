// Session state, stem cache and temp cleanup (plan 34.5-09, REVIEW R-12).

#include <catch2/catch_test_macros.hpp>

#include "session/SessionState.h"
#include "session/StemCache.h"
#include "session/TempCleanup.h"
#include "dsp/NativePresetLoaders.h"

#include <nlohmann/json.hpp>

namespace S   = autoremix::session;
namespace pre = autoremix::dsp::presets;

namespace {

/** Fresh scratch folder under the temp dir, removed at scope exit. */
struct Scratch {
    juce::File dir;
    explicit Scratch(const juce::String& name)
        : dir(juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("autoremix_tests_session").getChildFile(name))
    {
        dir.deleteRecursively(false);
        dir.createDirectory();
    }
    ~Scratch() { dir.deleteRecursively(false); }
};

juce::File write_bytes(const juce::File& f, size_t n, char fill)
{
    f.getParentDirectory().createDirectory();
    juce::MemoryBlock mb(n);
    std::memset(mb.getData(), fill, n);
    REQUIRE(f.replaceWithData(mb.getData(), mb.getSize()));
    return f;
}

autoremix::StemPaths fake_stems(const juce::File& dir, size_t bytes_each)
{
    for (const auto* n : S::kStemNames) write_bytes(dir.getChildFile(juce::String(n) + ".wav"), bytes_each, 'x');
    return S::stems_in(dir);
}

S::Session full_session()
{
    S::Session s;
    s.a.path = "/music/a.wav";
    s.a.stamp = { "abc123", 1000, 1700000000000 };
    s.a.bpm = 123.5f;
    s.a.key = "A minor";
    s.a.separator_id = "demucs";
    s.a.stems_dir = "/cache/abc123/demucs";
    s.b.path = "/music/b.flac";
    s.b.stamp = { "def456", 2000, 1700000000123 };
    s.b.bpm = 90.0f;
    s.b.key = "C major";
    s.b.separator_id = "algorithmic";
    s.b.stems_dir = "/cache/def456/algorithmic";
    s.output_path = "/tmp/autoremix/mashup/mix_1/mashup.wav";
    s.output_is_mashup = true;
    return s;
}

} // namespace

// ── AC-1: round trip and migration ──────────────────────────────────────────

TEST_CASE("R-12: a session survives ValueTree and XML round trips", "[session][R-12]")
{
    const auto s = full_session();
    CHECK(S::from_tree(S::to_tree(s)) == s);

    const auto xml1 = S::to_tree(s).toXmlString();
    const auto back = S::from_tree(juce::ValueTree::fromXml(xml1));
    CHECK(back == s);
    CHECK(S::to_tree(back).toXmlString() == xml1);          // byte-identical
}

TEST_CASE("R-12: a version-1 state has no session and keeps its parameters", "[session][R-12]")
{
    juce::ValueTree state("AutoRemix");
    state.setProperty("state_version", 1, nullptr);
    juce::ValueTree param("PARAM");
    param.setProperty("id", "pitch_semi", nullptr);
    param.setProperty("value", -3.0, nullptr);
    state.appendChild(param, nullptr);

    const auto s = S::take_session(state);
    CHECK(s.empty());
    CHECK(state.getNumChildren() == 1);
    CHECK((double) state.getChild(0).getProperty("value") == -3.0);
}

TEST_CASE("R-12: a newer state loads what it knows and warns", "[session][R-12]")
{
    struct Capture : juce::Logger {
        juce::StringArray lines;
        void logMessage(const juce::String& m) override { lines.add(m); }
    } cap;
    juce::Logger::setCurrentLogger(&cap);

    juce::ValueTree state("AutoRemix");
    state.setProperty("state_version", 99, nullptr);
    auto st = S::to_tree(full_session());
    st.appendChild(juce::ValueTree("SOMETHING_NEW"), nullptr);
    state.appendChild(st, nullptr);

    const auto s = S::take_session(state);
    juce::Logger::setCurrentLogger(nullptr);

    CHECK(s.a.path == "/music/a.wav");
    CHECK_FALSE(state.getChildWithName(S::kSessionTag).isValid());
    CHECK(cap.lines.joinIntoString("\n").contains("newer"));
}

TEST_CASE("R-12: a session lists the paths it points at", "[session][R-12]")
{
    const auto refs = full_session().referenced_paths();
    CHECK(refs.count("/cache/abc123/demucs") == 1);
    CHECK(refs.count("/tmp/autoremix/mashup/mix_1") == 1);    // the output's job dir
}

TEST_CASE("R-12: file stamps hash the content", "[session][R-12]")
{
    Scratch t("stamp");
    const auto f = write_bytes(t.dir.getChildFile("a.wav"), 4096, 'a');
    const auto s1 = S::stamp_file(f);
    CHECK(s1.known());
    CHECK(s1.size == 4096);
    CHECK(S::quick_stamp(f).size == 4096);

    write_bytes(f, 4096, 'b');
    CHECK(S::stamp_file(f).sha256 != s1.sha256);
    CHECK_FALSE(S::stamp_file(t.dir.getChildFile("missing.wav")).known());
}

// ── AC-3: restore decision ──────────────────────────────────────────────────

TEST_CASE("R-12: restore goes to the furthest valid screen", "[session][R-12]")
{
    using T = S::RestoreTarget;
    S::RestoreFacts f;
    CHECK(S::restore_target(f) == T::Empty);

    f.has_file = true;
    CHECK(S::restore_target(f) == T::Relink);

    f.file_exists = true;
    CHECK(S::restore_target(f) == T::NewFile);

    f.file_same = true;
    CHECK(S::restore_target(f) == T::FileLoaded);

    f.output_exists = true;                      // an output without stems is not enough
    CHECK(S::restore_target(f) == T::FileLoaded);

    f.stems_valid = true;
    CHECK(S::restore_target(f) == T::RemixDone);

    f.output_mashup = true;
    CHECK(S::restore_target(f) == T::StemsReady);   // B's stems are gone
    f.b_stems_valid = true;
    CHECK(S::restore_target(f) == T::MashupDone);

    f.output_exists = false;
    CHECK(S::restore_target(f) == T::StemsReady);
}

// ── AC-2: stem cache ────────────────────────────────────────────────────────

TEST_CASE("R-12: cached stems are found by content hash and separator", "[session][R-12][cache]")
{
    Scratch t("cache_hit");
    S::StemCache cache(t.dir.getChildFile("cache"));
    const auto src = fake_stems(t.dir.getChildFile("job"), 100);

    autoremix::StemPaths out;
    REQUIRE(cache.store("h1", "algorithmic", src, out, {}).wasOk());
    CHECK(out.valid);
    CHECK(out.source_hash == "h1");
    CHECK_FALSE(out.from_cache);                                  // separated now
    CHECK(juce::File(juce::String(out.vocals.string())).isAChildOf(t.dir.getChildFile("cache")));

    auto hit = cache.lookup("h1", "algorithmic");
    REQUIRE(hit.has_value());
    CHECK(hit->valid);
    CHECK(hit->from_cache);                                       // the UI says so (34.5-09 G)
    CHECK(hit->drums == out.drums);

    CHECK_FALSE(cache.lookup("h1", "demucs").has_value());      // other separator
    CHECK_FALSE(cache.lookup("h2", "algorithmic").has_value()); // other content
}

TEST_CASE("R-12: a damaged cache entry is a miss and is removed", "[session][R-12][cache]")
{
    Scratch t("cache_damaged");
    S::StemCache cache(t.dir.getChildFile("cache"));
    autoremix::StemPaths out;
    REQUIRE(cache.store("h1", "algorithmic", fake_stems(t.dir.getChildFile("job"), 100), out, {}).wasOk());

    write_bytes(juce::File(juce::String(out.bass.string())), 10, 'y');   // truncated
    CHECK_FALSE(cache.lookup("h1", "algorithmic").has_value());
    CHECK_FALSE(cache.entry_dir("h1", "algorithmic").exists());

    REQUIRE(cache.store("h2", "algorithmic", fake_stems(t.dir.getChildFile("job2"), 100), out, {}).wasOk());
    juce::File(juce::String(out.other.string())).deleteFile();           // missing
    CHECK_FALSE(cache.lookup("h2", "algorithmic").has_value());
}

TEST_CASE("R-12: the cache evicts least-recently-used entries above its cap", "[session][R-12][cache]")
{
    Scratch t("cache_evict");
    // Each entry is 4 x 1000 bytes (+ manifest); the cap holds two.
    S::StemCache cache(t.dir.getChildFile("cache"), 9000);
    const auto src = fake_stems(t.dir.getChildFile("job"), 1000);
    autoremix::StemPaths out;

    REQUIRE(cache.store("old", "algorithmic", src, out, {}).wasOk());
    juce::Thread::sleep(5);
    REQUIRE(cache.store("mid", "algorithmic", src, out, {}).wasOk());
    juce::Thread::sleep(5);
    REQUIRE(cache.lookup("old", "algorithmic").has_value());   // "old" is now the most recent
    juce::Thread::sleep(5);
    REQUIRE(cache.store("new", "algorithmic", src, out, {}).wasOk());

    CHECK(cache.lookup("new", "algorithmic").has_value());     // just stored: kept
    CHECK(cache.lookup("old", "algorithmic").has_value());     // recently used: kept
    CHECK_FALSE(cache.lookup("mid", "algorithmic").has_value());

    // A referenced entry survives even when it is the oldest.
    const std::set<std::string> live { cache.entry_dir("new", "algorithmic").getFullPathName().toStdString() };
    juce::Thread::sleep(5);
    REQUIRE(cache.store("newest", "algorithmic", src, out, live).wasOk());
    CHECK(cache.entry_dir("new", "algorithmic").exists());
    CHECK(cache.entry_dir("newest", "algorithmic").exists());
    CHECK_FALSE(cache.entry_dir("old", "algorithmic").exists());
}

// ── AC-5: temp cleanup ──────────────────────────────────────────────────────

TEST_CASE("R-12: temp cleanup deletes old unreferenced job dirs only", "[session][R-12][cleanup]")
{
    Scratch t("cleanup");
    const auto root = t.dir.getChildFile("autoremix");
    const auto now  = juce::Time::getCurrentTime();
    auto make_job = [&](const char* kind, const char* name, int age_days) {
        auto d = root.getChildFile(kind).getChildFile(name);
        write_bytes(d.getChildFile("x.wav"), 10, 'x');
        d.setLastModificationTime(now - juce::RelativeTime::days(age_days));
        return d;
    };
    const auto fresh = make_job("output", "fresh", 1);
    const auto old   = make_job("output", "old", 8);
    const auto kept  = make_job("stems", "kept", 8);

    // Outside the root: never touched, even through a link inside it.
    const auto outside = write_bytes(t.dir.getChildFile("outside").getChildFile("keep.wav"), 10, 'k');
    outside.getParentDirectory().setLastModificationTime(now - juce::RelativeTime::days(30));
    const auto link = root.getChildFile("output").getChildFile("link");
    const bool linked = outside.getParentDirectory().createSymbolicLink(link, true);

    const std::set<std::string> refs { kept.getChildFile("x.wav").getFullPathName().toStdString() };
    const int n = S::cleanup_temp(root, juce::RelativeTime::days(S::kTempMaxAgeDays), refs, now);

    CHECK(n == 1);
    CHECK(fresh.exists());
    CHECK_FALSE(old.exists());
    CHECK(kept.exists());
    CHECK(outside.existsAsFile());
    if (linked) CHECK(link.isSymbolicLink());
}

// ── AC-6: text fixes and preset version warning ─────────────────────────────

TEST_CASE("R-12: a preset with an unknown major version loads with a warning", "[session][R-42]")
{
    struct Capture : juce::Logger {
        juce::StringArray lines;
        void logMessage(const juce::String& m) override { lines.add(m); }
    } cap;
    juce::Logger::setCurrentLogger(&cap);
    const auto j = nlohmann::json::parse(R"({ "id": "future", "version": "9.0", "engine": "slowed_reverb" })");
    const auto p = pre::parse_remix_preset(j);
    const auto k = nlohmann::json::parse(R"({ "id": "now", "version": "2.1", "engine": "slowed_reverb" })");
    (void) pre::parse_remix_preset(k);
    juce::Logger::setCurrentLogger(nullptr);

    CHECK(p.id == "future");
    const auto all = cap.lines.joinIntoString("\n");
    CHECK(all.contains("future"));
    CHECK(all.contains("9.0"));
    CHECK_FALSE(all.contains("\"now\""));
    CHECK_FALSE(all.contains("version 2.1"));
}

TEST_CASE("R-12: no built-in preset names a wrong sample folder", "[session][presets]")
{
    const juce::File dir(AUTOREMIX_PRESET_SOURCE_DIR);
    for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.json")) {
        INFO(f.getFileName());
        CHECK_FALSE(f.loadFileAsString().contains("~/autoremix"));
    }
}

TEST_CASE("R-12: the in-tree SHA-256 matches the standard test vectors", "[session][R-12]")
{
    auto hash = [](const std::string& m) {
        S::Sha256 h;
        h.update(reinterpret_cast<const uint8_t*>(m.data()), m.size());
        return h.hex();
    };
    CHECK(hash("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hash("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
          == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    CHECK(hash(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}
