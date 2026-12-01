#include "mainwindow.hpp"
#include "logger.hpp"
#include "preset.hpp"
#include "spectrumwidget.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace aas;

namespace {
QString bandName(float f) {
    return f >= 1000 ? QString::number(f / 1000.0, 'g', 3) + "k" : QString::number(f, 'g', 3);
}
int dbToMeter(float lin) {
    const float db = lin > 1e-6f ? 20.0f * std::log10(lin) : -60.0f;
    return static_cast<int>(std::clamp(db, -60.0f, 0.0f) + 60.0f);
}
QDoubleSpinBox* spin(double lo, double hi, double step, const char* suffix, QWidget* p) {
    auto* s = new QDoubleSpinBox(p);
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setSuffix(suffix);
    return s;
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("Advanced Audio Studio");
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);

    // Devices.
    auto* devBox = new QGroupBox("Devices", central);
    auto* dl = new QGridLayout(devBox);
    inCombo_ = new QComboBox(devBox);
    outCombo_ = new QComboBox(devBox);
    runBtn_ = new QPushButton("Start", devBox);
    auto* refresh = new QPushButton("Refresh", devBox);
    dl->addWidget(new QLabel("Input (microphone)"), 0, 0);
    dl->addWidget(inCombo_, 0, 1);
    dl->addWidget(new QLabel("Output"), 1, 0);
    dl->addWidget(outCombo_, 1, 1);
    dl->addWidget(refresh, 0, 2);
    dl->addWidget(runBtn_, 1, 2);
    dl->setColumnStretch(1, 1);
    root->addWidget(devBox);

    // Levels and gains.
    auto* gBox = new QGroupBox("Levels", central);
    auto* gl = new QGridLayout(gBox);
    inMeter_ = new QProgressBar(gBox);
    outMeter_ = new QProgressBar(gBox);
    for (auto* m : {inMeter_, outMeter_}) {
        m->setRange(0, 60);
        m->setTextVisible(false);
    }
    inGain_ = new QSlider(Qt::Horizontal, gBox);
    outGain_ = new QSlider(Qt::Horizontal, gBox);
    for (auto* s : {inGain_, outGain_}) s->setRange(-24, 24);
    bypass_ = new QCheckBox("Bypass", gBox);
    gl->addWidget(new QLabel("Input"), 0, 0);
    gl->addWidget(inMeter_, 0, 1);
    gl->addWidget(inGain_, 0, 2);
    gl->addWidget(new QLabel("Output"), 1, 0);
    gl->addWidget(outMeter_, 1, 1);
    gl->addWidget(outGain_, 1, 2);
    gl->addWidget(bypass_, 0, 3, 2, 1);
    gl->setColumnStretch(1, 1);
    gl->setColumnStretch(2, 1);
    root->addWidget(gBox);

    // Spectrum + EQ curve.
    spectrum_ = new SpectrumWidget(central);
    root->addWidget(spectrum_, 1);

    // EQ.
    auto* eqBox = new QGroupBox("Equaliser (±12 dB)", central);
    auto* el = new QGridLayout(eqBox);
    const auto defaults = Settings::defaultBands();
    for (int i = 0; i < kNumBands; ++i) {
        auto* s = new QSlider(Qt::Vertical, eqBox);
        s->setRange(-120, 120); // tenths of dB
        s->setMinimumHeight(140);
        bandSliders_[i] = s;
        bandLabels_[i] = new QLabel("0.0", eqBox);
        bandLabels_[i]->setAlignment(Qt::AlignHCenter);
        auto* name = new QLabel(bandName(defaults[i].freq), eqBox);
        name->setAlignment(Qt::AlignHCenter);
        el->addWidget(bandLabels_[i], 0, i, Qt::AlignHCenter);
        el->addWidget(s, 1, i, Qt::AlignHCenter);
        el->addWidget(name, 2, i);
    }
    auto* resetBtn = new QPushButton("Reset EQ", eqBox);
    el->addWidget(resetBtn, 3, 0, 1, kNumBands);
    root->addWidget(eqBox);

    // Microphone processing.
    auto* pBox = new QGroupBox("Voice processing", central);
    auto* pl = new QGridLayout(pBox);
    hpf_ = new QCheckBox("High-pass", pBox);
    hpfFreq_ = spin(20, 400, 5, " Hz", pBox);
    gate_ = new QCheckBox("Noise gate", pBox);
    gateThr_ = spin(-90, 0, 1, " dB", pBox);
    comp_ = new QCheckBox("Compressor", pBox);
    compThr_ = spin(-60, 0, 1, " dB", pBox);
    compRatio_ = spin(1, 20, 0.5, ":1", pBox);
    compMakeup_ = spin(0, 24, 0.5, " dB", pBox);
    lim_ = new QCheckBox("Limiter", pBox);
    limCeil_ = spin(-20, 0, 0.5, " dB", pBox);
    pl->addWidget(hpf_, 0, 0);
    pl->addWidget(hpfFreq_, 0, 1);
    pl->addWidget(gate_, 1, 0);
    pl->addWidget(gateThr_, 1, 1);
    pl->addWidget(comp_, 2, 0);
    pl->addWidget(compThr_, 2, 1);
    pl->addWidget(compRatio_, 2, 2);
    pl->addWidget(compMakeup_, 2, 3);
    fbGuard_ = new QCheckBox("Feedback guard", pBox);
    fbGuard_->setChecked(true);
    fbGuard_->setToolTip("Detects a howling feedback loop and cuts that frequency on the graphic EQ");
    auto* fbClear = new QPushButton("Clear feedback cuts", pBox);
    pl->addWidget(fbGuard_, 4, 0);
    pl->addWidget(fbClear, 4, 1);
    connect(fbClear, &QPushButton::clicked, this, &MainWindow::clearFeedbackCuts);
    pl->addWidget(lim_, 3, 0);
    pl->addWidget(limCeil_, 3, 1);
    root->addWidget(pBox);

