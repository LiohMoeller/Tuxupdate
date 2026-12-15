#include "updatebackend.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QStringList>
int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i=1;i<argc;++i) arguments << QString::fromLocal8Bit(argv[i]);
    if (arguments.contains("--background-check")) {
        QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationName("Tuxphone Update");
        QCoreApplication::setOrganizationName("Spacefun");
        QCoreApplication::setOrganizationDomain("spacefun.ch");
        UpdateBackend backend;
        return backend.backgroundCheck();
    }
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("Tuxphone Update");
    QGuiApplication::setOrganizationName("Spacefun");
    QGuiApplication::setOrganizationDomain("spacefun.ch");
    QQmlApplicationEngine engine;
    UpdateBackend backend;
    engine.rootContext()->setContextProperty("updateBackend", &backend);
    engine.loadFromModule("Tuxphone.Update", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    return app.exec();
}
