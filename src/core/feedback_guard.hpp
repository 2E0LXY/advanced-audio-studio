// Acoustic-feedback (howl) detector and a corrective cut on the 31-band graphic EQ.
// Control/UI-thread code (allocates, uses FFT): never call from the audio thread.
// Heuristic: a narrow spectral peak that is loud, very prominent over the median floor, stays on the same
// bin for a hold time, and is either still growing or already close to full scale.
// Known limitation: a loud, steady, pure sine (test tone, held synth note) looks the same and will trigger.
#pragma once
#include "graphic_eq.hpp"
#include "spectrum.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace aas {

struct FeedbackEvent {
    double freqHz = 0;
    float peakDb = -120;
    float prominenceDb = 0;
};

struct FeedbackConfig {
    double minHz = 150, maxHz = 12000;
    float minPeakDb = -40.0f;       // ignore anything quieter
    float minProminenceDb = 30.0f;  // peak above the median level of the searched range
    double holdSec = 0.25;          // same bin (+/-1) for this long
    float growthDb = 6.0f;          // ... and grown by this much since the hold started
    float loudDb = -15.0f;          // ... or already at least this loud
    double cooldownSec = 1.5;       // quiet period after an event, so the cut can take effect
};

class FeedbackDetector {
public:
    explicit FeedbackDetector(FeedbackConfig c = {}) : cfg_(c) {}

    // `a` must have had compute(0.0f) called for the current frame. frameSec = time since the last call.
    std::optional<FeedbackEvent> update(const SpectrumAnalyser& a, double frameSec) {
        if (cooldown_ > 0) { cooldown_ -= frameSec; reset(); return std::nullopt; }
        const auto& db = a.db();
        std::size_t lo = 1, hi = a.bins() - 1;
        while (lo < hi && a.binFreq(lo) < cfg_.minHz) ++lo;
        while (hi > lo && a.binFreq(hi) > cfg_.maxHz) --hi;
        if (hi <= lo + 8) return std::nullopt;
        std::size_t k = lo;
        for (std::size_t i = lo; i <= hi; ++i) if (db[i] > db[k]) k = i;
        scratch_.assign(db.begin() + static_cast<std::ptrdiff_t>(lo), db.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
        std::nth_element(scratch_.begin(), scratch_.begin() + static_cast<std::ptrdiff_t>(scratch_.size() / 2), scratch_.end());
        const float median = scratch_[scratch_.size() / 2];
        const float peak = db[k], prom = peak - median;
        if (peak < cfg_.minPeakDb || prom < cfg_.minProminenceDb) { reset(); return std::nullopt; }
        const bool same = held_ > 0 && (k + 1 >= lastK_ && k <= lastK_ + 1);
        if (!same) { held_ = 0; startDb_ = peak; }
        lastK_ = k;
        held_ += frameSec;
        if (held_ >= cfg_.holdSec && (peak - startDb_ >= cfg_.growthDb || peak >= cfg_.loudDb)) {
            FeedbackEvent e{a.binFreq(k), peak, prom};
            cooldown_ = cfg_.cooldownSec;
            reset();
            return e;
        }
        return std::nullopt;
    }

    // Start a quiet period (e.g. because a sibling detector, another channel, just fired).
    void suppress(double sec) { cooldown_ = std::max(cooldown_, sec); reset(); }
    double cooldownSec() const { return cfg_.cooldownSec; }

private:
    void reset() { held_ = 0; }
    FeedbackConfig cfg_;
    std::vector<float> scratch_;
    std::size_t lastK_ = 0;
    double held_ = 0, cooldown_ = 0;
    float startDb_ = -120;
};

// Lower the graphic band nearest `freqHz` by stepDb (floor at the slider minimum). Returns the band index.
inline int applyFeedbackCut(GraphicGains& gains, double freqHz, float stepDb = 6.0f, float floorDb = -kGraphicSliderMaxDb) {
    int best = 0;
    double bestD = 1e9;
    for (int i = 0; i < kGraphicBands; ++i) {
        const double d = std::fabs(std::log2(freqHz / static_cast<double>(kGraphicFreqs[static_cast<std::size_t>(i)])));
        if (d < bestD) { bestD = d; best = i; }
    }
    float& g = gains[static_cast<std::size_t>(best)];
    g = std::max(g - stepDb, floorDb);
    return best;
}

} // namespace aas
