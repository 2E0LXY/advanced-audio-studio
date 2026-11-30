#pragma once
// JSON (de)serialisation of Settings. Qt Core only.
#include "../core/chain.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace aas {

inline QJsonObject toJson(const Settings& s) {
    QJsonObject o;
    o["version"] = 1;
    o["inputGainDb"] = s.inputGainDb;
    o["outputGainDb"] = s.outputGainDb;
    o["bypass"] = s.bypass;
    o["hpfEnabled"] = s.hpfEnabled;
    o["hpfFreq"] = s.hpfFreq;
    QJsonArray bands;
    for (const auto& b : s.bands) {
        QJsonObject bo;
        bo["type"] = static_cast<int>(b.type);
        bo["freq"] = b.freq;
        bo["q"] = b.q;
        bo["gainDb"] = b.gainDb;
        bo["enabled"] = b.enabled;
        bands.append(bo);
    }
    o["bands"] = bands;
    o["graphicEnabled"] = s.graphicEnabled;
    QJsonArray graphic;
    for (float v : s.graphicDb) graphic.append(v);
    o["graphic31"] = graphic; // slider targets in dB; compensated filter gains are derived, not stored
    QJsonObject g;
    g["enabled"] = s.gate.enabled;
    g["thresholdDb"] = s.gate.thresholdDb;
    g["attackMs"] = s.gate.attackMs;
    g["releaseMs"] = s.gate.releaseMs;
    g["rangeDb"] = s.gate.rangeDb;
    o["gate"] = g;
    QJsonObject c;
    c["enabled"] = s.comp.enabled;
    c["thresholdDb"] = s.comp.thresholdDb;
    c["ratio"] = s.comp.ratio;
    c["attackMs"] = s.comp.attackMs;
    c["releaseMs"] = s.comp.releaseMs;
    c["makeupDb"] = s.comp.makeupDb;
    o["comp"] = c;
    QJsonObject l;
    l["enabled"] = s.limiter.enabled;
    l["ceilingDb"] = s.limiter.ceilingDb;
    l["releaseMs"] = s.limiter.releaseMs;
    o["limiter"] = l;
    return o;
}

inline Settings fromJson(const QJsonObject& o) {
    Settings s;
    auto f = [](const QJsonObject& j, const char* k, float d) {
        return j.contains(k) ? static_cast<float>(j[k].toDouble(d)) : d;
    };
    auto b = [](const QJsonObject& j, const char* k, bool d) {
        return j.contains(k) ? j[k].toBool(d) : d;
    };
    s.inputGainDb = f(o, "inputGainDb", s.inputGainDb);
    s.outputGainDb = f(o, "outputGainDb", s.outputGainDb);
    s.bypass = b(o, "bypass", s.bypass);
    s.hpfEnabled = b(o, "hpfEnabled", s.hpfEnabled);
    s.hpfFreq = f(o, "hpfFreq", s.hpfFreq);
    const QJsonArray bands = o["bands"].toArray();
    for (int i = 0; i < kNumBands && i < bands.size(); ++i) {
        const QJsonObject bo = bands[i].toObject();
        auto& bp = s.bands[i];
        const int t = bo["type"].toInt(static_cast<int>(bp.type));
        if (t >= 0 && t <= static_cast<int>(FilterType::Notch)) bp.type = static_cast<FilterType>(t);
        bp.freq = f(bo, "freq", bp.freq);
        bp.q = f(bo, "q", bp.q);
        bp.gainDb = f(bo, "gainDb", bp.gainDb);
        bp.enabled = b(bo, "enabled", bp.enabled);
    }
    s.graphicEnabled = b(o, "graphicEnabled", s.graphicEnabled);
    const QJsonArray graphic = o["graphic31"].toArray();
    for (int i = 0; i < kGraphicBands && i < graphic.size(); ++i) s.graphicDb[i] = static_cast<float>(graphic[i].toDouble(0.0));
    const QJsonObject g = o["gate"].toObject();
    s.gate.enabled = b(g, "enabled", s.gate.enabled);
    s.gate.thresholdDb = f(g, "thresholdDb", s.gate.thresholdDb);
    s.gate.attackMs = f(g, "attackMs", s.gate.attackMs);
    s.gate.releaseMs = f(g, "releaseMs", s.gate.releaseMs);
    s.gate.rangeDb = f(g, "rangeDb", s.gate.rangeDb);
    const QJsonObject c = o["comp"].toObject();
    s.comp.enabled = b(c, "enabled", s.comp.enabled);
    s.comp.thresholdDb = f(c, "thresholdDb", s.comp.thresholdDb);
    s.comp.ratio = f(c, "ratio", s.comp.ratio);
    s.comp.attackMs = f(c, "attackMs", s.comp.attackMs);
    s.comp.releaseMs = f(c, "releaseMs", s.comp.releaseMs);
    s.comp.makeupDb = f(c, "makeupDb", s.comp.makeupDb);
    const QJsonObject l = o["limiter"].toObject();
    s.limiter.enabled = b(l, "enabled", s.limiter.enabled);
    s.limiter.ceilingDb = f(l, "ceilingDb", s.limiter.ceilingDb);
    s.limiter.releaseMs = f(l, "releaseMs", s.limiter.releaseMs);
    return s;
}

} // namespace aas
