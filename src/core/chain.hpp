#pragma once
// Processing chain: input gain -> HPF -> EQ bands -> gate -> compressor -> limiter -> output gain.
// Parameter updates are published via a mutex-protected snapshot plus an atomic dirty flag: the UI
// thread writes a full, sanitised Settings snapshot; the audio thread applies it at block start
// (try_lock only, never blocks). No allocation or locking is performed per sample.
#include "biquad.hpp"
#include "dynamics.hpp"
#include "graphic_eq.hpp"
#include "rt.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <vector>

namespace aas {

constexpr int kMaxChannels = 2;
constexpr int kNumBands = 10;

struct BandParams {
    FilterType type = FilterType::Peaking;
    float freq = 1000.0f;
    float q = 1.0f;
    float gainDb = 0.0f;
    bool enabled = true;
};

struct Settings {
    float inputGainDb = 0.0f;
    float outputGainDb = 0.0f;
    bool bypass = false;
    bool hpfEnabled = false;
    float hpfFreq = 80.0f;
    std::array<BandParams, kNumBands> bands = defaultBands();
    // 31-band graphic EQ. graphicDb holds the slider targets (+/-12 dB). graphicApplied is the
    // interaction-compensated per-filter gain, filled in by Chain::update(); callers leave it alone.
    bool graphicEnabled = false;
    GraphicGains graphicDb{};
    GraphicGains graphicApplied{};
    GateParams gate;
    CompressorParams comp;
    LimiterParams limiter;

    static std::array<BandParams, kNumBands> defaultBands() {
        constexpr float f[kNumBands] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        std::array<BandParams, kNumBands> b{};
        for (int i = 0; i < kNumBands; ++i) {
            b[i].freq = f[i];
            b[i].q = 1.41f;
        }
        b[0].type = FilterType::LowShelf;
        b[kNumBands - 1].type = FilterType::HighShelf;
        return b;
    }
};

// Clamp every field to a safe range; non-finite values fall back to defaults. Applied to all
// settings before they reach the audio thread, so presets or UI bugs cannot inject NaN/Inf.
inline Settings sanitised(Settings s) {
    const Settings d{};
    s.inputGainDb = clampOr(s.inputGainDb, -60.0f, 24.0f, d.inputGainDb);
    s.outputGainDb = clampOr(s.outputGainDb, -60.0f, 24.0f, d.outputGainDb);
    s.hpfFreq = clampOr(s.hpfFreq, 10.0f, 1000.0f, d.hpfFreq);
    for (int i = 0; i < kNumBands; ++i) {
        auto& b = s.bands[i];
        const auto& db = d.bands[i];
        const int t = static_cast<int>(b.type);
        if (t < 0 || t > static_cast<int>(FilterType::Notch)) b.type = db.type;
        b.freq = clampOr(b.freq, 10.0f, 96000.0f, db.freq);
        b.q = clampOr(b.q, 0.05f, 50.0f, db.q);
        b.gainDb = clampOr(b.gainDb, -24.0f, 24.0f, 0.0f);
    }
    for (int i = 0; i < kGraphicBands; ++i) {
        s.graphicDb[i] = clampOr(s.graphicDb[i], -kGraphicSliderMaxDb, kGraphicSliderMaxDb, 0.0f);
        s.graphicApplied[i] = clampOr(s.graphicApplied[i], -kGraphicFilterMaxDb, kGraphicFilterMaxDb, 0.0f);
    }
    s.gate.thresholdDb = clampOr(s.gate.thresholdDb, -120.0f, 0.0f, d.gate.thresholdDb);
    s.gate.attackMs = clampOr(s.gate.attackMs, 0.0f, 1000.0f, d.gate.attackMs);
    s.gate.releaseMs = clampOr(s.gate.releaseMs, 0.0f, 5000.0f, d.gate.releaseMs);
    s.gate.rangeDb = clampOr(s.gate.rangeDb, -120.0f, 0.0f, d.gate.rangeDb);
    s.comp.thresholdDb = clampOr(s.comp.thresholdDb, -80.0f, 0.0f, d.comp.thresholdDb);
    s.comp.ratio = clampOr(s.comp.ratio, 1.0f, 100.0f, d.comp.ratio);
    s.comp.attackMs = clampOr(s.comp.attackMs, 0.0f, 1000.0f, d.comp.attackMs);
    s.comp.releaseMs = clampOr(s.comp.releaseMs, 0.0f, 5000.0f, d.comp.releaseMs);
    s.comp.makeupDb = clampOr(s.comp.makeupDb, -24.0f, 24.0f, d.comp.makeupDb);
    s.limiter.ceilingDb = clampOr(s.limiter.ceilingDb, -24.0f, 0.0f, d.limiter.ceilingDb);
    s.limiter.releaseMs = clampOr(s.limiter.releaseMs, 1.0f, 2000.0f, d.limiter.releaseMs);
    return s;
}

class Chain {
public:
    explicit Chain(double sampleRate = 48000.0) : pendingSr_(validRate(sampleRate)) {
        dirty_.store(true, std::memory_order_release); // defaults are applied by the first process()
    }

