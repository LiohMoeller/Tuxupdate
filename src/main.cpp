#include "updatebackend.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QTimer>
#include <QVariant>
#include <QMetaObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QSettings>
#include <QTranslator>
static void migrateSettings() {
    QSettings current;
    if (!current.allKeys().isEmpty()) return;
    QSettings previous("Spacefun", "Tuxphone Update");
    for (const auto &key : previous.allKeys())
        current.setValue(key, previous.value(key));
    current.sync();
}
#include <QLocale>
#include <QStandardPaths>
#include <QStringList>
static void loadTranslation(QCoreApplication &app, QTranslator &translator) {
    QString language=QLocale::system().name().section('_',0,0);
    if(language=="pt") language="pt_BR";
    const QString file=QStandardPaths::locate(QStandardPaths::GenericDataLocation,
        "tuxupdate/translations/tuxupdate_"+language+".qm");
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
        QCoreApplication::setApplicationName("Tuxupdate");
        QCoreApplication::setOrganizationName("Spacefun");
        QCoreApplication::setOrganizationDomain("spacefun.ch");
        migrateSettings();
        QTranslator translator; loadTranslation(app,translator);
        UpdateBackend backend;
        return backend.backgroundCheck();
    }
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("Tuxupdate");
    QGuiApplication::setOrganizationName("Spacefun");
    QGuiApplication::setOrganizationDomain("spacefun.ch");
    migrateSettings();
    QTranslator translator; loadTranslation(app,translator);
    QGuiApplication::setDesktopFileName("ch.spacefun.tuxupdate");
    UpdateBackend backend;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("updateBackend", &backend);
    engine.loadFromModule("Tuxupdate", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    // Closing the last window does not abandon a confirmed system install.
    // Keep only its completion observer alive; quit promptly after verification
    // and, when no status page was visible, delivery of the restart notice.
    app.setQuitOnLastWindowClosed(false);
    bool windowClosed=false;
    const auto maybeQuit=[&]{if(windowClosed&&!backend.keepAliveForCompletion())app.quit();};
    QObject::connect(&app,&QGuiApplication::lastWindowClosed,&app,[&]{windowClosed=true;maybeQuit();});
    QObject::connect(&backend,&UpdateBackend::stateChanged,&app,maybeQuit);
    if(auto *root=qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
        QObject::connect(root,&QQuickWindow::visibleChanged,&app,[&](bool visible){if(visible)windowClosed=false;});
    if (arguments.contains("--smoke-test")) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (!window) return 2;
        QTimer::singleShot(1500, &app, [&app, window] {
            if (!app.allWindows().contains(window) || !window->isVisible()) {
                app.exit(3);
                return;
            }
            QVariant result;
            const bool invoked = QMetaObject::invokeMethod(window, "navigationSmokeTest",
                                                           Q_RETURN_ARG(QVariant, result));
            app.exit(invoked && result.toBool() ? 0 : 4);
        });
    }
    return app.exec();
}
