#pragma once
// Radix-2 FFT spectrum analyser plus combined EQ response curve.
#include "chain.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

namespace aas {

class SpectrumAnalyser {
public:
    // size must be a power of two.
    explicit SpectrumAnalyser(std::size_t size = 4096, double sampleRate = 48000.0)
        : n_(size), sr_(sampleRate), window_(size), buf_(size, 0.0f), fft_(size), db_(size / 2, -120.0f) {
        double sum = 0;
        for (std::size_t i = 0; i < n_; ++i) {
            window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / (n_ - 1)));
            sum += window_[i];
        }
        norm_ = static_cast<float>(2.0 / sum); // amplitude-correct for a sine
    }

    void setSampleRate(double sr) { sr_ = sr; }

    // Slide new mono samples into the analysis window.
    void push(const float* x, std::size_t n) {
        if (n >= n_) {
            std::copy(x + (n - n_), x + n, buf_.begin());
        } else {
            std::move(buf_.begin() + static_cast<std::ptrdiff_t>(n), buf_.end(), buf_.begin());
            std::copy(x, x + n, buf_.end() - static_cast<std::ptrdiff_t>(n));
        }
    }

    // Compute spectrum; smoothing 0..1 blends with the previous frame (decay only on falling bins).
    void compute(float smoothing = 0.7f) {
        for (std::size_t i = 0; i < n_; ++i) fft_[i] = {buf_[i] * window_[i], 0.0f};
        transform();
        for (std::size_t k = 0; k < n_ / 2; ++k) {
            const float mag = std::abs(fft_[k]) * norm_;
            const float d = 20.0f * std::log10(mag > 1e-7f ? mag : 1e-7f);
            db_[k] = d > db_[k] ? d : smoothing * db_[k] + (1.0f - smoothing) * d;
        }
    }

    std::size_t bins() const { return n_ / 2; }
    double binFreq(std::size_t k) const { return sr_ * static_cast<double>(k) / static_cast<double>(n_); }
    const std::vector<float>& db() const { return db_; }

    // dB at an arbitrary frequency (nearest bin).
    float dbAt(double f) const {
        const std::size_t k = static_cast<std::size_t>(std::lround(f * static_cast<double>(n_) / sr_));
        return db_[std::min(k, db_.size() - 1)];
    }

private:
    void transform() {
        // Bit-reversal permutation.
        for (std::size_t i = 1, j = 0; i < n_; ++i) {
            std::size_t bit = n_ >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(fft_[i], fft_[j]);
        }
        for (std::size_t len = 2; len <= n_; len <<= 1) {
            const float ang = -2.0f * static_cast<float>(std::numbers::pi) / static_cast<float>(len);
            const std::complex<float> wl(std::cos(ang), std::sin(ang));
            for (std::size_t i = 0; i < n_; i += len) {
                std::complex<float> w(1.0f, 0.0f);
                for (std::size_t j = 0; j < len / 2; ++j) {
                    const auto u = fft_[i + j];
                    const auto v = fft_[i + j + len / 2] * w;
                    fft_[i + j] = u + v;
                    fft_[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }

    std::size_t n_;
    double sr_;
    float norm_ = 1.0f;
    std::vector<float> window_, buf_;
    std::vector<std::complex<float>> fft_;
    std::vector<float> db_;
};

// Combined magnitude response (dB) of HPF + EQ bands at frequency f. Ignores dynamics.
inline double eqResponseDb(const Settings& s, double f, double sampleRate) {
    if (s.bypass) return 0.0;
    double db = 0.0;
    if (s.hpfEnabled)
        db += BiquadCoeffs::make(FilterType::HighPass, sampleRate, s.hpfFreq, 0.7071, 0.0).magnitudeDb(f, sampleRate);
    for (const auto& b : s.bands) {
        if (!b.enabled) continue;
        db += BiquadCoeffs::make(b.type, sampleRate, b.freq, b.q, b.gainDb).magnitudeDb(f, sampleRate);
    }
    return db;
}

} // namespace aas
