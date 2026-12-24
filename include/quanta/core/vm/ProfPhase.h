#pragma once
// What the engine is doing, for the sampling profiler (QUANTA_PROF_RIP): each
// sample carries the phase it landed in, so the profile can say how much time
// the parser, the compilers and the collector take in all, callees included.
// One store on the way in and one on the way out; nothing else reads it.
namespace Quanta::prof_phase {
enum : int { kRun = 0, kParse = 1, kBytecode = 2, kOptCompile = 3, kBaseline = 4, kGC = 5, kRegExp = 6, kReparse = 7, kFreeSummary = 8 };
extern thread_local volatile int g_current;   // (per thread: the compile thread and the collector's helpers have phases of their own)
struct Scope {
    int saved;
    explicit Scope(int p) noexcept : saved(g_current) { g_current = p; }
    ~Scope() { g_current = saved; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
}
