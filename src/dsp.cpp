#include "dsp.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace aas {
const std::array<double, kBands> kFrequencies = {20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500, 16000, 20000};
void Biquad::setPeaking(double sampleRate, double frequency, double gainDb, double q) {
    // RBJ audio EQ cookbook; frequencies above Nyquist are safely bypassed.
    if (!(sampleRate >= 8000 && sampleRate <= 384000) || !(frequency > 0 && frequency < sampleRate * 0.49) || !(q > 0) || !std::isfinite(gainDb) || std::abs(gainDb) < 1e-9) {
        b0 = 1; b1 = b2 = a1 = a2 = 0;
        reset();
        return;
    }
    const auto A = std::pow(10.0, gainDb / 40.0);
    const auto omega = 2.0 * std::numbers::pi * frequency / sampleRate;
    const auto alpha = std::sin(omega) / (2.0 * q);
    const auto norm = 1.0 / (1.0 + alpha / A);
    b0 = (1.0 + alpha * A) * norm;
    b1 = -2.0 * std::cos(omega) * norm;
    b2 = (1.0 - alpha * A) * norm;
    a1 = b1;
    a2 = (1.0 - alpha / A) * norm;
    reset();
}
double Biquad::process(double x) noexcept {
    const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    return y;
}
bool Equalizer::configure(double sampleRate, std::uint32_t channels) {
    if (!std::isfinite(sampleRate) || sampleRate < 8000 || sampleRate > 384000 || channels == 0 || channels > kMaxChannels) return false;
    sampleRate_ = sampleRate;
    channels_ = channels;
    for (std::size_t i = 0; i < kBands; ++i) refreshBand(i);
    return true;
}
void Equalizer::refreshBand(std::size_t band) {
    for (auto& channel : filters_) channel[band].setPeaking(sampleRate_, kFrequencies[band], gains_[band]);
}
bool Equalizer::setBand(std::size_t index, double gainDb) {
    if (index >= kBands || !std::isfinite(gainDb) || gainDb < -12 || gainDb > 12) return false;
    gains_[index] = gainDb;
    refreshBand(index);
    return true;
}
bool Equalizer::setPreamp(double gainDb) {
    if (!std::isfinite(gainDb) || gainDb < -30 || gainDb > 0) return false;
    preamp_ = std::pow(10.0, gainDb / 20.0);
    return true;
}
void Equalizer::reset() noexcept {
    for (auto& channel : filters_) for (auto& filter : channel) filter.reset();
}
void Equalizer::processInterleaved(float* samples, std::size_t frames) noexcept {
    if (!samples || !enabled_) return;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t ch = 0; ch < channels_; ++ch) {
            const auto at = frame * channels_ + ch;
            auto y = static_cast<double>(samples[at]) * preamp_;
            for (auto& filter : filters_[ch]) y = filter.process(y);
            // Initial MVP guard only: preventing PCM overflow is not a mastering limiter.
            samples[at] = std::isfinite(y) ? static_cast<float>(std::clamp(y, -1.0, 1.0)) : 0.0f;
        }
    }
}
}