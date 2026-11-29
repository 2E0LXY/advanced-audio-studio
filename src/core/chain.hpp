#pragma once
// Processing chain: input gain -> HPF -> EQ bands -> gate -> compressor -> limiter -> output gain.
// Parameter updates are published via a seqlock-free double buffer: the UI thread writes a
// full Settings snapshot and bumps an atomic version; the audio thread applies it at block start.
#include "biquad.hpp"
#include "dynamics.hpp"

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

class Chain {
public:
    explicit Chain(double sampleRate = 48000.0) : sr_(sampleRate) { apply(Settings{}); }

    void setSampleRate(double sr) {
        sr_ = sr;
        apply(pending_);
    }

    // UI thread.
    void update(const Settings& s) {
        std::lock_guard<std::mutex> lk(m_);
        pending_ = s;
        dirty_.store(true, std::memory_order_release);
    }

    // Audio thread. Interleaved float buffer, `frames` frames, `channels` <= kMaxChannels.
    void process(float* buf, std::size_t frames, int channels) {
        if (dirty_.exchange(false, std::memory_order_acq_rel)) {
            if (m_.try_lock()) {
                Settings s = pending_;
                m_.unlock();
                apply(s);
            } else {
                dirty_.store(true, std::memory_order_release); // retry next block
            }
        }
        if (channels < 1) return;
        if (channels > kMaxChannels) channels = kMaxChannels;
        if (cur_.bypass) return;

        for (std::size_t i = 0; i < frames; ++i) {
            for (int c = 0; c < channels; ++c) {
                float& s = buf[i * static_cast<std::size_t>(channels) + c];
                auto& ch = ch_[c];
                float x = s * inGain_;
                if (cur_.hpfEnabled) x = ch.hpf.process(x);
                for (int b = 0; b < kNumBands; ++b)
                    if (active_[b]) x = ch.eq[b].process(x);
                x = ch.gate.process(x);
                x = ch.comp.process(x);
                x = ch.lim.process(x * outGain_);
                s = x;
            }
        }
    }

    const Settings& current() const { return cur_; }

private:
    struct Channel {
        Biquad hpf;
        std::array<Biquad, kNumBands> eq;
        Gate gate;
        Compressor comp;
        Limiter lim;
    };

    void apply(const Settings& s) {
        cur_ = s;
        const float sr = static_cast<float>(sr_);
        inGain_ = dbToLin(s.inputGainDb);
        outGain_ = dbToLin(s.outputGainDb);
        const auto hp = BiquadCoeffs::make(FilterType::HighPass, sr_, s.hpfFreq, 0.7071, 0.0);
        for (int c = 0; c < kMaxChannels; ++c) {
            ch_[c].hpf.setCoeffs(hp);
            for (int b = 0; b < kNumBands; ++b) {
                const auto& bp = s.bands[b];
                active_[b] = bp.enabled && (bp.type != FilterType::Peaking &&
                                            bp.type != FilterType::LowShelf &&
                                            bp.type != FilterType::HighShelf
                                                ? true
                                                : std::fabs(bp.gainDb) > 0.01f);
                ch_[c].eq[b].setCoeffs(BiquadCoeffs::make(bp.type, sr_, bp.freq, bp.q, bp.gainDb));
            }
            ch_[c].gate.configure(s.gate, sr);
            ch_[c].comp.configure(s.comp, sr);
            ch_[c].lim.configure(s.limiter, sr);
        }
    }

    double sr_;
    Settings cur_{};
    Settings pending_{};
    std::mutex m_;
    std::atomic<bool> dirty_{false};
    std::array<Channel, kMaxChannels> ch_{};
    std::array<bool, kNumBands> active_{};
    float inGain_ = 1.0f, outGain_ = 1.0f;
};

} // namespace aas
