#pragma once
// Noise gate, compressor and limiter. Mono per instance; real-time safe.
#include <algorithm>
#include <cmath>

namespace aas {

inline float dbToLin(float db) { return std::pow(10.0f, db / 20.0f); }
inline float linToDb(float x) { return 20.0f * std::log10(x > 1e-9f ? x : 1e-9f); }

inline float timeToCoeff(float ms, float sr) {
    if (ms <= 0.0f) return 0.0f;
    return std::exp(-1.0f / (0.001f * ms * sr));
}

// Envelope follower with separate attack/release.
// Every processor separates its Cfg (parameters plus derived coefficients, built on the control
// thread by make()) from its running state, so the audio thread only ever copies a ready Cfg.
class Envelope {
public:
    struct Cfg { float a = 0, r = 0; };
    static Cfg make(float attackMs, float releaseMs, float sr) { return {timeToCoeff(attackMs, sr), timeToCoeff(releaseMs, sr)}; }
    void setCfg(const Cfg& c) { a_ = c.a; r_ = c.r; }
    void configure(float attackMs, float releaseMs, float sr) { setCfg(make(attackMs, releaseMs, sr)); }
    float process(float x) {
        const float in = std::fabs(x);
        const float c = in > env_ ? a_ : r_;
        env_ = in + c * (env_ - in);
        return env_;
    }
    void reset() { env_ = 0; }

private:
    float a_ = 0, r_ = 0, env_ = 0;
};

struct GateParams {
    bool enabled = false;
    float thresholdDb = -50.0f;
    float attackMs = 2.0f;
    float releaseMs = 120.0f;
    float rangeDb = -80.0f; // attenuation when closed
};

class Gate {
public:
    struct Cfg {
        GateParams p; Envelope::Cfg det; float smoothA = 0, smoothR = 0, rangeLin = 1.0f;
    };
    static Cfg make(const GateParams& p, float sr) {
        return {p, Envelope::make(1.0f, 40.0f, sr), timeToCoeff(p.attackMs, sr), timeToCoeff(p.releaseMs, sr), dbToLin(p.rangeDb)};
    }
    void setCfg(const Cfg& c) { p_ = c.p; det_.setCfg(c.det); smooth_a_ = c.smoothA; smooth_r_ = c.smoothR; range_ = c.rangeLin; }
    void configure(const GateParams& p, float sr) { setCfg(make(p, sr)); }
    float process(float x) {
        if (!p_.enabled) return x;
        const float lvl = linToDb(det_.process(x));
        const float target = lvl >= p_.thresholdDb ? 1.0f : range_;
        const float c = target > gain_ ? smooth_a_ : smooth_r_;
        gain_ = target + c * (gain_ - target);
        return x * gain_;
    }
    void reset() { det_.reset(); gain_ = 1.0f; }

private:
    GateParams p_;
    Envelope det_;
    float smooth_a_ = 0, smooth_r_ = 0, range_ = 1.0f, gain_ = 1.0f;
};

struct CompressorParams {
    bool enabled = false;
    float thresholdDb = -18.0f;
    float ratio = 3.0f;
    float attackMs = 10.0f;
    float releaseMs = 120.0f;
    float makeupDb = 0.0f;
};

class Compressor {
public:
    struct Cfg { CompressorParams p; Envelope::Cfg env; float makeup = 1.0f; };
    static Cfg make(const CompressorParams& p, float sr) { return {p, Envelope::make(p.attackMs, p.releaseMs, sr), dbToLin(p.makeupDb)}; }
    void setCfg(const Cfg& c) { p_ = c.p; env_.setCfg(c.env); makeup_ = c.makeup; }
    void configure(const CompressorParams& p, float sr) { setCfg(make(p, sr)); }
    float process(float x) {
        if (!p_.enabled) return x;
        const float lvl = linToDb(env_.process(x));
        float gr = 0.0f;
        if (lvl > p_.thresholdDb) {
            const float ratio = std::max(p_.ratio, 1.0f);
            gr = (p_.thresholdDb - lvl) * (1.0f - 1.0f / ratio); // negative dB
        }
        return x * dbToLin(gr) * makeup_;
    }
    void reset() { env_.reset(); }

private:
    CompressorParams p_;
    Envelope env_;
    float makeup_ = 1.0f;
};

struct LimiterParams {
    bool enabled = true;
    float ceilingDb = -1.0f;
    float releaseMs = 80.0f;
};

// Instant-attack gain-reduction limiter with a hard clamp as a safety net.
class Limiter {
public:
    struct Cfg { LimiterParams p; float ceil = 0.89f, rel = 0; };
    static Cfg make(const LimiterParams& p, float sr) { return {p, dbToLin(p.ceilingDb), timeToCoeff(p.releaseMs, sr)}; }
    void setCfg(const Cfg& c) { p_ = c.p; ceil_ = c.ceil; rel_ = c.rel; }
    void configure(const LimiterParams& p, float sr) { setCfg(make(p, sr)); }
    float process(float x) {
        if (!p_.enabled) return x;
        const float peak = std::fabs(x);
        const float need = peak > ceil_ ? ceil_ / peak : 1.0f;
        gain_ = need < gain_ ? need : need + rel_ * (gain_ - need);
        return std::clamp(x * gain_, -ceil_, ceil_);
    }
    void reset() { gain_ = 1.0f; }

private:
    LimiterParams p_;
    float ceil_ = 0.89f, rel_ = 0, gain_ = 1.0f;
};

} // namespace aas
