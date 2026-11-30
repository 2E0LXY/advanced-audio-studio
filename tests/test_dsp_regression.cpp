// Regression tests for defects found in the independent DSP audit (see docs/DSP-AUDIT.md).
// Each test fails on the pre-audit core and passes after the fixes.
#include "../src/audio/ring_buffer.hpp"
#include "../src/core/chain.hpp"
#include "../src/core/rt.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <thread>
#include <vector>

using namespace aas;

static int failures = 0;
#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++failures; } \
        else std::printf("ok:   %s\n", msg);                                       \
    } while (0)

static constexpr double kSr = 48000.0;
static constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
static constexpr float kInf = std::numeric_limits<float>::infinity();

static std::vector<float> tone(std::size_t n, double f, double amp, std::size_t phase0, double sr = kSr) {
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = static_cast<float>(amp * std::sin(2.0 * std::numbers::pi * f * static_cast<double>(phase0 + i) / sr));
    return v;
}
static double maxStep(const float* p, std::size_t n) {
    double m = 0;
    for (std::size_t i = 1; i < n; ++i) m = std::max(m, static_cast<double>(std::fabs(p[i] - p[i - 1])));
    return m;
}
static std::size_t countNonFinite(const std::vector<float>& v) {
    std::size_t n = 0;
    for (float x : v) if (!std::isfinite(x)) ++n;
    return n;
}
static double rms(const float* p, std::size_t n) {
    double a = 0;
    for (std::size_t i = 0; i < n; ++i) a += static_cast<double>(p[i]) * p[i];
    return std::sqrt(a / static_cast<double>(n));
}
static Settings eq1k(float gain = 12.0f, float q = 4.0f) {
    Settings s;
    s.limiter.enabled = false;
    s.bands[5].gainDb = gain;
    s.bands[5].q = q;
    return s;
}

// R1: one NaN/Inf input sample must not poison filter state (previously silent/NaN until restart).
static void nanInfRecovery() {
    for (float bad : {kNaN, kInf, -kInf}) {
        Chain ch(kSr);
        ch.update(eq1k());
        auto a = tone(48000, 1000, 0.2, 0);
        a[100] = bad;
        ch.process(a.data(), a.size(), 1);
        auto b = tone(48000, 1000, 0.2, 48000);
        ch.process(b.data(), b.size(), 1);
        Chain ref(kSr);
        ref.update(eq1k());
        auto r = tone(96000, 1000, 0.2, 0);
        ref.process(r.data(), r.size(), 1);
        CHECK(countNonFinite(a) == 0 && countNonFinite(b) == 0, "bad input sample: output always finite");
        const double got = rms(b.data() + 24000, 24000), want = rms(r.data() + 72000, 24000);
        CHECK(std::fabs(20 * std::log10(got / want)) < 0.1, "bad input sample: level recovers within 0.1 dB");
    }
}

// R2: hostile parameter values (corrupt preset) must never yield non-finite audio or lasting damage.
static void hostileSettings() {
    struct Case { const char* name; void (*f)(Settings&); };
    const Case cases[] = {
        {"gain 1e30", [](Settings& s) { s.bands[5].gainDb = 1e30f; }},
        {"gain -1e30", [](Settings& s) { s.bands[5].gainDb = -1e30f; }},
        {"gain NaN", [](Settings& s) { s.bands[5].gainDb = kNaN; }},
        {"freq NaN", [](Settings& s) { s.bands[5].freq = kNaN; s.bands[5].gainDb = 6; }},
        {"q NaN", [](Settings& s) { s.bands[5].q = kNaN; s.bands[5].gainDb = 6; }},
        {"q 1e30", [](Settings& s) { s.bands[5].q = 1e30f; s.bands[5].gainDb = 6; }},
        {"freq inf", [](Settings& s) { s.bands[5].freq = kInf; s.bands[5].gainDb = 6; }},
        {"type garbage", [](Settings& s) { s.bands[5].type = static_cast<FilterType>(99); s.bands[5].gainDb = 6; }},
        {"hpf freq 0", [](Settings& s) { s.hpfEnabled = true; s.hpfFreq = 0; }},
        {"hpf freq NaN", [](Settings& s) { s.hpfEnabled = true; s.hpfFreq = kNaN; }},
        {"input gain 1e30", [](Settings& s) { s.inputGainDb = 1e30f; }},
        {"output gain NaN", [](Settings& s) { s.outputGainDb = kNaN; }},
        {"comp ratio 0", [](Settings& s) { s.comp.enabled = true; s.comp.ratio = 0; }},
        {"comp thr NaN", [](Settings& s) { s.comp.enabled = true; s.comp.thresholdDb = kNaN; }},
        {"comp makeup 1e30", [](Settings& s) { s.comp.enabled = true; s.comp.makeupDb = 1e30f; }},
        {"gate attack NaN", [](Settings& s) { s.gate.enabled = true; s.gate.attackMs = kNaN; }},
        {"limiter ceiling +100", [](Settings& s) { s.limiter.ceilingDb = 100; }},
        {"limiter ceiling NaN", [](Settings& s) { s.limiter.ceilingDb = kNaN; }},
    };
    bool allFinite = true, allRecover = true;
    for (const auto& c : cases) {
        Chain ch(kSr);
        Settings s;
        for (auto& b : s.bands) b.gainDb = 6;
        c.f(s);
        ch.update(s);
        auto b = tone(4800, 1000, 0.3, 0);
        ch.process(b.data(), b.size(), 1);
        if (countNonFinite(b) != 0) { allFinite = false; std::printf("   non-finite with: %s\n", c.name); }
        ch.update(eq1k(6, 1));
        auto w = tone(48000, 1000, 0.1, 4800);
        ch.process(w.data(), w.size(), 1);
        const double g = 20 * std::log10(rms(w.data() + 24000, 24000) / (0.1 / std::sqrt(2.0)));
        if (std::fabs(g - 6.0) > 0.25) { allRecover = false; std::printf("   no recovery after: %s (%.2f dB)\n", c.name, g); }
    }
    CHECK(allFinite, "hostile parameters: audio stays finite");
    CHECK(allRecover, "hostile parameters: sane settings restore correct response");
}

