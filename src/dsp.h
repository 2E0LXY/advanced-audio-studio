#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace aas {
constexpr std::size_t kBands = 31;
extern const std::array<double, kBands> kFrequencies;
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void setPeaking(double sampleRate, double frequency, double gainDb, double q = 1.41);
    double process(double sample) noexcept;
    void reset() noexcept { x1 = x2 = y1 = y2 = 0; }
};
class Equalizer {
public:
    bool configure(double sampleRate, std::uint32_t channels);
    bool setBand(std::size_t index, double gainDb);
    bool setPreamp(double gainDb);
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }
    [[nodiscard]] double gain(std::size_t index) const noexcept { return gains_[index]; }
    [[nodiscard]] double sampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] std::uint32_t channels() const noexcept { return channels_; }
    void processInterleaved(float* samples, std::size_t frames) noexcept;
    void reset() noexcept;
private:
    static constexpr std::uint32_t kMaxChannels = 8;
    void refreshBand(std::size_t band);
    double sampleRate_ = 48000;
    std::uint32_t channels_ = 2;
    double preamp_ = 1;
    bool enabled_ = true;
    std::array<double, kBands> gains_{};
    std::array<std::array<Biquad, kBands>, kMaxChannels> filters_{};
};
}