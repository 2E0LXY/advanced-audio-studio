#pragma once
// Processing chain: input gain -> HPF -> EQ bands -> 31-band graphic EQ -> gate -> compressor ->
// limiter -> output gain. Processes the first kMaxChannels (2) channels; any further channels are
// passed through (sanitised) untouched.
//
// Threading: the control side (update, setSampleRate) builds a complete immutable Plan - sanitised
// settings, sample rate, graphic-EQ compensation, every filter coefficient and every dynamics
// coefficient - and hands it to the audio thread through a lock-free triple buffer. The audio
// thread never takes a lock, never allocates and never evaluates trig/pow for coefficients: at
// block start it adopts the newest Plan and glides the filters to it over ~20 ms.
#include "biquad.hpp"
#include "dynamics.hpp"
#include "graphic_eq.hpp"
#include "rt.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <cstdint>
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

// Everything the audio thread needs for one configuration. Built on the control thread, immutable
// once published. Fixed-size (no heap) so it can live in the triple buffer.
struct Plan {
    Settings s{};
    double sr = 48000.0;
    std::uint64_t generation = 0;
    BiquadCoeffs hpf{};
    std::array<BiquadCoeffs, kNumBands> eq{};
    std::array<BiquadCoeffs, kGraphicBands> geq{};
    float inTarget = 1.0f, outTarget = 1.0f, gainCoeff = 0.004f, wetStep = 0.002f;
    int rampSamples = 240;
    Gate::Cfg gate{};
    Compressor::Cfg comp{};
    Limiter::Cfg lim{};
};

static_assert(std::atomic<int>::is_always_lock_free, "the triple-buffer handoff must not fall back to a lock");

// Threading contract:
//  - Control side (update, setSampleRate, pendingSettings): any thread, any number of callers; calls
//    are serialised by an internal mutex that the audio thread never touches.
//  - Audio side (process, current, currentPlan): exactly ONE thread at a time, and process() is not
//    re-entrant. current()/currentPlan() return references into the slot the audio thread owns:
//    they stay valid only until the next process() call and must not be stored or used elsewhere.
//  - process() performs a fixed, small number of atomic operations and no loops that depend on the
//    control side. It is lock-free in practice; this code does not claim formal wait-freedom.
class Chain {
public:
    explicit Chain(double sampleRate = 48000.0) : sr_(validRate(sampleRate)) {
        pending_ = sanitised(Settings{});
        buildAndPublish(true); // the first Plan is installed directly: no handoff, no waiting
    }

    // Control thread(s). Takes effect at the next audio block, as one coherent generation.
    void setSampleRate(double sr) {
        std::lock_guard<std::mutex> lk(ctl_);
        sr_ = validRate(sr);
        buildAndPublish(false);
    }

    void update(const Settings& s) {
        std::lock_guard<std::mutex> lk(ctl_);
        pending_ = sanitised(s);
        buildAndPublish(false);
    }

    // Latest settings accepted from the control side, including the compensated graphic gains.
    Settings pendingSettings() const {
        std::lock_guard<std::mutex> lk(ctl_);
        return pending_;
    }

    // Number of channels that receive EQ/dynamics; further channels pass through.
    static constexpr int processedChannels() { return kMaxChannels; }

