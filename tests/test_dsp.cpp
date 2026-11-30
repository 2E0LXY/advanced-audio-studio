#include "audio_format.h"
#include "dsp.h"
#include <array>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { std::cerr << "CHECK failed: " << #expr << " at line " << __LINE__ << "\\n"; return EXIT_FAILURE; } } while(0)

int main() {
    CHECK(aas::pcm16ToFloat(-32768) == -1.0f);
    CHECK(aas::floatToPcm16(1.0f) == 32767);
    CHECK(aas::floatToPcm16(-2.0f) == -32768);
    CHECK(aas::floatToPcm16(std::numeric_limits<float>::quiet_NaN()) == 0);
    CHECK(aas::sanitiseFloat(std::numeric_limits<float>::infinity()) == 0);
    for (int i = -32768; i <= 32767; ++i)
        CHECK(aas::floatToPcm16(aas::pcm16ToFloat(static_cast<std::int16_t>(i))) == i);
    aas::Equalizer eq;
    CHECK(eq.configure(48000, 2));
    CHECK(!eq.configure(0, 2));
    CHECK(!eq.configure(48000, 9));
    CHECK(!eq.setBand(31, 1));
    CHECK(!eq.setBand(3, std::numeric_limits<double>::quiet_NaN()));
    CHECK(!eq.setPreamp(6));
    CHECK(eq.configure(48000, 2));
    std::array<float, 8> input{0.2f,-0.3f,0.4f,-0.2f,-0.1f,0.6f,0,0.9f};
    auto output=input;
    eq.processInterleaved(output.data(), 4);
    for(std::size_t i=0;i<input.size();++i) CHECK(std::abs(input[i]-output[i])<1e-6);
    CHECK(eq.setBand(17,6));
    CHECK(eq.setPreamp(-9));
    std::vector<float> pcm(48000*2);
    for(std::size_t i=0;i<48000;++i) {
        pcm[i*2]=static_cast<float>(0.4*std::sin(2*3.141592653589793*1000*i/48000));
        pcm[i*2+1]=0;
    }
    eq.processInterleaved(pcm.data(),48000);
    double energy=0;
    for(std::size_t i=4800;i<48000;++i) { energy+=pcm[i*2]*pcm[i*2]; CHECK(pcm[i*2+1]==0); }
    CHECK(energy>1);
    for(float sample:pcm) CHECK(std::isfinite(sample) && std::abs(sample)<=1);
    auto bypass=input;
    eq.setEnabled(false);
    eq.processInterleaved(bypass.data(),4);
    CHECK(bypass==input);
    aas::Equalizer lowRate;
    CHECK(lowRate.configure(8000,1));
    CHECK(lowRate.setBand(30,8));
    float sample=0.125f; lowRate.processInterleaved(&sample,1); CHECK(std::isfinite(sample));
    std::cout << "DSP unit tests passed\n";
}