    // Presets and status.
    auto* row = new QHBoxLayout;
    auto* save = new QPushButton("Save preset…", central);
    auto* load = new QPushButton("Load preset…", central);
    status_ = new QLabel("Stopped", central);
    row->addWidget(save);
    row->addWidget(load);
    row->addStretch(1);
    row->addWidget(status_);
    root->addLayout(row);
    setCentralWidget(central);

    // Defaults.
    applyToUi(Settings{});

    connect(runBtn_, &QPushButton::clicked, this, &MainWindow::toggleRun);
    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshDevices);
    connect(resetBtn, &QPushButton::clicked, this, &MainWindow::resetEq);
    connect(save, &QPushButton::clicked, this, &MainWindow::savePreset);
    connect(load, &QPushButton::clicked, this, &MainWindow::loadPreset);
    for (auto* s : bandSliders_) connect(s, &QSlider::valueChanged, this, &MainWindow::settingsChanged);
    for (auto* s : {inGain_, outGain_}) connect(s, &QSlider::valueChanged, this, &MainWindow::settingsChanged);
    for (auto* c : {bypass_, hpf_, gate_, comp_, lim_}) connect(c, &QCheckBox::toggled, this, &MainWindow::settingsChanged);
    for (auto* d : {hpfFreq_, gateThr_, compThr_, compRatio_, compMakeup_, limCeil_})
        connect(d, &QDoubleSpinBox::valueChanged, this, &MainWindow::settingsChanged);

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MainWindow::tick);
    timer_->start(50);

    refreshDevices();
    settingsChanged();
}

MainWindow::~MainWindow() { engine_.stop(); }

void MainWindow::refreshDevices() {
    inDevs_ = WasapiEngine::listDevices(true);
    outDevs_ = WasapiEngine::listDevices(false);
    auto fill = [](QComboBox* cb, const std::vector<DeviceInfo>& v) {
        const QString keep = cb->currentData().toString();
        cb->clear();
        int sel = 0;
        for (size_t i = 0; i < v.size(); ++i) {
            const QString id = QString::fromStdWString(v[i].id);
            cb->addItem(QString::fromStdWString(v[i].name) + (v[i].isDefault ? " (default)" : ""), id);
            if (!keep.isEmpty() ? id == keep : v[i].isDefault) sel = static_cast<int>(i);
        }
        cb->setCurrentIndex(sel);
    };
    fill(inCombo_, inDevs_);
    fill(outCombo_, outDevs_);
}

Settings MainWindow::gather() const {
    Settings s;
    s.inputGainDb = static_cast<float>(inGain_->value());
    s.outputGainDb = static_cast<float>(outGain_->value());
    s.bypass = bypass_->isChecked();
    s.hpfEnabled = hpf_->isChecked();
    s.hpfFreq = static_cast<float>(hpfFreq_->value());
    for (int i = 0; i < kNumBands; ++i) s.bands[i].gainDb = bandSliders_[i]->value() / 10.0f;
    s.gate.enabled = gate_->isChecked();
    s.gate.thresholdDb = static_cast<float>(gateThr_->value());
    s.comp.enabled = comp_->isChecked();
    s.comp.thresholdDb = static_cast<float>(compThr_->value());
    s.comp.ratio = static_cast<float>(compRatio_->value());
    s.comp.makeupDb = static_cast<float>(compMakeup_->value());
    s.limiter.enabled = lim_->isChecked();
    s.limiter.ceilingDb = static_cast<float>(limCeil_->value());
    s.graphicDb = fbCuts_;
    s.graphicEnabled = std::any_of(fbCuts_.begin(), fbCuts_.end(), [](float g) { return g != 0.0f; });
    return s;
}

void MainWindow::applyToUi(const Settings& s) {
    loading_ = true;
    fbCuts_ = s.graphicDb;
    inGain_->setValue(static_cast<int>(std::lround(s.inputGainDb)));
    outGain_->setValue(static_cast<int>(std::lround(s.outputGainDb)));
    bypass_->setChecked(s.bypass);
    hpf_->setChecked(s.hpfEnabled);
    hpfFreq_->setValue(s.hpfFreq);
    for (int i = 0; i < kNumBands; ++i) bandSliders_[i]->setValue(static_cast<int>(std::lround(s.bands[i].gainDb * 10)));
    gate_->setChecked(s.gate.enabled);
    gateThr_->setValue(s.gate.thresholdDb);
    comp_->setChecked(s.comp.enabled);
    compThr_->setValue(s.comp.thresholdDb);
    compRatio_->setValue(s.comp.ratio);
    compMakeup_->setValue(s.comp.makeupDb);
    lim_->setChecked(s.limiter.enabled);
    limCeil_->setValue(s.limiter.ceilingDb);
    loading_ = false;
    settingsChanged();
}

