// 31-band graphic EQ: response accuracy, interaction compensation, sample-rate handling, safety.
// Automated tests only: no audio hardware is involved.
#include "../src/core/chain.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <vector>

using namespace aas;

static int failures = 0;
#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++failures; } \
        else std::printf("ok:   %s\n", msg);                                       \
    } while (0)

// Measured gain (dB) of the whole Chain for a sine at f, after the transient has settled.
static double measure(Chain& c, double sr, double f, float amp = 0.05f) {
    const std::size_t n = static_cast<std::size_t>(sr);          // 1 s
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * f * static_cast<double>(i) / sr));
    c.process(v.data(), n, 1);
    double e = 0;
    const std::size_t from = n / 2;
    for (std::size_t i = from; i < n; ++i) e += static_cast<double>(v[i]) * v[i];
    const double rms = std::sqrt(e / static_cast<double>(n - from));
    return 20.0 * std::log10(rms / (amp / std::sqrt(2.0)));
}

static Settings graphicOnly(const GraphicGains& g) {
    Settings s;
    for (auto& b : s.bands) { b.gainDb = 0; }
    s.comp.ratio = 1.0f; s.comp.makeupDb = 0.0f; s.comp.thresholdDb = 0.0f;
    s.gate.thresholdDb = -120.0f;
    s.limiter.ceilingDb = 0.0f;
    s.graphicEnabled = true;
    s.graphicDb = g;
    return s;
}

