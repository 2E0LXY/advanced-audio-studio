// Real-time safety of Chain: coherent generations, no blocking, no allocation, low sample rates.
// Automated tests only; no audio hardware involved.
#include "../src/core/chain.hpp"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <new>
#include <thread>
#include <vector>

using namespace aas;

static int failures = 0;
#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++failures; } \
        else std::printf("ok:   %s\n", msg);                                       \
    } while (0)

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete" // false positive with replaced operator new/delete
#endif
// ---- allocation counter: counts only allocations made by a thread that set g_track ----
static thread_local bool g_track = false;
static std::atomic<long> g_allocs{0};
void* operator new(std::size_t n) {
    if (g_track) g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static Settings withGraphic(float v, float peqDb) {
    Settings s;
    s.graphicEnabled = true;
    s.graphicDb.fill(v);
    s.bands[5].gainDb = peqDb;
    return s;
}

int main() {
    // 1. First block never waits for the control side.
    {
        Chain c(48000.0);
        auto stall = c.lockControlForTest(); // simulates a UI thread stuck inside update()
        auto fut = std::async(std::launch::async, [&] {
            std::vector<float> v(480, 0.1f);
            for (int i = 0; i < 200; ++i) c.process(v.data(), v.size(), 1);
            return true;
        });
        const bool done = fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        CHECK(done, "process() completes while the control side is stalled");
        stall.unlock();
        if (done) fut.get(); else fut.wait();
    }

    // 2. No heap allocation on the audio thread, even while the control side keeps publishing.
    {
        Chain c(48000.0);
        std::atomic<bool> stop{false};
        std::thread ctl([&] {
            int k = 0;
            while (!stop.load()) {
                c.update(withGraphic(static_cast<float>((k % 13) - 6), static_cast<float>((k % 7) - 3)));
                if (k % 50 == 0) c.setSampleRate((k / 50) % 2 ? 44100.0 : 96000.0);
                ++k;
            }
        });
        std::vector<float> v(256);
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = 0.2f * static_cast<float>(std::sin(0.05 * static_cast<double>(i)));
        c.process(v.data(), v.size() / 2, 2); // prime
        g_allocs = 0; g_track = true;
        for (int i = 0; i < 3000; ++i) c.process(v.data(), v.size() / 2, 2);
        g_track = false;
        stop = true; ctl.join();
        char m[96]; std::snprintf(m, sizeof m, "audio thread made %ld heap allocations in 3000 blocks", g_allocs.load());
        CHECK(g_allocs.load() == 0, m);
    }

    // 3. Coherent generations: whatever the audio thread holds, rate, targets and compensation
    //    belong together, and every coefficient matches that rate.
    {
        const double rates[2] = {44100.0, 96000.0};
        GraphicGains t[2]; t[0].fill(6.0f); for (int i = 0; i < kGraphicBands; ++i) t[1][i] = (i % 3) ? 3.0f : -5.0f;
        GraphicGains expect[2][2];
        for (int r = 0; r < 2; ++r) for (int k = 0; k < 2; ++k) expect[r][k] = compensateGraphic(t[k], rates[r]);

        Chain c(rates[0]);
        std::atomic<bool> stop{false};
        std::thread ctl([&] {
            unsigned x = 12345;
            while (!stop.load()) {
                x = x * 1664525u + 1013904223u;
                if (x & 0x100) c.setSampleRate(rates[(x >> 9) & 1]);
                else { Settings s; s.graphicEnabled = true; s.graphicDb = t[(x >> 9) & 1]; c.update(s); }
            }
        });
        std::vector<float> v(128, 0.05f);
        double maxDiff = 0;
        long checked = 0, bad = 0, nonFinite = 0, badRate = 0, badTarget = 0, badApplied = 0, badCoeff = 0;
        std::uint64_t lastGen = 0;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < end) {
            c.process(v.data(), v.size(), 1);
            for (float f : v) if (!std::isfinite(f)) ++nonFinite;
            const Plan& p = c.currentPlan();
            if (p.generation == lastGen || p.generation == 1) continue; // 1 = construction defaults
            lastGen = p.generation; ++checked;
            int r = p.sr == rates[0] ? 0 : (p.sr == rates[1] ? 1 : -1);
            if (r < 0) { ++bad; ++badRate; continue; }
            // targets are one of the two published sets, and compensation was solved for this rate
            const bool defaults = !p.s.graphicEnabled && p.s.graphicDb == GraphicGains{}; // setSampleRate before any update()
            int k = p.s.graphicDb == t[0] ? 0 : (p.s.graphicDb == t[1] ? 1 : -1);
            if (defaults) { if (p.s.graphicApplied != GraphicGains{}) ++bad; continue; }
            if (k < 0) { ++bad; ++badTarget; continue; }
            if (p.s.graphicApplied != expect[r][k]) { ++bad; ++badApplied; continue; }
            for (int b = 0; b < kGraphicBands; ++b) {
                const bool active = graphicBandUsable(b, p.sr) && std::fabs(p.s.graphicApplied[b]) > 0.01f;
                const auto want = active ? BiquadCoeffs::make(FilterType::Peaking, p.sr, kGraphicFreqs[b], kGraphicQ, p.s.graphicApplied[b]) : BiquadCoeffs{};
                const double dif = std::max({std::fabs(p.geq[b].b0 - want.b0), std::fabs(p.geq[b].b1 - want.b1), std::fabs(p.geq[b].b2 - want.b2),
                                             std::fabs(p.geq[b].a1 - want.a1), std::fabs(p.geq[b].a2 - want.a2)});
                maxDiff = std::max(maxDiff, dif);
                if (dif > 1e-9) { ++bad; ++badCoeff; break; }
            }
        }
        stop = true; ctl.join();
        char m[256];
        std::snprintf(m, sizeof m, "%ld generations adopted, %ld inconsistent (rate %ld, target %ld, compensation %ld, coefficients %ld; max coefficient difference %.3g)", checked, bad, badRate, badTarget, badApplied, badCoeff, maxDiff);
        CHECK(checked > 20 && bad == 0, m);
        CHECK(nonFinite == 0, "output stays finite under concurrent updates");
    }

    // 4. Every sample rate from 8 kHz to 768 kHz: finite output, bands near Nyquist dropped.
    for (double sr : {8000.0, 11025.0, 16000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0, 384000.0, 768000.0}) {
        Chain c(sr);
        Settings s = withGraphic(6.0f, 6.0f); s.hpfEnabled = true;
        c.update(s);
        std::vector<float> v(static_cast<std::size_t>(sr / 10));
        unsigned x = 1; for (auto& f : v) { x = x * 1664525u + 1013904223u; f = (static_cast<float>(x >> 8) / 8388608.0f - 1.0f) * 0.2f; }
        c.process(v.data(), v.size(), 1);
        bool finite = true; for (float f : v) if (!std::isfinite(f)) finite = false;
        bool dropped = true;
        for (int b = 0; b < kGraphicBands; ++b) if (!graphicBandUsable(b, sr) && !c.currentPlan().geq[b].isIdentity()) dropped = false;
        char m[96]; std::snprintf(m, sizeof m, "%.0f Hz: finite output, unusable graphic bands dropped", sr);
        CHECK(finite && dropped, m);
    }

    // 5. Multichannel contract.
    {
        CHECK(Chain::processedChannels() == 2, "Chain advertises stereo processing");
        Chain c(48000.0);
        Settings s; s.bands[5].gainDb = 12.0f; c.update(s);
        std::vector<float> v(480 * 4);
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = (i % 4 >= 2) ? 0.3f : 0.0f;
        v[2] = std::numeric_limits<float>::quiet_NaN(); // channel 2 holds a NaN
        c.process(v.data(), 480, 4);
        bool pass = true, fin = true;
        for (std::size_t i = 1; i < 480; ++i) { if (v[i * 4 + 3] != 0.3f || v[i * 4 + 2] != 0.3f) pass = false; }
        for (float f : v) if (!std::isfinite(f)) fin = false;
        CHECK(pass && fin, "channels beyond the first two pass through untouched and sanitised");
    }

    // 8. Unrelated updates must not restart a pending glide (unchanged coefficient targets are no-ops).
    {
        auto tone = [](std::size_t n, std::size_t off) {
            std::vector<float> v(n);
            for (std::size_t i = 0; i < n; ++i) v[i] = 0.1f * float(std::sin(2 * 3.14159265358979 * 1000.0 * double(i + off) / 48000.0));
            return v;
        };
        auto rms = [](const float* p, std::size_t n) { double a = 0; for (std::size_t i = 0; i < n; ++i) a += double(p[i]) * p[i]; return std::sqrt(a / double(n)); };
        Settings a; a.limiter.enabled = a.comp.enabled = a.gate.enabled = false;
        Settings b = a; b.bands[5].gainDb = 9.0f;
        Chain ref(48000.0); ref.update(b);
        auto rv = tone(48000, 0); ref.process(rv.data(), rv.size(), 1);
        const double target = rms(rv.data() + 38400, 4800);
        Chain c(48000.0); c.update(a);
        auto pre = tone(4800, 0); c.process(pre.data(), pre.size(), 1);
        c.update(b);
        // 1 ms blocks; each block a different, EQ-irrelevant change (gate threshold, gate disabled)
        std::vector<float> out; std::size_t off = 4800;
        for (int blk = 0; blk < 60; ++blk) {
            Settings t = b; t.gate.thresholdDb = -80.0f + float(blk) * 0.5f;
            c.update(t);
            auto v = tone(48, off); c.process(v.data(), v.size(), 1); off += 48;
            out.insert(out.end(), v.begin(), v.end());
        }
        const double lvl = rms(out.data() + out.size() - 480, 480);
        const double err = std::fabs(20 * std::log10(lvl / target));
        std::printf("      level error after 60 ms of unrelated updates: %.3f dB\n", err);
        CHECK(err < 0.05, "unrelated updates do not restart a pending EQ glide");
    }

    // 9. Seeded worst-case transition sweep: single changes never overshoot the settled level by much.
    {
        unsigned x = 12345;
        auto rnd = [&] { x = x * 1664525u + 1013904223u; return double(x >> 8) / 16777216.0; };
        double worst = 0; int worstTrial = -1;
        for (int t = 0; t < 150; ++t) {
            Settings a; a.limiter.enabled = a.comp.enabled = a.gate.enabled = false;
            for (int k = 0; k < 3; ++k) { auto& bd = a.bands[int(rnd() * 10)]; bd.gainDb = float(rnd() * 12 - 6); bd.q = float(0.5 + rnd() * 4); }
            a.graphicEnabled = rnd() < 0.5;
            for (auto& g : a.graphicDb) g = float(rnd() * 12 - 6);
            Settings b = a;
            const int kind = int(rnd() * 3), bi = int(rnd() * 10);
            if (kind == 0) b.bands[bi].gainDb = float(rnd() * 24 - 12);
            else if (kind == 1) { b.graphicEnabled = true; b.graphicDb[int(rnd() * 31)] = float(rnd() * 24 - 12); }
            else b.bands[bi].q = float(0.4 + rnd() * 8);
            const double f = 60 * std::pow(100.0, rnd());
            auto gen = [&](std::size_t n, std::size_t off) {
                std::vector<float> v(n);
                for (std::size_t i = 0; i < n; ++i) v[i] = 0.05f * float(std::sin(2 * 3.14159265358979 * f * double(i + off) / 48000.0));
                return v;
            };
            auto peak = [](const float* p, std::size_t n) { double m = 0; for (std::size_t i = 0; i < n; ++i) m = std::max(m, double(std::fabs(p[i]))); return m; };
            Chain r(48000.0); r.update(b);
            auto rv = gen(48000, 0); r.process(rv.data(), rv.size(), 1);
            const double ref = peak(rv.data() + 24000, 24000);
            Chain c(48000.0); c.update(a);
            auto pv = gen(24000, 0); c.process(pv.data(), pv.size(), 1);
            const double before = peak(pv.data() + 12000, 12000);
            c.update(b);
            auto tv = gen(24000, 24000); c.process(tv.data(), tv.size(), 1);
            const double ratio = peak(tv.data(), 4800) / std::max({ref, before, 1e-4}); // overshoot beyond BOTH end states
            if (ratio > worst) { worst = ratio; worstTrial = t; }
        }
        std::printf("      worst single-change overshoot ratio: %.3f (trial %d)\n", worst, worstTrial);
        CHECK(worst < 1.3, "single-parameter transitions stay within 1.3x of the larger end-state peak (150 seeded trials)");
    }

    // 10. Slot ownership: while the publisher runs, the audio side's current plan is not touched.
    {
        Chain c(48000.0);
        std::vector<float> v(480, 0.1f);
        c.process(v.data(), v.size(), 1);
        auto checksum = [](const Plan& p) {
            double h = double(p.generation) + p.sr;
            for (auto& q : p.eq) h = h * 1.0000001 + q.b0 + 2 * q.b1 + 3 * q.b2 + 5 * q.a1 + 7 * q.a2;
            for (auto& q : p.geq) h = h * 1.0000001 + q.b0 + 2 * q.b1 + 3 * q.b2 + 5 * q.a1 + 7 * q.a2;
            return h;
        };
        std::atomic<bool> run{true};
        std::thread pub([&] { unsigned n = 0; while (run.load()) { Settings s; s.bands[3].gainDb = float(n++ % 24) - 12; s.graphicEnabled = true; s.graphicDb[n % 31] = float(n % 12); c.update(s); } });
        const double before = checksum(c.currentPlan());
        double after = before; bool stable = true;
        for (int i = 0; i < 200000; ++i) { after = checksum(c.currentPlan()); if (after != before) { stable = false; break; } }
        run = false; pub.join();
        CHECK(stable, "front plan is unchanged by concurrent publishing until process() adopts a new one");
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
