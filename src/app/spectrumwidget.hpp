#pragma once
#include "../core/spectrum.hpp"

#include <QWidget>
#include <vector>

// Log-frequency spectrum (filled) with the EQ response curve overlaid.
class SpectrumWidget : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumWidget(QWidget* parent = nullptr);

    void setSettings(const aas::Settings& s);
    // Feed processed mono samples; call regularly from the UI thread.
    void push(const float* x, std::size_t n);
    void refresh();

    QSize minimumSizeHint() const override { return {400, 180}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    static constexpr double kMinF = 20.0, kMaxF = 20000.0;
    static constexpr float kMinDb = -90.0f, kMaxDb = 0.0f;
    static constexpr double kEqRange = 15.0; // ± dB for the curve

    aas::SpectrumAnalyser analyser_{4096, 48000.0};
    aas::Settings settings_;
    std::vector<float> spec_;   // dB per pixel column
    std::vector<float> curve_;  // EQ dB per pixel column
    void rebuildCurve();
};
