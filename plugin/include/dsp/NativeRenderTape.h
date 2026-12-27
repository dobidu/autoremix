#pragma once
// Render tape (plan 37-02, EX-01): STUB for the red tests.

#include <any>
#include <cstddef>
#include <string>
#include <vector>

namespace autoremix::dsp::tape {

enum class Mode { record, replay };

struct Entry {
    std::string kind;
    std::any    value;
    std::size_t end = 0;
};

struct RenderTape {
    Mode               mode     = Mode::record;
    bool               additive_on = true;
    std::vector<Entry> entries;
    std::size_t        pos      = 0;
    int                mismatch = 0;

    void replay(bool additive) { mode = Mode::replay; additive_on = additive; pos = 0; mismatch = 0; }
};

inline RenderTape*& current() noexcept
{
    thread_local RenderTape* t = nullptr;
    return t;
}

class Scope {
public:
    explicit Scope(RenderTape& t) : prev_(current()) { (void) t; }
    ~Scope() { current() = prev_; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    RenderTape* prev_;
};

template <class T, class F>
T decide(const char*, F&& compute) { return compute(); }

inline bool additive() noexcept { return true; }

} // namespace autoremix::dsp::tape
