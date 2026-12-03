#pragma once
#include "../core/feedback_guard.hpp"
#include "../audio/wasapi_engine.hpp"

#include <QMainWindow>
#include <array>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;
class QTimer;
class SpectrumWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

private slots:
    void toggleRun();
    void refreshDevices();
    void settingsChanged();
    void tick();
    void savePreset();
    void loadPreset();
    void resetEq();
    void clearFeedbackCuts();

private:
    aas::Settings gather() const;
    void applyToUi(const aas::Settings& s);

    aas::WasapiEngine engine_;
    std::vector<aas::DeviceInfo> inDevs_, outDevs_;

    QComboBox *inCombo_{}, *outCombo_{};
    QPushButton *runBtn_{};
    QLabel *status_{};
    QProgressBar *inMeter_{}, *outMeter_{};
    QSlider *inGain_{}, *outGain_{};
    QCheckBox *bypass_{}, *hpf_{}, *gate_{}, *comp_{}, *lim_{};
    QDoubleSpinBox *hpfFreq_{}, *gateThr_{}, *compThr_{}, *compRatio_{}, *compMakeup_{}, *limCeil_{};
    std::array<QSlider*, aas::kNumBands> bandSliders_{};
    std::array<QLabel*, aas::kNumBands> bandLabels_{};
    SpectrumWidget* spectrum_{};
    QTimer* timer_{};
    QCheckBox* fbGuard_{};
    std::array<aas::SpectrumAnalyser, 2> fbAnalyser_{aas::SpectrumAnalyser(4096, 48000.0), aas::SpectrumAnalyser(4096, 48000.0)};
    std::array<aas::FeedbackDetector, 2> fbDetector_;
    aas::GraphicGains fbCuts_{};
    bool loading_ = false;
};
