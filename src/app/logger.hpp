// File logging for the Qt application: %LOCALAPPDATA%/<org>/<app>/logs/aas.log, rotated at 1 MiB (3 kept).
// Captures Qt messages (qDebug/qWarning/...) and explicit aasLog() calls. Never logs audio content.
#pragma once
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTextStream>
#include <QtGlobal>

namespace aaslog {

inline QMutex& mutex() { static QMutex m; return m; }
inline QString& dirPath() { static QString p; return p; }
constexpr qint64 kMaxBytes = 1024 * 1024;
constexpr int kKeep = 3;

inline QString logDir() { return dirPath(); }

inline void rotate(const QString& base) {
    QFile::remove(base + "." + QString::number(kKeep));
    for (int i = kKeep - 1; i >= 1; --i) QFile::rename(base + "." + QString::number(i), base + "." + QString::number(i + 1));
    QFile::rename(base, base + ".1");
}

inline void write(const char* level, const QString& msg) {
    QMutexLocker lock(&mutex());
    if (dirPath().isEmpty()) return;
    const QString path = dirPath() + "/aas.log";
    if (QFile::exists(path) && QFile(path).size() > kMaxBytes) rotate(path);
    QFile f(path);
    if (!f.open(QIODevice::Append | QIODevice::Text)) return;
    QTextStream(&f) << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << ' ' << level << ' ' << msg << '\n';
}

inline void handler(QtMsgType t, const QMessageLogContext&, const QString& msg) {
    const char* lvl = t == QtDebugMsg ? "DEBUG" : t == QtInfoMsg ? "INFO" : t == QtWarningMsg ? "WARN" : "ERROR";
    write(lvl, msg);
}

inline void init(const QString& appVersion) {
    const QString d = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/logs";
    if (!QDir().mkpath(d)) return;
    dirPath() = d;
    qInstallMessageHandler(handler);
    write("INFO", "---- start, version " + appVersion + ", Qt " + QString::fromLatin1(qVersion()));
}

} // namespace aaslog

inline void aasLog(const QString& msg) { aaslog::write("INFO", msg); }
inline void aasLogError(const QString& msg) { aaslog::write("ERROR", msg); }
