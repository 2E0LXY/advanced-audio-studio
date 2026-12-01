#include "logger.hpp"
#include "mainwindow.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Advanced Audio Studio");
    app.setOrganizationName("2E0LXY");
    aaslog::init(QStringLiteral(AAS_VERSION_STR));
    aasLog("Log directory: " + aaslog::logDir());
    MainWindow w;
    w.show();
    const int rc = app.exec();
    aasLog(QString("exit code %1").arg(rc));
    return rc;
}
