#include "spectrumwidget.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

SpectrumWidget::SpectrumWidget(QWidget* parent) : QWidget(parent) {
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, QColor(18, 20, 24));
    setPalette(p);
}

void SpectrumWidget::setSettings(const aas::Settings& s) {
    settings_ = s;
    curve_.clear(); // rebuilt on next paint
    update();
}

void SpectrumWidget::push(const float* x, std::size_t n) { analyser_.push(x, n); }

void SpectrumWidget::refresh() {
    analyser_.compute(0.6f);
    update();
}

void SpectrumWidget::rebuildCurve() {
    const int w = std::max(width(), 1);
    curve_.resize(static_cast<std::size_t>(w));
    const double lmin = std::log10(kMinF), lmax = std::log10(kMaxF);
    for (int x = 0; x < w; ++x) {
        const double f = std::pow(10.0, lmin + (lmax - lmin) * x / std::max(w - 1, 1));
        curve_[static_cast<std::size_t>(x)] = static_cast<float>(aas::eqResponseDb(settings_, f, 48000.0));
    }
}

void SpectrumWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int w = width(), h = height();
    if (w < 10 || h < 10) return;
    if (curve_.size() != static_cast<std::size_t>(w)) rebuildCurve();

    const double lmin = std::log10(kMinF), lmax = std::log10(kMaxF);
    auto xOf = [&](double f) { return (std::log10(f) - lmin) / (lmax - lmin) * (w - 1); };
    auto ySpec = [&](float db) {
        return h - 1 - (std::clamp(db, kMinDb, kMaxDb) - kMinDb) / (kMaxDb - kMinDb) * (h - 1);
    };
    auto yEq = [&](double db) {
        return h / 2.0 - std::clamp(db, -kEqRange, kEqRange) / kEqRange * (h / 2.0 - 2);
    };

    // Grid.
    p.setPen(QPen(QColor(60, 64, 72), 1));
    for (double f : {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0})
        p.drawLine(QPointF(xOf(f), 0), QPointF(xOf(f), h));
    p.setPen(QPen(QColor(90, 96, 108), 1, Qt::DashLine));
    p.drawLine(0, h / 2, w, h / 2); // 0 dB EQ reference
    p.setPen(QColor(140, 146, 158));
    for (double f : {100.0, 1000.0, 10000.0})
        p.drawText(QPointF(xOf(f) + 3, h - 4), f >= 1000 ? QString::number(f / 1000, 'g', 3) + "k" : QString::number(f, 'g', 3));

    // Spectrum (per-column, nearest bin; max across bins that map to the column for LF/HF accuracy).
    QPainterPath fill;
    fill.moveTo(0, h);
    for (int x = 0; x < w; ++x) {
        const double f0 = std::pow(10.0, lmin + (lmax - lmin) * (x - 0.5) / std::max(w - 1, 1));
        const double f1 = std::pow(10.0, lmin + (lmax - lmin) * (x + 0.5) / std::max(w - 1, 1));
        const auto k0 = static_cast<std::size_t>(std::max(0.0, std::floor(f0 / analyser_.binFreq(1))));
        const auto k1 = std::min(static_cast<std::size_t>(std::ceil(f1 / analyser_.binFreq(1))), analyser_.bins() - 1);
        float db = -120.0f;
        for (std::size_t k = std::min(k0, k1); k <= k1; ++k) db = std::max(db, analyser_.db()[k]);
        fill.lineTo(x, ySpec(db));
    }
    fill.lineTo(w, h);
    fill.closeSubpath();
    p.setPen(QPen(QColor(80, 200, 140), 1));
    p.setBrush(QColor(80, 200, 140, 60));
    p.drawPath(fill);

    // EQ curve.
    QPainterPath eq;
    for (int x = 0; x < w; ++x) {
        const QPointF pt(x, yEq(curve_[static_cast<std::size_t>(x)]));
        x == 0 ? eq.moveTo(pt) : eq.lineTo(pt);
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(255, 190, 60), 2));
    p.drawPath(eq);

    // Band markers.
    for (const auto& b : settings_.bands) {
        if (!b.enabled) continue;
        p.setPen(QPen(QColor(255, 190, 60), 1));
        p.setBrush(QColor(18, 20, 24));
        p.drawEllipse(QPointF(xOf(b.freq), yEq(b.gainDb)), 3.5, 3.5);
    }
}
