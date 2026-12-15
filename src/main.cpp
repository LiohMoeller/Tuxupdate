#include "updatebackend.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QCommandLineParser>
int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("Tuxphone Update");
    QGuiApplication::setOrganizationName("Spacefun");
    QGuiApplication::setOrganizationDomain("spacefun.ch");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"background-check", "Check for updates and notify the user."});
    parser.process(app);
    UpdateBackend backend;
    if (parser.isSet("background-check")) return backend.backgroundCheck();
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("updateBackend", &backend);
    engine.loadFromModule("Tuxphone.Update", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    return app.exec();
}