// R3: gain changes must be ramped (previously a hard step of 0.45 on a 0.5 peak tone).
static void gainSmoothing() {
    for (int which = 0; which < 2; ++which) {
        Chain ch(kSr);
        Settings s; s.limiter.enabled = false; ch.update(s);
        auto a = tone(4800 + 120, 100, 0.5, 0);               // ends at a waveform peak
        ch.process(a.data(), a.size(), 1);
        if (which == 0) s.outputGainDb = -20; else s.inputGainDb = -20;
        ch.update(s);
        auto r = tone(480, 100, 0.5, 4920);
        ch.process(r.data(), r.size(), 1);
        const double jump = std::fabs(r[0] - a.back());
        CHECK(jump < 0.02, which == 0 ? "output gain step is ramped (no click)" : "input gain step is ramped (no click)");
    }
}

// R4: bypass on/off crossfades; no discontinuity, bit-exact when fully bypassed, full effect when active.
static void bypassTransitions() {
    Settings s = eq1k();
    Chain ch(kSr), ref(kSr);
    ch.update(s); ref.update(s);
    auto warm = tone(48000, 1000, 0.2, 0), warm2 = warm;
    ch.process(warm.data(), warm.size(), 1);
    ref.process(warm2.data(), warm2.size(), 1);
    const double steady = std::max(maxStep(warm.data() + 24000, 24000), 0.03);

    Settings sb = s; sb.bypass = true; ch.update(sb);
    auto g = tone(4813, 1000, 0.2, 48000);                   // odd length: stale state would be out of phase
    ch.process(g.data(), g.size(), 1);
    CHECK(maxStep(g.data(), g.size()) < steady * 1.5, "bypass on: no discontinuity");
    const auto dryTail = tone(4813, 1000, 0.2, 48000);
    CHECK(std::equal(g.begin() + 960, g.end(), dryTail.begin() + 960), "fully bypassed output is bit-exact");

    ch.update(s);
    auto x = tone(4800, 1000, 0.2, 52813);
    ch.process(x.data(), x.size(), 1);
    CHECK(maxStep(x.data(), 960) < steady * 1.5, "bypass off: no discontinuity");
    auto y = tone(4800, 1000, 0.2, 52813 + 4800);
    ch.process(y.data(), y.size(), 1);
    const double gdb = 20 * std::log10(rms(y.data() + 2400, 2400) / (0.2 / std::sqrt(2.0)));
    CHECK(std::fabs(gdb - 12.0) < 0.5, "bypass off: full EQ effect restored");
}

// R5: a band returning from 0 dB must not resurrect stale filter state.
static void bandReactivation() {
    Settings s = eq1k();
    Chain ch(kSr);
    ch.update(s);
    auto a = tone(48000, 1000, 0.2, 0);
    ch.process(a.data(), a.size(), 1);
    const double steady = maxStep(a.data() + 24000, 24000);
    s.bands[5].gainDb = 0; ch.update(s);
    auto g = tone(4813, 1000, 0.2, 48000);
    ch.process(g.data(), g.size(), 1);
    s.bands[5].gainDb = 12; ch.update(s);
    auto r = tone(960, 1000, 0.2, 48000 + 4813);
    ch.process(r.data(), r.size(), 1);
    CHECK(maxStep(r.data(), r.size()) < steady * 1.5, "band re-enabled: no stale-state click");
}