    // UI thread. Takes effect at the next audio block.
    void setSampleRate(double sr) {
        {
            std::lock_guard<std::mutex> lk(m_);
            pendingSr_ = validRate(sr);
            dirty_.store(true, std::memory_order_release);
        }
        recompensate();
    }

    // UI thread.
    void update(const Settings& s) {
        {
            std::lock_guard<std::mutex> lk(m_);
            const GraphicGains keep = pending_.graphicApplied; // until recompensate() below finishes
            pending_ = sanitised(s);
            pending_.graphicApplied = keep;
            dirty_.store(true, std::memory_order_release);
        }
        recompensate();
    }

    // Latest settings accepted from the UI (thread-safe copy).
    Settings pendingSettings() const {
        std::lock_guard<std::mutex> lk(m_);
        return pending_;
    }

    // Audio thread. Interleaved float buffer holding `channels` channels. The first kMaxChannels
    // channels are processed; any further channels are passed through untouched.
    void process(float* buf, std::size_t frames, int channels) {
        if (!buf || channels < 1 || frames == 0) return;
        const ScopedDenormalGuard denormals;

        if (!primed_) {
            // First block only: take the lock (held for microseconds by the UI) so defaults or the
            // initial settings are always in place before any audio is processed.
            std::lock_guard<std::mutex> lk(m_);
            dirty_.store(false, std::memory_order_release);
            apply(pending_, pendingSr_);
        } else if (dirty_.exchange(false, std::memory_order_acq_rel)) {
            if (m_.try_lock()) {
                const Settings s = pending_;
                const double sr = pendingSr_;
                m_.unlock();
                apply(s, sr);
            } else {
                dirty_.store(true, std::memory_order_release); // retry next block
            }
        }

        const std::size_t stride = static_cast<std::size_t>(channels);
        const int nproc = std::min(channels, kMaxChannels);
        const bool wantWet = !cur_.bypass;

        // Fully bypassed: bit-exact passthrough of finite samples (non-finite becomes silence).
        if (!wantWet && wet_ <= 0.0f) {
            for (std::size_t i = 0; i < frames * stride; ++i) buf[i] = sanitise(buf[i]);
            idle_ = true;
            return;
        }
        // Leaving full bypass: filter state is stale, so start from silence and fade in.
        if (wantWet && idle_) {
            resetStates();
            idle_ = false;
        }

        for (std::size_t i = 0; i < frames; ++i) {
            // Gain and bypass ramps: one step per frame, shared by all channels (no clicks).
            inGain_ += (inTarget_ - inGain_) * gainCoeff_;
            outGain_ += (outTarget_ - outGain_) * gainCoeff_;
            if (std::fabs(inTarget_ - inGain_) < 1e-7f) inGain_ = inTarget_;
            if (std::fabs(outTarget_ - outGain_) < 1e-7f) outGain_ = outTarget_;
            if (wantWet) wet_ = std::min(1.0f, wet_ + wetStep_);
            else wet_ = std::max(0.0f, wet_ - wetStep_);

            for (int c = 0; c < nproc; ++c) {
                float& s = buf[i * stride + static_cast<std::size_t>(c)];
                auto& ch = ch_[c];
                const float dry = sanitise(s);
                float x = dry * inGain_;
                if (cur_.hpfEnabled) x = ch.hpf.process(x);
                for (int b = 0; b < kNumBands; ++b)
                    if (active_[b]) x = ch.eq[b].process(x);
                for (int b = 0; b < kGraphicBands; ++b)
                    if (gactive_[b]) x = ch.geq[b].process(x);
                x = ch.gate.process(x);
                x = ch.comp.process(x);
                x = ch.lim.process(x * outGain_);
                s = sanitise(wet_ >= 1.0f ? x : dry + wet_ * (x - dry));
            }
            // Pass-through channels beyond the processed ones still get sanitised.
            for (std::size_t c = static_cast<std::size_t>(nproc); c < stride; ++c)
                buf[i * stride + c] = sanitise(buf[i * stride + c]);
        }
        if (!wantWet && wet_ <= 0.0f) idle_ = true;
    }

    // Settings currently applied by the audio thread. Audio thread (or tests) only.
    const Settings& current() const { return cur_; }

private:
    struct Channel {
        Biquad hpf;
        std::array<Biquad, kNumBands> eq;
        std::array<Biquad, kGraphicBands> geq;
        Gate gate;
        Compressor comp;
        Limiter lim;
    };

