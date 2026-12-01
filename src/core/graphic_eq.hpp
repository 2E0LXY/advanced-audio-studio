#pragma once
// 31-band, 1/3-octave graphic equaliser maths (ISO centres 20 Hz - 20 kHz).
//
// Each band is a peaking biquad with Q = 4.318 (1/3-octave bandwidth). Cascaded peaking filters
// overlap, so naively setting every slider to +6 dB gives about +24 dB at 1 kHz. compensateGraphic()
// solves for the per-filter gains whose *combined* response hits the slider targets at the band
// centres. It allocates nothing but is not cheap (a few thousand coefficient evaluations): call it
// from the UI/control thread only, never from the audio thread.
#include "biquad.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aas {

constexpr int kGraphicBands = 31;
constexpr double kGraphicQ = 4.318;       // 1 / (2 sinh(ln2/2 * 1/3))
constexpr float kGraphicSliderMaxDb = 12.0f;
constexpr float kGraphicFilterMaxDb = 24.0f;

using GraphicGains = std::array<float, kGraphicBands>;

inline constexpr std::array<float, kGraphicBands> kGraphicFreqs = {
    20,   25,   31.5f, 40,   50,   63,   80,    100,   125,   160,  200,
    250,  315,  400,   500,  630,  800,  1000,  1250,  1600,  2000, 2500,
    3150, 4000, 5000,  6300, 8000, 10000, 12500, 16000, 20000};

// Bands too close to Nyquist are dropped: a peaking filter there is not a 1/3-octave bell any more.
inline bool graphicBandUsable(int i, double sampleRate) { return kGraphicFreqs[i] <= 0.45 * sampleRate; }

// Combined magnitude response (dB) of the filter bank with the given per-filter gains at f.
inline double graphicResponseDb(const GraphicGains& filterDb, double sampleRate, double f) {
    double sum = 0;
    for (int j = 0; j < kGraphicBands; ++j) {
        if (!graphicBandUsable(j, sampleRate) || std::fabs(filterDb[j]) < 1e-4f) continue;
        sum += BiquadCoeffs::make(FilterType::Peaking, sampleRate, kGraphicFreqs[j], kGraphicQ, filterDb[j])
                   .magnitudeDb(f, sampleRate);
    }
    return sum;
}

namespace detail {

using Matrix = std::array<std::array<double, kGraphicBands>, kGraphicBands>;

// Gauss-Jordan inverse with partial pivoting. Returns false if singular.
inline bool invert(Matrix a, Matrix& inv) {
    constexpr int n = kGraphicBands;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) inv[i][j] = (i == j) ? 1.0 : 0.0;
    for (int c = 0; c < n; ++c) {
        int p = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-12) return false;
        std::swap(a[p], a[c]);
        std::swap(inv[p], inv[c]);
        const double d = 1.0 / a[c][c];
        for (int j = 0; j < n; ++j) { a[c][j] *= d; inv[c][j] *= d; }
        for (int r = 0; r < n; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < n; ++j) { a[r][j] -= f * a[c][j]; inv[r][j] -= f * inv[c][j]; }
        }
    }
    return true;
}

} // namespace detail

// Returns the per-filter gains (dB, clamped to +/-kGraphicFilterMaxDb) whose combined response at
// each usable band centre equals the slider target. Unusable bands get 0.
inline GraphicGains compensateGraphic(const GraphicGains& target, double sampleRate) {
    GraphicGains out{};
    bool any = false;
    for (int i = 0; i < kGraphicBands; ++i)
        if (graphicBandUsable(i, sampleRate) && std::fabs(target[i]) > 1e-4f) any = true;
    if (!any) return out;

    // Influence matrix: response at centre i of filter j set to +1 dB. Unusable bands become identity.
    detail::Matrix m{}, inv{};
    for (int i = 0; i < kGraphicBands; ++i)
        for (int j = 0; j < kGraphicBands; ++j) {
            if (!graphicBandUsable(i, sampleRate) || !graphicBandUsable(j, sampleRate)) m[i][j] = (i == j) ? 1.0 : 0.0;
            else m[i][j] = BiquadCoeffs::make(FilterType::Peaking, sampleRate, kGraphicFreqs[j], kGraphicQ, 1.0)
                               .magnitudeDb(kGraphicFreqs[i], sampleRate);
        }
    if (!detail::invert(m, inv)) { // cannot happen for sane rates; fall back to uncompensated
        for (int i = 0; i < kGraphicBands; ++i) if (graphicBandUsable(i, sampleRate)) out[i] = target[i];
        return out;
    }

    std::array<double, kGraphicBands> g{};
    std::array<double, kGraphicBands> err{};
    for (int i = 0; i < kGraphicBands; ++i) err[i] = graphicBandUsable(i, sampleRate) ? target[i] : 0.0;
    // Newton-style refinement: the first pass is the linear solution, later passes correct the small
    // non-linearity of dB response versus gain.
    for (int iter = 0; iter < 4; ++iter) {
        for (int i = 0; i < kGraphicBands; ++i) {
            double d = 0;
            for (int j = 0; j < kGraphicBands; ++j) d += inv[i][j] * err[j];
            g[i] = std::clamp(g[i] + d, -double(kGraphicFilterMaxDb), double(kGraphicFilterMaxDb));
            out[i] = static_cast<float>(g[i]);
        }
        double worst = 0;
        for (int i = 0; i < kGraphicBands; ++i) {
            if (!graphicBandUsable(i, sampleRate)) { err[i] = 0; continue; }
            err[i] = target[i] - graphicResponseDb(out, sampleRate, kGraphicFreqs[i]);
            worst = std::max(worst, std::fabs(err[i]));
        }
        if (worst < 0.01) break;
    }
    return out;
}

// Largest steady-state boost (dB, >= 0) of the bank's magnitude response, sampled on a 2 % frequency
// grid from 20 Hz to 20 kHz. It is an indicator, NOT a clipping guarantee: a broadband or
// transient signal can peak higher than any single-frequency gain, the parametric bands are not
// included, and phase shifts change waveform peaks. True-peak protection is a separate task.
inline double graphicPeakBoostDb(const GraphicGains& filterDb, double sampleRate) {
    double peak = 0;
    for (double f = 20.0; f <= 20000.0 && f < 0.5 * sampleRate; f *= 1.02)
        peak = std::max(peak, graphicResponseDb(filterDb, sampleRate, f));
    return peak;
}

} // namespace aas