// R6: more than two channels: stride must be preserved; extra channels untouched; ch0/1 processed.
static void multichannelStride() {
    Settings s = eq1k(6, 1);
    Chain six(kSr), two(kSr);
    six.update(s); two.update(s);
    const std::size_t n = 4800;
    auto t = tone(n, 1000, 0.1, 0);
    std::vector<float> b6(n * 6), b2(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 6; ++c) b6[i * 6 + c] = (c < 2) ? t[i] : 0.01f * static_cast<float>(c);
        b2[i * 2] = b2[i * 2 + 1] = t[i];
    }
    six.process(b6.data(), n, 6);
    two.process(b2.data(), n, 2);
    bool same = true, untouched = true;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::fabs(b6[i * 6] - b2[i * 2]) > 1e-6f || std::fabs(b6[i * 6 + 1] - b2[i * 2 + 1]) > 1e-6f) same = false;
        for (int c = 2; c < 6; ++c) if (b6[i * 6 + c] != 0.01f * static_cast<float>(c)) untouched = false;
    }
    CHECK(same, "6-channel buffer: channels 0-1 processed identically to stereo");
    CHECK(untouched, "6-channel buffer: extra channels passed through untouched");
}

// R7: denormal guard is active inside the guard scope and restored afterwards (x86).
static void denormalGuard() {
#ifdef AAS_HAVE_MXCSR
    const bool before = ScopedDenormalGuard::active();
    bool inside = false;
    { ScopedDenormalGuard g; inside = ScopedDenormalGuard::active(); }
    CHECK(inside, "denormal guard sets FTZ/DAZ in scope");
    CHECK(ScopedDenormalGuard::active() == before, "denormal guard restores MXCSR");
    // Long decay into silence must not emit subnormal samples (they cost 10x+ CPU on x86).
    Chain ch(kSr);
    Settings s = eq1k(3, 4);
    for (auto& b : s.bands) b.gainDb = 3;
    ch.update(s);
    auto a = tone(48000, 1000, 0.2, 0);
    ch.process(a.data(), a.size(), 1);
    std::vector<float> z(48000, 0.0f);
    for (int i = 0; i < 20; ++i) ch.process(z.data(), z.size(), 1);
    bool noSubnormal = true;
    for (float v : z) if (std::fpclassify(v) == FP_SUBNORMAL) noSubnormal = false;
    CHECK(noSubnormal, "decay into silence emits no subnormal samples");
#else
    std::printf("skip: denormal guard (not x86)\n");
#endif
}

// R8: filter stability and sample-rate handling across the parameter space.
static void stabilityAndSampleRates() {
    bool stable = true, finite = true;
    const FilterType types[] = {FilterType::Peaking, FilterType::LowShelf, FilterType::HighShelf,
                                FilterType::LowPass, FilterType::HighPass, FilterType::Notch};
    for (double sr : {8000.0, 11025.0, 22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0, 384000.0})
        for (auto t : types)
            for (double f : {10.0, 20.0, 31.5, 250.0, 1000.0, 8000.0, 16000.0, 20000.0, 1e9})
                for (double q : {0.05, 0.3, 0.7071, 1.41, 4.32, 20.0, 50.0})
                    for (double g : {-24.0, -6.0, 0.0, 6.0, 24.0}) {
                        const auto c = BiquadCoeffs::make(t, sr, f, q, g);
                        if (!std::isfinite(c.b0 + c.b1 + c.b2 + c.a1 + c.a2)) { finite = false; continue; }
                        // Jury criteria: both poles strictly inside the unit circle.
                        if (!(std::fabs(c.a2) < 1.0 && std::fabs(c.a1) < 1.0 + c.a2)) stable = false;
                    }
    CHECK(finite, "all coefficient combinations are finite (8 kHz to 384 kHz)");
    CHECK(stable, "all coefficient combinations are stable (Jury criteria)");

    bool accurate = true;
    for (double sr : {8000.0, 44100.0, 48000.0, 96000.0, 192000.0, 384000.0}) {
        Chain ch(sr);
        Settings s = eq1k(6, 1.41f);
        s.bands[5].freq = 1000;
        ch.update(s);
        std::vector<float> a(static_cast<std::size_t>(sr));
        for (std::size_t i = 0; i < a.size(); ++i) a[i] = static_cast<float>(0.1 * std::sin(2 * std::numbers::pi * 1000.0 * static_cast<double>(i) / sr));
        ch.process(a.data(), a.size(), 1);
        const double g = 20 * std::log10(rms(a.data() + a.size() / 2, a.size() / 4) / (0.1 / std::sqrt(2.0)));
        if (!std::isfinite(g) || std::fabs(g - 6.0) > 0.3) { accurate = false; std::printf("   sr %.0f: %.2f dB\n", sr, g); }
    }
    CHECK(accurate, "measured 1 kHz +6 dB matches target at 8 kHz to 384 kHz sample rates");
}

