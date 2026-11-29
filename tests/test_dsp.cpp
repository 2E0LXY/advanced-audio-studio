#include "../src/core/chain.hpp"
#include "../src/core/spectrum.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);       \
            ++failures;                                                       \
        } else {                                                              \
            std::printf("ok:   %s\n", msg);                                   \
        }                                                                     \
    } while (0)

using namespace aas;

static double rmsOfTone(Chain& ch, double f, double sr, int channels = 1) {
    const std::size_t n = static_cast<std::size_t>(sr);
    std::vector<float> buf(n * channels);
    for (std::size_t i = 0; i < n; ++i)
        for (int c = 0; c < channels; ++c)
            buf[i * channels + c] =
                static_cast<float>(0.1 * std::sin(2.0 * std::numbers::pi * f * i / sr));
    ch.process(buf.data(), n, channels);
    double acc = 0;
    std::size_t cnt = 0;
    for (std::size_t i = n / 2; i < n; ++i) { // skip transient
        acc += buf[i * channels] * buf[i * channels];
        ++cnt;
    }
    return std::sqrt(acc / cnt);
}

int main() {
    const double sr = 48000.0;

    // Peaking filter: analytic response hits requested gain at centre.
    {
        auto c = BiquadCoeffs::make(FilterType::Peaking, sr, 1000, 1.0, 6.0);
        CHECK(std::fabs(c.magnitudeDb(1000, sr) - 6.0) < 0.05, "peaking +6 dB at centre");
        CHECK(std::fabs(c.magnitudeDb(50, sr)) < 0.3, "peaking flat far below centre");
    }
    // Shelves.
    {
        auto lo = BiquadCoeffs::make(FilterType::LowShelf, sr, 200, 0.707, 6.0);
        CHECK(std::fabs(lo.magnitudeDb(20, sr) - 6.0) < 0.3, "low shelf +6 dB at LF");
        auto hi = BiquadCoeffs::make(FilterType::HighShelf, sr, 6000, 0.707, -6.0);
        CHECK(std::fabs(hi.magnitudeDb(20000, sr) + 6.0) < 0.5, "high shelf -6 dB at HF");
    }
    // HPF.
    {
        auto hp = BiquadCoeffs::make(FilterType::HighPass, sr, 100, 0.7071, 0);
        CHECK(hp.magnitudeDb(20, sr) < -20.0, "HPF attenuates 20 Hz");
        CHECK(std::fabs(hp.magnitudeDb(5000, sr)) < 0.1, "HPF passes 5 kHz");
    }
    // Chain: measured gain matches analytic.
    {
        Chain ch(sr);
        Settings s;
        s.limiter.enabled = false;
        s.bands[5].gainDb = 6.0f; // 1 kHz
        s.bands[5].q = 1.0f;
        ch.update(s);
        const double out = rmsOfTone(ch, 1000, sr);
        const double in = 0.1 / std::sqrt(2.0);
        CHECK(std::fabs(20 * std::log10(out / in) - 6.0) < 0.2, "chain 1 kHz +6 dB measured");
    }
    // Bypass is bit-exact.
    {
        Chain ch(sr);
        Settings s;
        s.bypass = true;
        s.inputGainDb = 12;
        ch.update(s);
        std::vector<float> b{0.1f, -0.2f, 0.3f, -0.4f};
        auto ref = b;
        ch.process(b.data(), 4, 1);
        CHECK(b == ref, "bypass is bit-exact");
    }
    // Limiter never exceeds ceiling.
    {
        Chain ch(sr);
        Settings s;
        s.inputGainDb = 24;
        s.limiter.ceilingDb = -3.0f;
        ch.update(s);
        std::vector<float> b(48000);
        for (std::size_t i = 0; i < b.size(); ++i)
            b[i] = static_cast<float>(0.9 * std::sin(2 * std::numbers::pi * 440 * i / sr));
        ch.process(b.data(), b.size(), 1);
        float peak = 0;
        for (float v : b) peak = std::max(peak, std::fabs(v));
        CHECK(peak <= dbToLin(-3.0f) + 1e-4f, "limiter respects ceiling");
    }
    // Gate attenuates quiet signal, passes loud.
    {
        Chain ch(sr);
        Settings s;
        s.limiter.enabled = false;
        s.gate.enabled = true;
        s.gate.thresholdDb = -40.0f;
        ch.update(s);
        const double quiet = rmsOfTone(ch, 1000, sr) ; // 0.1 amplitude = -20 dBFS: passes
        CHECK(quiet > 0.06, "gate passes -20 dBFS");
        Chain ch2(sr);
        Settings s2 = s;
        s2.gate.thresholdDb = -10.0f;
        ch2.update(s2);
        const double closed = rmsOfTone(ch2, 1000, sr);
        CHECK(closed < 0.001, "gate closes below threshold");
    }
    // Compressor reduces level above threshold.
    {
        Chain ch(sr);
        Settings s;
        s.limiter.enabled = false;
        s.comp.enabled = true;
        s.comp.thresholdDb = -30.0f;
        s.comp.ratio = 4.0f;
        ch.update(s);
        const double out = rmsOfTone(ch, 1000, sr);
        CHECK(out < 0.1 / std::sqrt(2.0) * 0.7, "compressor reduces level");
    }
    // Stereo independence + no NaN with extreme params.
    {
        Chain ch(sr);
        Settings s;
        for (auto& b : s.bands) { b.gainDb = 12; b.q = 0.01f; b.freq = 1e6f; }
        ch.update(s);
        std::vector<float> b(2000, 0.5f);
        ch.process(b.data(), 1000, 2);
        bool ok = true;
        for (float v : b) ok = ok && std::isfinite(v);
        CHECK(ok, "extreme parameters stay finite");
    }

    // FFT: 1 kHz sine at 0.5 amplitude peaks at the right bin with ~-6 dBFS.
    {
        SpectrumAnalyser sa(4096, sr);
        std::vector<float> x(4096);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 1000.0 * i / sr));
        sa.push(x.data(), x.size());
        sa.compute(0.0f);
        std::size_t peak = 0;
        for (std::size_t k = 1; k < sa.bins(); ++k)
            if (sa.db()[k] > sa.db()[peak]) peak = k;
        CHECK(std::fabs(sa.binFreq(peak) - 1000.0) < 12.0, "FFT peak at 1 kHz");
        CHECK(std::fabs(sa.db()[peak] + 6.0) < 1.5, "FFT peak amplitude ~-6 dBFS");
    }
    // Response curve: flat by default; +6 dB band shows at its centre.
    {
        Settings s;
        CHECK(std::fabs(eqResponseDb(s, 1000, sr)) < 0.01, "response flat by default");
        s.bands[5].gainDb = 6.0f;
        CHECK(std::fabs(eqResponseDb(s, 1000, sr) - 6.0) < 0.5, "response shows +6 dB at 1 kHz");
        s.bypass = true;
        CHECK(eqResponseDb(s, 1000, sr) == 0.0, "response flat when bypassed");
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
