#pragma once
// Biquad filter (RBJ cookbook), transposed direct form II. Real-time safe: no allocation.
#include <cmath>
#include <numbers>

#include "rt.hpp"

namespace aas {

enum class FilterType { Peaking, LowShelf, HighShelf, LowPass, HighPass, Notch };

struct BiquadCoeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    static BiquadCoeffs make(FilterType type, double sampleRate, double freq,
                             double q, double gainDb) {
        // Sanitise every input: non-finite or absurd values (corrupt presets, UI bugs) must never
        // produce NaN coefficients, which would poison the filter state permanently.
        if (!(sampleRate >= 8000.0 && sampleRate <= 768000.0)) return {};
        const double nyq = sampleRate * 0.5;
        freq = std::isfinite(freq) ? freq : 1000.0;
        freq = freq < 10.0 ? 10.0 : (freq > nyq * 0.99 ? nyq * 0.99 : freq);
        q = std::isfinite(q) ? q : 1.0;
        q = q < 0.05 ? 0.05 : (q > 50.0 ? 50.0 : q);
        gainDb = std::isfinite(gainDb) ? gainDb : 0.0;
        gainDb = gainDb < -30.0 ? -30.0 : (gainDb > 30.0 ? 30.0 : gainDb);

        const double w0 = 2.0 * std::numbers::pi * freq / sampleRate;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double A = std::pow(10.0, gainDb / 40.0);

        double b0, b1, b2, a0, a1, a2;
        switch (type) {
        case FilterType::Peaking:
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        case FilterType::LowShelf: {
            const double t = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + t);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - t);
            a0 = (A + 1) + (A - 1) * cw + t;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - t;
            break;
        }
        case FilterType::HighShelf: {
            const double t = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + t);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - t);
            a0 = (A + 1) - (A - 1) * cw + t;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - t;
            break;
        }
        case FilterType::LowPass:
            b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case FilterType::HighPass:
            b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case FilterType::Notch:
        default:
            b0 = 1; b1 = -2 * cw; b2 = 1;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        }
        const BiquadCoeffs c{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
        if (!(std::isfinite(c.b0) && std::isfinite(c.b1) && std::isfinite(c.b2) &&
              std::isfinite(c.a1) && std::isfinite(c.a2)))
            return {};
        return c;
    }

    bool isIdentity() const { return b0 == 1 && b1 == 0 && b2 == 0 && a1 == 0 && a2 == 0; }
    bool operator==(const BiquadCoeffs&) const = default;

    // Magnitude response in dB at frequency f.
    double magnitudeDb(double f, double sampleRate) const {
        const double w = 2.0 * std::numbers::pi * f / sampleRate;
        const double c1 = std::cos(w), s1 = std::sin(w);
        const double c2 = std::cos(2 * w), s2 = std::sin(2 * w);
        const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
        const double dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
        const double m = (nr * nr + ni * ni) / (dr * dr + di * di);
        return 10.0 * std::log10(m > 1e-30 ? m : 1e-30);
    }
};

class Biquad {
public:
    // Immediate change (use only when the filter is silent or for tests).
    void setCoeffs(const BiquadCoeffs& c) { c_ = c; target_ = c; remaining_ = 0; identity_ = c.isIdentity(); goIdle_ = false; }

    // Glide linearly to `t` over `samples` samples. Plain arithmetic only: safe on the audio thread.
    //  - An identity target switches the filter off. Instead of cutting it, the numerator glides to
    //    the denominator (pole/zero cancellation, a transparent filter whose state then decays on
    //    its own); only when that state is negligible does the filter go idle and get skipped.
    //  - Switching on from idle starts from the target's own transparent form (numerator equal to
    //    the denominator) with a cleared state, so the poles never move while the zeros glide in.
    //  - Active-to-active changes glide all five coefficients; the (a1, a2) stability triangle is
    //    convex, so intermediate sets are stable when both end points are. An unchanged target never
    //    restarts a glide in progress.
    void rampTo(const BiquadCoeffs& t, int samples) {
        const bool toIdentity = t.isIdentity();
        if (idle()) {
            if (toIdentity) return;
            z1_ = z2_ = 0;
            c_ = transparent(t);
            identity_ = false;
        } else if (toIdentity) {
            if (goIdle_) return;                       // already on its way out
            goIdle_ = true;
            beginGlide(transparent(c_), samples);
            return;
        } else if (t == target_ && !goIdle_) {
            return;
        }
        goIdle_ = false;
        beginGlide(t, samples);
    }
    // True when the filter is exactly identity and not moving: the caller may skip process().
    bool idle() const { return identity_ && remaining_ == 0; }
    void reset() { z1_ = z2_ = 0; }
    bool stateFinite() const { return std::isfinite(z1_) && std::isfinite(z2_); }

    float process(float x) {
        if (remaining_ > 0) {
            c_.b0 += d_.b0; c_.b1 += d_.b1; c_.b2 += d_.b2; c_.a1 += d_.a1; c_.a2 += d_.a2;
            if (--remaining_ == 0) { c_ = target_; identity_ = c_.isIdentity() && !goIdle_; }
        }
        const double in = x;
        const double out = c_.b0 * in + z1_;
        z1_ = c_.b1 * in - c_.a1 * out + z2_;
        z2_ = c_.b2 * in - c_.a2 * out;
        if (goIdle_ && remaining_ == 0 && std::fabs(z1_) < 1e-9 && std::fabs(z2_) < 1e-9) {
            c_ = target_ = BiquadCoeffs{}; z1_ = z2_ = 0; identity_ = true; goIdle_ = false; // switched off
            return static_cast<float>(out);
        }
        // Self-heal: a NaN/Inf or runaway state (comparison is false for NaN) is cleared at once
        // instead of silencing the channel until restart.
        if (!(std::fabs(z1_) < 1e15 && std::fabs(z2_) < 1e15)) {
            z1_ = z2_ = 0;
            return 0.0f;
        }
        return static_cast<float>(out);
    }

private:
    static BiquadCoeffs transparent(const BiquadCoeffs& t) { return {1.0, t.a1, t.a2, t.a1, t.a2}; }
    void beginGlide(const BiquadCoeffs& t, int samples) {
        target_ = t;
        if (samples <= 1) { c_ = t; remaining_ = 0; return; }
        const double k = 1.0 / samples;
        d_ = {(t.b0 - c_.b0) * k, (t.b1 - c_.b1) * k, (t.b2 - c_.b2) * k, (t.a1 - c_.a1) * k, (t.a2 - c_.a2) * k};
        remaining_ = samples;
    }
    BiquadCoeffs c_{}, target_{}, d_{0, 0, 0, 0, 0};
    int remaining_ = 0;
    bool identity_ = true;
    bool goIdle_ = false;
    double z1_ = 0, z2_ = 0;
};

} // namespace aas