// R9: limiter ceiling holds against hostile input.
static void limiterCeiling() {
    Chain ch(kSr);
    Settings s; s.limiter.ceilingDb = -3.0f; ch.update(s);
    std::vector<float> a(4800);
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = (i % 7 == 0) ? 1e6f : (i % 11 == 0 ? kNaN : -3.0f);
    ch.process(a.data(), a.size(), 1);
    float peak = 0; bool fin = true;
    for (float v : a) { if (!std::isfinite(v)) fin = false; else peak = std::max(peak, std::fabs(v)); }
    CHECK(fin, "limiter: output finite for 1e6 / NaN input");
    CHECK(peak <= dbToLin(-3.0f) + 1e-4f, "limiter: ceiling holds for 1e6 input");
}

// R10: SPSC ring buffer preserves order across threads; discard() and capacity rounding behave.
static void ringBuffer() {
    RingBuffer rb(1000); // rounded up to 1024
    float x[2000]; for (int i = 0; i < 2000; ++i) x[i] = static_cast<float>(i);
    CHECK(rb.write(x, 2000) == 1024, "ring: capacity rounded up to a power of two");
    CHECK(rb.discard(24) == 24 && rb.readable() == 1000, "ring: discard drops oldest samples");
    float y[1000];
    CHECK(rb.read(y, 1000) == 1000 && y[0] == 24.0f && y[999] == 1023.0f, "ring: data intact after discard");

    RingBuffer q(1 << 12);
    constexpr std::size_t kTotal = 2'000'000;
    std::thread prod([&] {
        std::size_t sent = 0; float buf[64];
        while (sent < kTotal) {
            const std::size_t n = std::min<std::size_t>(64, kTotal - sent);
            for (std::size_t i = 0; i < n; ++i) buf[i] = static_cast<float>((sent + i) % 100000);
            std::size_t off = 0;
            while (off < n) { off += q.write(buf + off, n - off); if (off < n) std::this_thread::yield(); }
            sent += n;
        }
    });
    std::size_t got = 0; bool ordered = true; float buf[256];
    while (got < kTotal) {
        const std::size_t n = q.read(buf, 256);
        for (std::size_t i = 0; i < n; ++i)
            if (buf[i] != static_cast<float>((got + i) % 100000)) ordered = false;
        got += n;
        if (n == 0) std::this_thread::yield();
    }
    prod.join();
    CHECK(ordered, "ring: 2M samples delivered in order across threads");
}

// R11: parameter updates from a UI thread race-free against a running audio thread (run under TSan in CI).
static void concurrentUpdates() {
    Chain ch(kSr);
    std::atomic<bool> stop{false};
    std::thread ui([&] {
        unsigned seed = 12345;
        while (!stop.load()) {
            seed = seed * 1664525u + 1013904223u;
            Settings s;
            s.bypass = (seed >> 7) % 5 == 0;
            s.outputGainDb = static_cast<float>(static_cast<int>((seed >> 9) % 30) - 20);
            for (auto& b : s.bands) b.gainDb = static_cast<float>(static_cast<int>((seed >> 3) % 25) - 12);
            ch.update(s);
            ch.setSampleRate((seed & 1) ? 48000.0 : 44100.0);
            std::this_thread::yield();
        }
    });
    bool fin = true;
    std::vector<float> b(480 * 2);
    for (int blk = 0; blk < 2000; ++blk) {
        auto t = tone(480, 440, 0.3, static_cast<std::size_t>(blk) * 480);
        for (std::size_t i = 0; i < 480; ++i) b[i * 2] = b[i * 2 + 1] = t[i];
        ch.process(b.data(), 480, 2);
        for (float v : b) if (!std::isfinite(v)) fin = false;
    }
    stop = true;
    ui.join();
    CHECK(fin, "concurrent UI updates: audio stays finite, no data race");
}

int main() {
    nanInfRecovery();
    hostileSettings();
    gainSmoothing();
    bypassTransitions();
    bandReactivation();
    multichannelStride();
    denormalGuard();
    stabilityAndSampleRates();
    limiterCeiling();
    ringBuffer();
    concurrentUpdates();
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