    // Audio thread. Interleaved float buffer holding `channels` channels.
    void process(float* buf, std::size_t frames, int channels) {
        if (!buf || channels < 1 || frames == 0) return;
        const ScopedDenormalGuard denormals;

        // Adopt the newest published Plan, if any (two atomic operations, wait-free).
        if (mid_.load(std::memory_order_acquire) & kDirty) {
            const int old = mid_.exchange(front_, std::memory_order_acq_rel);
            front_ = old & 3;
        }
        const Plan& plan = slots_[front_];
        if (plan.generation != applied_) applyPlan(plan);

        const std::size_t stride = static_cast<std::size_t>(channels);
        const int nproc = std::min(channels, kMaxChannels);
        const bool wantWet = !plan.s.bypass;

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
                if (!ch.hpf.idle()) x = ch.hpf.process(x);
                for (int b = 0; b < kNumBands; ++b)
                    if (!ch.eq[b].idle()) x = ch.eq[b].process(x);
                for (int b = 0; b < kGraphicBands; ++b)
                    if (!ch.geq[b].idle()) x = ch.geq[b].process(x);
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

    // Settings of the Plan the audio thread is using. Audio thread (or tests, between blocks) only.
    const Settings& current() const { return slots_[front_].s; }
    const Plan& currentPlan() const { return slots_[front_]; }

    // Test hook: simulates a stalled control thread. process() must keep working while held.
    std::unique_lock<std::mutex> lockControlForTest() { return std::unique_lock<std::mutex>(ctl_); }

private:
    static constexpr int kDirty = 4;

    struct Channel {
        Biquad hpf;
        std::array<Biquad, kNumBands> eq;
        std::array<Biquad, kGraphicBands> geq;
        Gate gate;
        Compressor comp;
        Limiter lim;
    };

    static double validRate(double sr) { return (sr >= 8000.0 && sr <= 768000.0) ? sr : 48000.0; }

    // Control thread, ctl_ held (or constructor). Builds a complete Plan for pending_/sr_ and
    // publishes it. All trig/pow/exp work happens here.
    void buildAndPublish(bool first) {
        Plan& p = slots_[first ? front_ : back_];
        p.s = pending_;
        p.sr = sr_;
        p.generation = ++generation_;

        // Graphic-EQ compensation depends only on (targets, sample rate): cache it, because a slider
        // drag changes other settings far more often than the bank.
        if (p.s.graphicEnabled) {
            if (!compValid_ || compSr_ != sr_ || compTarget_ != p.s.graphicDb) {
                compCache_ = compensateGraphic(p.s.graphicDb, sr_);
                compSr_ = sr_; compTarget_ = p.s.graphicDb; compValid_ = true;
            }
            p.s.graphicApplied = compCache_;
        } else {
            p.s.graphicApplied = GraphicGains{};
        }
        pending_.graphicApplied = p.s.graphicApplied;

        const float srf = static_cast<float>(sr_);
        p.inTarget = dbToLin(p.s.inputGainDb);
        p.outTarget = dbToLin(p.s.outputGainDb);
        p.gainCoeff = 1.0f - std::exp(-1.0f / (0.005f * srf));   // ~5 ms time constant
        p.wetStep = 1.0f / (0.010f * srf);                        // 10 ms bypass crossfade
        p.rampSamples = std::max(1, static_cast<int>(0.020 * sr_)); // 20 ms coefficient glide

        p.hpf = p.s.hpfEnabled ? BiquadCoeffs::make(FilterType::HighPass, sr_, p.s.hpfFreq, 0.7071, 0.0)
                               : BiquadCoeffs{};
        for (int b = 0; b < kNumBands; ++b) {
            const auto& bp = p.s.bands[b];
            const bool gainType = bp.type == FilterType::Peaking || bp.type == FilterType::LowShelf ||
                                  bp.type == FilterType::HighShelf;
            const bool active = bp.enabled && (!gainType || std::fabs(bp.gainDb) > 0.01f);
            p.eq[b] = active ? BiquadCoeffs::make(bp.type, sr_, bp.freq, bp.q, bp.gainDb) : BiquadCoeffs{};
        }
        for (int b = 0; b < kGraphicBands; ++b) {
            const float g = p.s.graphicApplied[b];
            const bool active = p.s.graphicEnabled && graphicBandUsable(b, sr_) && std::fabs(g) > 0.01f;
            p.geq[b] = active ? BiquadCoeffs::make(FilterType::Peaking, sr_, kGraphicFreqs[b], kGraphicQ, g)
                              : BiquadCoeffs{};
        }
        p.gate = Gate::make(p.s.gate, srf);
        p.comp = Compressor::make(p.s.comp, srf);
        p.lim = Limiter::make(p.s.limiter, srf);

        if (!first) {
            // Triple-buffer publish: the new Plan becomes the middle slot, flagged dirty; the
            // previous middle slot (possibly never consumed) becomes our next back buffer.
            const int old = mid_.exchange(back_ | kDirty, std::memory_order_acq_rel);
            back_ = old & 3;
        }
    }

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

    // Audio thread. Arithmetic only: copies prepared values and starts coefficient glides.
    void applyPlan(const Plan& p) {
        const bool firstPlan = !primed_;
        applied_ = p.generation;
        inTarget_ = p.inTarget;
        outTarget_ = p.outTarget;
        gainCoeff_ = p.gainCoeff;
        wetStep_ = p.wetStep;
        if (firstPlan) {                       // first block: no ramp from defaults
            inGain_ = inTarget_;
            outGain_ = outTarget_;
            wet_ = p.s.bypass ? 0.0f : 1.0f;
            idle_ = p.s.bypass;
            primed_ = true;
        }
        const int n = firstPlan ? 0 : p.rampSamples;
        for (auto& ch : ch_) {
            ch.hpf.rampTo(p.hpf, n);
            for (int b = 0; b < kNumBands; ++b) ch.eq[b].rampTo(p.eq[b], n);
            for (int b = 0; b < kGraphicBands; ++b) ch.geq[b].rampTo(p.geq[b], n);
            ch.gate.setCfg(p.gate);
            ch.comp.setCfg(p.comp);
            ch.lim.setCfg(p.lim);
        }
    }

    // ---- control side (guarded by ctl_) ----
    mutable std::mutex ctl_;
    Settings pending_{};
    double sr_;
    std::uint64_t generation_ = 0;
    GraphicGains compCache_{}, compTarget_{};
    double compSr_ = 0;
    bool compValid_ = false;
    int back_ = 0;

    // ---- triple buffer ----
    std::array<Plan, 3> slots_{};
    std::atomic<int> mid_{1};   // index of the middle slot, plus kDirty when it holds an unread Plan
    int front_ = 2;             // owned by the audio thread

    // ---- audio thread only ----
    std::uint64_t applied_ = 0;
    bool primed_ = false;
    bool idle_ = false;
    std::array<Channel, kMaxChannels> ch_{};
    float inGain_ = 1.0f, outGain_ = 1.0f, inTarget_ = 1.0f, outTarget_ = 1.0f;
    float gainCoeff_ = 0.004f, wet_ = 1.0f, wetStep_ = 0.002f;
};

} // namespace aas
