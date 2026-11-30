#pragma once
// Real-time helpers: input sanitising and a scoped denormal guard.
#include <cmath>

#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#define AAS_HAVE_MXCSR 1
#endif

namespace aas {

// Non-finite samples would poison recursive filter state permanently; replace them with silence.
inline float sanitise(float x) { return std::isfinite(x) ? x : 0.0f; }

// Clamp to [lo, hi]; non-finite values yield `fallback`.
inline float clampOr(float v, float lo, float hi, float fallback) {
    if (!std::isfinite(v)) return fallback;
    return v < lo ? lo : (v > hi ? hi : v);
}

// Enables flush-to-zero and denormals-are-zero for the current thread while in scope.
// Recursive filters decaying into the denormal range cost several times more CPU on x86.
class ScopedDenormalGuard {
public:
#ifdef AAS_HAVE_MXCSR
    static constexpr unsigned kBits = 0x8040u; // FTZ (bit 15) | DAZ (bit 6)
    ScopedDenormalGuard() : saved_(_mm_getcsr()) { _mm_setcsr(saved_ | kBits); }
    ~ScopedDenormalGuard() { _mm_setcsr(saved_); }
    static bool active() { return (_mm_getcsr() & kBits) == kBits; }
#else
    static bool active() { return false; }
#endif
    ScopedDenormalGuard(const ScopedDenormalGuard&) = delete;
    ScopedDenormalGuard& operator=(const ScopedDenormalGuard&) = delete;
#ifndef AAS_HAVE_MXCSR
    ScopedDenormalGuard() = default;
#endif

private:
#ifdef AAS_HAVE_MXCSR
    unsigned saved_;
#endif
};

} // namespace aas