void MainWindow::settingsChanged() {
    if (loading_) return;
    for (int i = 0; i < kNumBands; ++i)
        bandLabels_[i]->setText(QString::number(bandSliders_[i]->value() / 10.0, 'f', 1));
    const Settings s = gather();
    engine_.chain().update(s);
    spectrum_->setSettings(s);
}

void MainWindow::resetEq() {
    for (auto* s : bandSliders_) s->setValue(0);
}

void MainWindow::toggleRun() {
    if (engine_.running()) {
        engine_.stop();
        aasLog("Engine stopped by user");
        runBtn_->setText("Start");
        status_->setText("Stopped");
        return;
    }
    if (inDevs_.empty() || outDevs_.empty()) {
        aasLogError("Start refused: no audio devices found");
        QMessageBox::warning(this, "Advanced Audio Studio", "No audio devices found.");
        return;
    }
    const auto in = inCombo_->currentData().toString().toStdWString();
    const auto out = outCombo_->currentData().toString().toStdWString();
    if (in == out) {
        aasLogError("Start refused: input and output are the same device");
        QMessageBox::warning(this, "Advanced Audio Studio", "Input and output must be different devices.");
        return;
    }
    std::string err;
    if (!engine_.start(in, out, err)) {
        aasLogError("Engine start failed: " + QString::fromStdString(err));
        QMessageBox::critical(this, "Advanced Audio Studio", QString::fromStdString(err));
        return;
    }
    aasLog("Engine started (user action)");
    runBtn_->setText("Stop");
    status_->setText("Running (48 kHz, float32)");
}

void MainWindow::clearFeedbackCuts() {
    fbCuts_.fill(0.0f);
    aasLog("Feedback cuts cleared");
    settingsChanged();
}

void MainWindow::tick() {
    inMeter_->setValue(dbToMeter(engine_.takeInputPeak()));
    outMeter_->setValue(dbToMeter(engine_.takeOutputPeak()));
    if (engine_.running()) {
        float tmp[4096];
        std::size_t n;
        while ((n = engine_.readTap(tmp, 4096)) > 0) spectrum_->push(tmp, n);
        // Feedback analysis uses each channel separately: the mono visual tap (L+R)/2 can cancel
        // out-of-phase howl.
        for (int ch = 0; ch < 2; ++ch)
            while ((n = engine_.readChannelTap(ch, tmp, 4096)) > 0) fbAnalyser_[static_cast<std::size_t>(ch)].push(tmp, n);
        if (fbGuard_->isChecked()) {
            for (std::size_t ch = 0; ch < 2; ++ch) {
                fbAnalyser_[ch].compute(0.0f);
                if (const auto e = fbDetector_[ch].update(fbAnalyser_[ch], timer_->interval() / 1000.0)) {
                    aas::applyFeedbackCut(fbCuts_, e->freqHz);
                    for (auto& d : fbDetector_) d.suppress(d.cooldownSec()); // one cut per event, whichever channel saw it
                    aasLog(QString("Feedback detected at %1 Hz on channel %2 (peak %3 dB, prominence %4 dB): graphic EQ cut applied")
                               .arg(e->freqHz, 0, 'f', 0).arg(ch == 0 ? QStringLiteral("L") : QStringLiteral("R")).arg(e->peakDb, 0, 'f', 1).arg(e->prominenceDb, 0, 'f', 1));
                    status_->setText(QString("Feedback at %1 Hz: cut applied").arg(e->freqHz, 0, 'f', 0));
                    settingsChanged();
                    break;
                }
            }
        }
    }
    spectrum_->refresh();
    if (engine_.failed()) {
        const QString e = QString::fromStdString(engine_.lastError());
        aasLogError("Engine failed at runtime: " + e);
        engine_.stop();
        runBtn_->setText("Start");
        status_->setText("Stopped: " + e);
    }
}

void MainWindow::savePreset() {
    const QString path = QFileDialog::getSaveFileName(this, "Save preset", "preset.json", "JSON (*.json)");
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        QMessageBox::critical(this, "Save preset", "Cannot write file.");
        return;
    }
    f.write(QJsonDocument(toJson(gather())).toJson());
}

void MainWindow::loadPreset() {
    const QString path = QFileDialog::getOpenFileName(this, "Load preset", QString(), "JSON (*.json)");
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::critical(this, "Load preset", "Cannot read file.");
        return;
    }
    QJsonParseError pe;
    const auto doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        QMessageBox::critical(this, "Load preset", "Invalid preset file.");
        return;
    }
    applyToUi(fromJson(doc.object()));
}
