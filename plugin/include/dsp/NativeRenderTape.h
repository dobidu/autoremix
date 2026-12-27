#pragma once
// NativeRenderTape — the decisions of one render, replayed by others
// (plan 37-02, EX-01).
//
// The engines mix the stems early and then decide things from the audio
// itself: tempo, beats, onsets, bars, energy gates, structure, random seeds,
// the loudness gain. A post-FX stem is the render run again with the other
// stems silenced, and it must take the mix render's decisions or it drifts
// off the mix. So:
//
//   record  the mix render pushes each decision, in call order;
//   replay  a stem render pops them instead of computing (same control flow,
//           so the same order). A wrong kind or an empty tape computes as
//           usual and counts a mismatch (tests require 0).
//
// Generators that add new sound (samples, riser, crackle) ask additive():
// off in the stem replays, on in the "fx" replay (all stems silent), so they
// land in one file and are not repeated in every stem.
//
// No tape (every normal render): decide() just computes, additive() is true.
// The tape is per thread: one job renders on one thread.

#include <any>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace autoremix::dsp::tape {

enum class Mode { record, replay };

struct Entry {
    std::string_view kind;      // literal: decision-point names are string constants
    std::any         value;
    std::size_t      end = 0;   // index after the entries nested inside this one
};

struct RenderTape {
    Mode               mode        = Mode::record;
    bool               additive_on = true;
    std::vector<Entry> entries;
    std::size_t        pos      = 0;
    int                mismatch = 0;

    /** Start a replay from the top; additive: whether generators sound. */
    void replay(bool additive)
    {
        mode = Mode::replay;
        additive_on = additive;
        pos = 0;
        mismatch = 0;
    }
};

inline RenderTape*& current() noexcept
{
    thread_local RenderTape* t = nullptr;
    return t;
}

/** Makes `t` the thread's tape for the scope's lifetime (nests). */
class Scope {
public:
    explicit Scope(RenderTape& t) : prev_(current())
    {
        t.pos = 0;
        current() = &t;
    }
    ~Scope() { current() = prev_; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    RenderTape* prev_;
};

/** A decision: computed (and recorded) or replayed. A decision computed
 *  inside another one is nested: replaying the outer one skips it. */
template <class T, class F>
T decide(std::string_view kind, F&& compute)
{
    RenderTape* t = current();
    if (t == nullptr) return compute();

    if (t->mode == Mode::record) {
        const std::size_t at = t->entries.size();
        t->entries.push_back({ kind, {}, 0 });
        T v = compute();
        t->entries[at].value = v;
        t->entries[at].end = t->entries.size();
        return v;
    }

    if (t->pos < t->entries.size() && t->entries[t->pos].kind == kind) {
        if (const T* v = std::any_cast<T>(&t->entries[t->pos].value)) {
            t->pos = t->entries[t->pos].end;
            return *v;
        }
    }
    ++t->mismatch;
    // Compute without the tape, so nested decisions do not consume entries.
    current() = nullptr;
    T v = compute();
    current() = t;
    return v;
}

/** Whether generators that add new sound should play in this render. */
inline bool additive() noexcept
{
    const RenderTape* t = current();
    return t == nullptr || t->mode == Mode::record || t->additive_on;
}

} // namespace autoremix::dsp::tape
