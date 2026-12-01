#include "core/chain.hpp"
#include <cmath>
#include <iostream>
#include <numbers>
#include <vector>

int main() {
    int failures = 0;
    for (double sr : {8000., 44100., 48000., 96000., 192000.}) {
        for (double f : {63., 1000., 3150.}) {
            aas::Chain chain(sr);
            aas::Settings s;
            s.graphicEnabled = true;
            s.graphicDb.fill(0);
            s.graphicDb[17] = 6;
            s.bands[5].gainDb = -3;
            s.gate.enabled = false;
            s.comp.enabled = false;
            s.limiter.enabled = false;
            chain.update(s);
            constexpr int block = 128;
            std::vector<float> samples(block * 4);
            double inEnergy = 0, outEnergy = 0;
            const int blocks = static_cast<int>(sr * 2 / block);
            for (int b = 0; b < blocks; ++b) {
                for (int i = 0; i < block; ++i) {
                    float x = static_cast<float>(0.01 * std::sin(2 * std::numbers::pi * f * (b * block + i) / sr));
                    samples[4*i] = x;
                    samples[4*i+1] = 0;
                    samples[4*i+2] = 0.125f;
                    samples[4*i+3] = -0.25f;
                    if (b >= blocks / 2) inEnergy += double(x)*x;
                }
                chain.process(samples.data(), block, 4);
                for (int i = 0; i < block; ++i) {
                    if (!std::isfinite(samples[4*i]) || samples[4*i+1] != 0 ||
                        samples[4*i+2] != 0.125f || samples[4*i+3] != -0.25f) {
                        std::cerr << "Channel isolation/finite failure at " << sr << " Hz\n";
                        return 1;
                    }
                    if (b >= blocks / 2) outEnergy += double(samples[4*i])*samples[4*i];
                }
            }
            const auto& p = chain.currentPlan();
            double expected = p.hpf.magnitudeDb(f,sr);
            for (const auto& c : p.eq) expected += c.magnitudeDb(f,sr);
            for (const auto& c : p.geq) expected += c.magnitudeDb(f,sr);
            const double measured = 10 * std::log10(outEnergy / inEnergy);
            if (!std::isfinite(measured) || std::abs(measured-expected) > 0.15) {
                std::cerr << "Response mismatch: rate=" << sr << " f=" << f
                          << " expected=" << expected << " measured=" << measured << '\n';
                ++failures;
            }
        }
    }
    return failures ? 1 : 0;
}
