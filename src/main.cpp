#include "updatebackend.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QTimer>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QTranslator>
#include <QLocale>
#include <QStandardPaths>
#include <QStringList>
static void loadTranslation(QCoreApplication &app, QTranslator &translator) {
    QString language=QLocale::system().name().section('_',0,0);
    if(language=="pt") language="pt_BR";
    const QString file=QStandardPaths::locate(QStandardPaths::GenericDataLocation,
        "tuxphone-update/translations/tuxphone-update_"+language+".qm");
    if(!file.isEmpty()&&translator.load(file)) app.installTranslator(&translator);
}
int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i=1;i<argc;++i) arguments << QString::fromLocal8Bit(argv[i]);
    if (arguments.size()==2 && arguments.first()=="--guard") {
        QCoreApplication app(argc,argv);
        return SleepGuard::run(arguments.last());
    }
    if (arguments.contains("--background-check")) {
        QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationName("Tuxphone Update");
        QCoreApplication::setOrganizationName("Spacefun");
        QCoreApplication::setOrganizationDomain("spacefun.ch");
        QTranslator translator; loadTranslation(app,translator);
        UpdateBackend backend;
        return backend.backgroundCheck();
    }
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("Tuxphone Update");
    QGuiApplication::setOrganizationName("Spacefun");
    QGuiApplication::setOrganizationDomain("spacefun.ch");
    QTranslator translator; loadTranslation(app,translator);
    UpdateBackend backend;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("updateBackend", &backend);
    engine.loadFromModule("Tuxphone.Update", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    if (arguments.contains("--smoke-test")) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (!window) return 2;
        QTimer::singleShot(1500, &app, [&app, window] {
            app.exit(app.allWindows().contains(window) && window->isVisible() ? 0 : 3);
        });
    }
    return app.exec();
}