    // UI thread. Recomputes the interaction-compensated graphic gains for the current sample rate and
    // targets without holding the lock during the maths; retries if either changed meanwhile.
    void recompensate() {
        for (int attempt = 0; attempt < 4; ++attempt) {
            GraphicGains target; double sr; bool enabled;
            {
                std::lock_guard<std::mutex> lk(m_);
                target = pending_.graphicDb; sr = pendingSr_; enabled = pending_.graphicEnabled;
            }
            const GraphicGains comp = enabled ? compensateGraphic(target, sr) : GraphicGains{};
            std::lock_guard<std::mutex> lk(m_);
            if (pendingSr_ == sr && pending_.graphicDb == target && pending_.graphicEnabled == enabled) {
                pending_.graphicApplied = comp;
                dirty_.store(true, std::memory_order_release);
                return;
            }
        }
    }

    static double validRate(double sr) { return (sr >= 8000.0 && sr <= 768000.0) ? sr : 48000.0; }

    void resetStates() {
        for (auto& ch : ch_) {
            ch.hpf.reset();
            for (auto& b : ch.eq) b.reset();
            for (auto& b : ch.geq) b.reset();
            ch.gate.reset();
            ch.comp.reset();
            ch.lim.reset();
        }
    }

    void apply(const Settings& s, double sr) {
        sr_ = sr;
        cur_ = s;
        const float srf = static_cast<float>(sr_);
        inTarget_ = dbToLin(s.inputGainDb);
        outTarget_ = dbToLin(s.outputGainDb);
        gainCoeff_ = 1.0f - std::exp(-1.0f / (0.005f * srf));    // ~5 ms time constant
        wetStep_ = 1.0f / (0.010f * srf);                         // 10 ms bypass crossfade
        if (!primed_) {                                           // first block: no ramp from defaults
            inGain_ = inTarget_;
            outGain_ = outTarget_;
            wet_ = s.bypass ? 0.0f : 1.0f;
            idle_ = s.bypass;
            primed_ = true;
        }
        const auto hp = BiquadCoeffs::make(FilterType::HighPass, sr_, s.hpfFreq, 0.7071, 0.0);
        for (int b = 0; b < kNumBands; ++b) {
            const auto& bp = s.bands[b];
            const bool gainType = bp.type == FilterType::Peaking || bp.type == FilterType::LowShelf ||
                                  bp.type == FilterType::HighShelf;
            const bool nowActive = bp.enabled && (!gainType || std::fabs(bp.gainDb) > 0.01f);
            const auto coeffs = BiquadCoeffs::make(bp.type, sr_, bp.freq, bp.q, bp.gainDb);
            for (int c = 0; c < kMaxChannels; ++c) {
                if (nowActive && !active_[b]) ch_[c].eq[b].reset(); // stale state from before
                ch_[c].eq[b].setCoeffs(coeffs);
            }
            active_[b] = nowActive;
        }
        for (int b = 0; b < kGraphicBands; ++b) {
            const float g = s.graphicApplied[b];
            const bool nowActive = s.graphicEnabled && graphicBandUsable(b, sr_) && std::fabs(g) > 0.01f;
            const auto coeffs = BiquadCoeffs::make(FilterType::Peaking, sr_, kGraphicFreqs[b], kGraphicQ, g);
            for (int c = 0; c < kMaxChannels; ++c) {
                if (nowActive && !gactive_[b]) ch_[c].geq[b].reset();
                ch_[c].geq[b].setCoeffs(coeffs);
            }
            gactive_[b] = nowActive;
        }
        for (int c = 0; c < kMaxChannels; ++c) {
            ch_[c].hpf.setCoeffs(hp);
            ch_[c].gate.configure(s.gate, srf);
            ch_[c].comp.configure(s.comp, srf);
            ch_[c].lim.configure(s.limiter, srf);
        }
    }

    // Written by the UI thread under m_.
    mutable std::mutex m_;
    Settings pending_{};
    double pendingSr_;
    std::atomic<bool> dirty_{false};

    // Owned by the audio thread.
    double sr_ = 48000.0;
    Settings cur_{};
    bool primed_ = false;
    bool idle_ = false;
    std::array<Channel, kMaxChannels> ch_{};
    std::array<bool, kNumBands> active_{};
    std::array<bool, kGraphicBands> gactive_{};
    float inGain_ = 1.0f, outGain_ = 1.0f, inTarget_ = 1.0f, outTarget_ = 1.0f;
    float gainCoeff_ = 0.004f, wet_ = 1.0f, wetStep_ = 0.002f;
};

} // namespace aas
