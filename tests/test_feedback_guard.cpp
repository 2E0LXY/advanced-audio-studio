// Feedback guard: detection of a synthetic howl, no false trigger on noise/quiet tones, and a closed-loop
// simulation (Chain + delay + gain) in which repeated cuts must stop the howl. Automated only; no hardware,
// no real microphone/speaker acoustics.
#include "../src/core/chain.hpp"
#include "../src/core/feedback_guard.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

using namespace aas;
static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (line %d)\n", msg, __LINE__); ++failures; } else std::printf("ok:   %s\n", msg); } while (0)

static unsigned seed = 1;
static double rnd() { seed = seed * 1664525u + 1013904223u; return double(seed >> 8) / 16777216.0 * 2 - 1; }

// Feed `n` blocks of signal(i) to a detector; returns first event (if any).
template <class F> static std::optional<FeedbackEvent> run(F signal, int blocks, int blk = 480) {
    SpectrumAnalyser a(4096, 48000.0);
    FeedbackDetector d;
    std::vector<float> b(blk);
    for (int i = 0; i < blocks; ++i) {
        for (int j = 0; j < blk; ++j) b[j] = signal(i * blk + j);
        a.push(b.data(), b.size());
        a.compute(0.0f);
        if (auto e = d.update(a, blk / 48000.0)) return e;
    }
    return std::nullopt;
}

int main() {
    const double pi = std::numbers::pi;
    {
        auto e = run([&](int n) { const double env = std::min(1.0, 0.002 * std::exp(n / 6000.0)); return float(0.5 * env * std::sin(2 * pi * 2000.0 * n / 48000.0) + 0.001 * rnd()); }, 400);
        CHECK(e.has_value(), "growing 2 kHz tone is detected");
        if (e) { std::printf("      detected %.0f Hz, peak %.1f dB, prominence %.1f dB\n", e->freqHz, e->peakDb, e->prominenceDb);
                 CHECK(std::fabs(std::log2(e->freqHz / 2000.0)) < 1.0 / 6.0, "detected frequency within 1/3 octave of 2 kHz"); }
    }
    CHECK(!run([&](int) { return float(0.3 * rnd()); }, 600).has_value(), "loud white noise does not trigger");
    CHECK(!run([&](int n) { return float(0.003 * std::sin(2 * pi * 2000.0 * n / 48000.0) + 0.0002 * rnd()); }, 400).has_value(), "quiet steady tone (about -50 dBFS) does not trigger");
    {   // informational only: modulated harmonic signal (no assertion)
        auto e = run([&](int n) { return float(0.2 * (std::sin(2 * pi * 220.0 * n / 48000.0) + std::sin(2 * pi * 440.0 * n / 48000.0) + std::sin(2 * pi * 660.0 * n / 48000.0)) * (0.5 + 0.5 * std::sin(2 * pi * 3.0 * n / 48000.0)) + 0.05 * rnd()); }, 600);
        std::printf("      modulated harmonic signal %s\n", e ? "triggers" : "does not trigger");
    }
    {   // documented limitation
        auto e = run([&](int n) { return float(0.7 * std::sin(2 * pi * 1000.0 * n / 48000.0)); }, 200);
        std::printf("      loud steady pure sine %s (documented limitation)\n", e ? "triggers" : "does not trigger");
    }

    {   // Opposite-polarity howl: the (L+R)/2 mono tap is silent, per-channel analysis still detects it.
        auto howl = [&](int n) { const double env = std::min(1.0, 0.002 * std::exp(n / 6000.0)); return 0.5 * env * std::sin(2 * pi * 2000.0 * n / 48000.0); };
        auto mono = run([&](int n) { return float(0.5 * (howl(n) + -howl(n))); }, 400);
        auto left = run([&](int n) { return float(howl(n)); }, 400);
        auto right = run([&](int n) { return float(-howl(n)); }, 400);
        CHECK(!mono.has_value(), "anti-phase howl cancels in the mono downmix (why the guard analyses channels separately)");
        CHECK(left.has_value() && right.has_value(), "anti-phase howl is detected on each channel separately");
    }
    {   // suppress(): a sibling detector firing starts a quiet period
        SpectrumAnalyser a(4096, 48000.0); FeedbackDetector d; std::vector<float> b(480); bool fired = false;
        d.suppress(2.0);
        for (int i = 0; i < 150 && !fired; ++i) {   // 1.5 s of loud pure tone, inside the 2 s suppression
            for (int j = 0; j < 480; ++j) b[std::size_t(j)] = float(0.5 * std::sin(2 * pi * 2000.0 * (i * 480 + j) / 48000.0));
            a.push(b.data(), b.size()); a.compute(0.0f);
            fired = d.update(a, 0.01).has_value();
        }
        CHECK(!fired, "suppress() blocks detection for its duration");
    }

    // applyFeedbackCut
    {
        GraphicGains g{}; g.fill(0);
        const int b = applyFeedbackCut(g, 2050.0);
        CHECK(kGraphicFreqs[std::size_t(b)] == 2000.0f && g[std::size_t(b)] == -6.0f, "cut lands on the 2 kHz band by 6 dB");
        applyFeedbackCut(g, 2050.0); applyFeedbackCut(g, 2050.0);
        CHECK(g[std::size_t(b)] == -12.0f, "cut floors at the slider minimum");
    }

    // Closed loop: output -> (10 ms, gain 0.8) -> input, 2 kHz graphic band boosted +12 dB.
    {
        seed = 7;
        Chain chain(48000.0);
        Settings s; s.graphicEnabled = true; s.graphicDb.fill(0); s.graphicDb[20] = 12.0f; // 2 kHz
        chain.update(s);
        SpectrumAnalyser an(4096, 48000.0);
        FeedbackDetector det;
        const int blk = 480;
        std::vector<float> prev(blk, 0.0f), in(blk), cur(blk);
        int events = 0; double firstHz = 0; bool firstSet = false;
        double lastPeak = 0; const int total = 100 * 20; // 20 s
        for (int i = 0; i < total; ++i) {
            for (int j = 0; j < blk; ++j) in[j] = float(1e-4 * rnd() + 0.8 * prev[j]);
            cur = in;
            chain.process(cur.data(), cur.size(), 1);
            prev = cur;
            an.push(cur.data(), cur.size());
            an.compute(0.0f);
            if (auto e = det.update(an, blk / 48000.0)) {
                if (!firstSet) { firstHz = e->freqHz; firstSet = true; }
                ++events;
                s.graphicEnabled = true;
                applyFeedbackCut(s.graphicDb, e->freqHz);
                chain.update(s);
            }
            if (i >= total - 100) for (float v : cur) lastPeak = std::max(lastPeak, double(std::fabs(v)));
        }
        const double lastDb = 20 * std::log10(std::max(lastPeak, 1e-9));
        std::printf("      loop: %d events, first at %.0f Hz, final-second peak %.1f dBFS\n", events, firstHz, lastDb);
        CHECK(events >= 1, "closed loop howl is detected");
        CHECK(events <= 8, "bounded number of corrective cuts");
        CHECK(lastDb < -30.0, "howl is gone after the cuts (final second below -30 dBFS)");
    }
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