int main() {
    CHECK(std::fabs(kGraphicQ - 1.0 / (2.0 * std::sinh(std::log(2.0) / 2.0 / 3.0))) < 1e-3, "Q matches 1/3-octave bandwidth");
    CHECK(kGraphicFreqs.size() == 31 && kGraphicFreqs[0] == 20.0f && kGraphicFreqs[30] == 20000.0f, "31 ISO centres 20 Hz-20 kHz");

    // All zero: bank inactive, the chain passes audio through unchanged in level.
    {
        Chain c(48000.0); c.update(graphicOnly({}));
        CHECK(std::fabs(measure(c, 48000.0, 1000.0)) < 0.05, "flat graphic EQ is transparent");
    }

    for (double sr : {44100.0, 48000.0, 96000.0}) {
        char m[160];
        // Single band +6 dB at 1 kHz.
        {
            GraphicGains g{}; g[17] = 6.0f;
            Chain c(sr); c.update(graphicOnly(g));
            const double got = measure(c, sr, 1000.0);
            std::snprintf(m, sizeof m, "%.0f Hz: single band +6 dB reads %.2f dB at 1 kHz", sr, got);
            CHECK(std::fabs(got - 6.0) < 0.3, m);
        }
        // All sliders +6 dB: uncompensated cascade would give about +24 dB.
        {
            GraphicGains g; g.fill(6.0f);
            Chain c(sr); c.update(graphicOnly(g));
            const double got = measure(c, sr, 1000.0);
            std::snprintf(m, sizeof m, "%.0f Hz: all sliders +6 dB reads %.2f dB at 1 kHz (target 6)", sr, got);
            CHECK(std::fabs(got - 6.0) < 0.5, m);
        }
        // Mixed profile: analytic response at every usable centre within 0.5 dB of target.
        {
            GraphicGains t{};
            for (int i = 0; i < kGraphicBands; ++i) t[i] = static_cast<float>(10.0 * std::sin(i * 0.7) * ((i % 5 == 0) ? 1.0 : 0.6));
            const GraphicGains comp = compensateGraphic(t, sr);
            double worst = 0;
            for (int i = 0; i < kGraphicBands; ++i)
                if (graphicBandUsable(i, sr)) worst = std::max(worst, std::fabs(graphicResponseDb(comp, sr, kGraphicFreqs[i]) - t[i]));
            std::snprintf(m, sizeof m, "%.0f Hz: mixed profile worst centre error %.3f dB", sr, worst);
            CHECK(worst < 0.5, m);
        }
    }

    // Alternating +/-12 dB is the hardest pattern; error stays bounded and gains stay clamped.
    {
        GraphicGains t{};
        for (int i = 0; i < kGraphicBands; ++i) t[i] = (i % 2) ? -12.0f : 12.0f;
        const GraphicGains comp = compensateGraphic(t, 48000.0);
        double worst = 0, maxg = 0;
        for (int i = 0; i < kGraphicBands; ++i) {
            worst = std::max(worst, std::fabs(graphicResponseDb(comp, 48000.0, kGraphicFreqs[i]) - t[i]));
            maxg = std::max(maxg, static_cast<double>(std::fabs(comp[i])));
        }
        std::printf("      alternating worst error %.2f dB, max filter gain %.1f dB\n", worst, maxg);
        CHECK(maxg <= kGraphicFilterMaxDb + 1e-3 && worst < 3.0, "alternating +/-12 dB stays clamped and bounded");
    }

    // Sample-rate change recomputes compensation.
    {
        GraphicGains g; g.fill(6.0f);
        Chain c(48000.0); c.update(graphicOnly(g));
        c.setSampleRate(96000.0);
        const double got = measure(c, 96000.0, 1000.0);
        CHECK(std::fabs(got - 6.0) < 0.5, "setSampleRate recompensates (96 kHz, all +6 dB)");
    }

    // Low rate: bands above 0.45 fs are ignored, nothing blows up.
    {
        GraphicGains g; g.fill(6.0f);
        const GraphicGains comp = compensateGraphic(g, 16000.0);
        bool ok = true;
        for (int i = 0; i < kGraphicBands; ++i) if (!graphicBandUsable(i, 16000.0) && comp[i] != 0.0f) ok = false;
        CHECK(ok, "unusable bands near Nyquist get zero gain at 16 kHz");
    }

    // Hostile values are sanitised: no NaN/Inf reaches the output.
    {
        Settings s = graphicOnly({});
        s.graphicDb[3] = std::numeric_limits<float>::quiet_NaN();
        s.graphicDb[4] = 1e30f;
        s.graphicDb[5] = -std::numeric_limits<float>::infinity();
        Chain c(48000.0); c.update(s);
        std::vector<float> v(48000, 0.1f);
        c.process(v.data(), v.size(), 1);
        bool finite = true; for (float x : v) if (!std::isfinite(x)) finite = false;
        CHECK(finite, "NaN/Inf/huge graphic gains are sanitised");
        CHECK(c.pendingSettings().graphicDb[4] == kGraphicSliderMaxDb, "slider value clamped to +12 dB");
    }

    // Headroom indicator.
    {
        GraphicGains g{}; g[17] = 6.0f;
        CHECK(std::fabs(graphicPeakBoostDb(g, 48000.0) - 6.0) < 0.3, "peak boost reports about +6 dB for one +6 dB band");
        CHECK(graphicPeakBoostDb({}, 48000.0) == 0.0, "peak boost is 0 for a flat bank");
        GraphicGains cut; cut.fill(-6.0f);
        CHECK(graphicPeakBoostDb(compensateGraphic(cut, 48000.0), 48000.0) < 0.5, "cut-only bank needs no headroom");
    }

    // Toggling the bank off and on does not poison the output.
    {
        GraphicGains g; g.fill(3.0f);
        Settings on = graphicOnly(g), off = on; off.graphicEnabled = false;
        Chain c(48000.0);
        std::vector<float> v(4800, 0.2f);
        bool finite = true;
        for (int k = 0; k < 20; ++k) { c.update(k % 2 ? on : off); c.process(v.data(), v.size(), 1); for (float x : v) if (!std::isfinite(x)) finite = false; std::fill(v.begin(), v.end(), 0.2f); }
        CHECK(finite, "enable/disable cycling stays finite");
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
