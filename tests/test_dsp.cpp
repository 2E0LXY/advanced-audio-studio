#include "dsp.h"
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

int main() {
    aas::Equalizer eq;
    assert(eq.configure(48000, 2));
    assert(!eq.configure(0, 2));
    assert(!eq.configure(48000, 9));
    assert(!eq.setBand(31, 1));
    assert(!eq.setBand(3, std::numeric_limits<double>::quiet_NaN()));
    assert(!eq.setPreamp(6));
    assert(eq.configure(48000, 2));
    std::array<float, 8> input{0.2f,-0.3f,0.4f,-0.2f,-0.1f,0.6f,0,0.9f};
    auto output=input;
    eq.processInterleaved(output.data(), 4);
    for(std::size_t i=0;i<input.size();++i) assert(std::abs(input[i]-output[i])<1e-6);
    assert(eq.setBand(17,6));
    assert(eq.setPreamp(-9));
    std::vector<float> pcm(48000*2);
    for(std::size_t i=0;i<48000;++i) {
        pcm[i*2]=static_cast<float>(0.4*std::sin(2*3.141592653589793*1000*i/48000));
        pcm[i*2+1]=0;
    }
    eq.processInterleaved(pcm.data(),48000);
    double energy=0;
    for(std::size_t i=4800;i<48000;++i) { energy+=pcm[i*2]*pcm[i*2]; assert(pcm[i*2+1]==0); }
    assert(energy>1);
    for(float sample:pcm) assert(std::isfinite(sample) && std::abs(sample)<=1);
    auto bypass=input;
    eq.setEnabled(false);
    eq.processInterleaved(bypass.data(),4);
    assert(bypass==input);
    aas::Equalizer lowRate;
    assert(lowRate.configure(8000,1));
    assert(lowRate.setBand(30,8));
    float sample=0.125f; lowRate.processInterleaved(&sample,1); assert(std::isfinite(sample));
    std::cout << "DSP unit tests passed\n";
}