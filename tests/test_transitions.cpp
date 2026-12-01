// Click behaviour of abrupt settings changes. Uses only Chain's public update()/process() API so it
// can also be run against the previous Chain implementation for before/after evidence.
#include "../src/core/chain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <vector>

using namespace aas;

static int failures = 0;
#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++failures; } \
        else std::printf("ok:   %s\n", msg);                                       \
    } while (0)

static constexpr double kSr = 48000.0;

static Settings quiet() {
    Settings s;
    for (auto& b : s.bands) b.gainDb = 0;
    s.comp.enabled = false; s.gate.enabled = false;
    s.limiter.enabled = false;
    return s;
}

static double maxStep(const std::vector<float>& v, std::size_t from, std::size_t to) {
    double m = 0;
    for (std::size_t i = std::max<std::size_t>(from, 1); i < to; ++i) m = std::max(m, static_cast<double>(std::fabs(v[i] - v[i - 1])));
    return m;
}

static std::vector<float> run(const Settings& before, const Settings& after, double f, float amp, std::size_t pre, std::size_t post) {
    Chain c(kSr);
    c.update(before);
    std::vector<float> v(pre + post);
    for (std::size_t i = 0; i < v.size(); ++i)
        v[i] = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * f * static_cast<double>(i) / kSr));
    c.process(v.data(), pre, 1);
    c.update(after);
    c.process(v.data() + pre, post, 1);
    return v;
}

// Largest sample-to-sample step after the change, relative to the largest step either steady state
// reaches. A hard coefficient swap shows up as a spike well above that.
static double clickRatio(const Settings& before, const Settings& after, double f, float amp) {
    const std::size_t pre = 24000, post = 24000;
    const auto changed = run(before, after, f, amp, pre, post);
    const auto steadyBefore = run(before, before, f, amp, pre, post);
    const auto steadyAfter = run(after, after, f, amp, pre, post);
    const double ref = std::max(maxStep(steadyBefore, pre / 2, pre + post), maxStep(steadyAfter, pre / 2, pre + post));
    return maxStep(changed, pre, pre + post) / ref;
}

int main() {
    struct Case { const char* name; Settings a, b; double f; };
    std::vector<Case> cases;
    {
        Settings a = quiet(), b = quiet(); b.bands[5].gainDb = 12.0f;
        cases.push_back({"1 kHz band 0 -> +12 dB", a, b, 1000.0});
        Settings c = quiet(), d = quiet(); c.bands[5].gainDb = 12.0f; d.bands[5].gainDb = -12.0f;
        cases.push_back({"1 kHz band +12 -> -12 dB", c, d, 1000.0});
        Settings e = quiet(), g = quiet(); g.bands[5].freq = 1000.0f; g.bands[5].gainDb = 9.0f; g.bands[5].q = 8.0f;
        cases.push_back({"narrow +9 dB bell at tone", e, g, 1000.0});
        Settings h = quiet(), i = quiet(); i.graphicEnabled = true; i.graphicDb.fill(9.0f);
        cases.push_back({"graphic bank off -> all +9 dB", h, i, 1000.0});
        Settings j = quiet(), k = quiet(); j.graphicEnabled = true; j.graphicDb.fill(9.0f); k.graphicEnabled = true; k.graphicDb.fill(-9.0f);
        cases.push_back({"graphic bank +9 -> -9 dB", j, k, 1000.0});
        Settings l = quiet(), m = quiet(); m.hpfEnabled = true; m.hpfFreq = 400.0f;
        cases.push_back({"HPF 400 Hz on, 200 Hz tone", l, m, 200.0});
        for (double f : {60.0, 250.0, 4000.0}) {
            Settings p = quiet(), q = quiet();
            p.graphicEnabled = q.graphicEnabled = true;
            for (int i = 0; i < kGraphicBands; ++i) { p.graphicDb[i] = (i % 2) ? 12.0f : -12.0f; q.graphicDb[i] = (i % 2) ? -12.0f : 12.0f; }
            static char names[3][64]; static int ni = 0;
            std::snprintf(names[ni], 64, "graphic alternating +/-12 flipped, %.0f Hz tone", f);
            cases.push_back({names[ni++], p, q, f});
        }
        {
            Settings p = quiet(), q = quiet(); p.bands[5].gainDb = 12.0f; p.bands[5].q = 10.0f; q.bands[5].gainDb = -12.0f; q.bands[5].q = 10.0f;
            cases.push_back({"Q10 bell +12 -> -12 at tone", p, q, 1000.0});
            Settings r = quiet(), t = quiet(); r.bands[0].gainDb = 12.0f; t.bands[0].gainDb = -12.0f;
            cases.push_back({"low shelf +12 -> -12, 40 Hz tone", r, t, 40.0});
        }
        Settings n = quiet(), o = quiet(); n.bands[2].gainDb = 10.0f; n.bands[2].freq = 125.0f; o = n; o.bands[2].freq = 135.0f;
        cases.push_back({"125 -> 135 Hz bell moved, 130 Hz tone", n, o, 130.0});
    }
    for (const auto& c : cases) {
        const double r = clickRatio(c.a, c.b, c.f, 0.1f);
        char m[160];
        std::snprintf(m, sizeof m, "%s: step ratio %.2f (limit 1.30)", c.name, r);
        CHECK(r < 1.30, m);
    }
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
