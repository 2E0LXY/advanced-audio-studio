#include "mainwindow.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Advanced Audio Studio");
    app.setOrganizationName("2E0LXY");
    MainWindow w;
    w.show();
    return app.exec();
}
