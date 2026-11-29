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
class Envelope {
public:
    void configure(float attackMs, float releaseMs, float sr) {
        a_ = timeToCoeff(attackMs, sr);
        r_ = timeToCoeff(releaseMs, sr);
    }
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
    void configure(const GateParams& p, float sr) {
        p_ = p;
        det_.configure(1.0f, 40.0f, sr);
        smooth_a_ = timeToCoeff(p.attackMs, sr);
        smooth_r_ = timeToCoeff(p.releaseMs, sr);
    }
    float process(float x) {
        if (!p_.enabled) return x;
        const float lvl = linToDb(det_.process(x));
        const float target = lvl >= p_.thresholdDb ? 1.0f : dbToLin(p_.rangeDb);
        const float c = target > gain_ ? smooth_a_ : smooth_r_;
        gain_ = target + c * (gain_ - target);
        return x * gain_;
    }
    void reset() { det_.reset(); gain_ = 1.0f; }

private:
    GateParams p_;
    Envelope det_;
    float smooth_a_ = 0, smooth_r_ = 0, gain_ = 1.0f;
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
    void configure(const CompressorParams& p, float sr) {
        p_ = p;
        env_.configure(p.attackMs, p.releaseMs, sr);
        makeup_ = dbToLin(p.makeupDb);
    }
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
    void configure(const LimiterParams& p, float sr) {
        p_ = p;
        ceil_ = dbToLin(p.ceilingDb);
        rel_ = timeToCoeff(p.releaseMs, sr);
    }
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
