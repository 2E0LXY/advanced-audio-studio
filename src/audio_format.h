#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
namespace aas {
inline float pcm16ToFloat(std::int16_t v) noexcept { return static_cast<float>(v) / 32768.0f; }
inline std::int16_t floatToPcm16(float v) noexcept {
    if (!std::isfinite(v)) return 0;
    const auto scaled = std::lround(std::clamp(v, -1.0f, 1.0f) * 32768.0f);
    return static_cast<std::int16_t>(std::clamp(scaled, -32768L, 32767L));
}
inline float sanitiseFloat(float v) noexcept {
    return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
}
}
