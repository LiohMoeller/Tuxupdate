#include "updatebackend.h"
#include <QCoreApplication>
#include <QTemporaryDir>

// The private test bus supplies either an empty job list or a D-Bus error.
struct MonitorTest {
    static int run() {
        UpdateBackend backend;
        backend.m_jobPath="/job/42";
        backend.m_jobVersion="20261218010101";
        backend.m_phase="Install";
        backend.m_busy=true;
        backend.m_settings.setValue("jobPath",backend.m_jobPath);
        backend.m_poll.start(50);
        QTimer::singleShot(5000, [] { QCoreApplication::exit(2); });
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&] {
            const bool safe=!backend.busy() && !backend.rebootRequired() &&
                !backend.errorString().isEmpty() && !backend.m_recoveryAttempted &&
                !backend.m_poll.isActive() && backend.m_jobPath.isEmpty() &&
                backend.m_settings.value("jobPath").toString()=="/job/42";
            QCoreApplication::exit(safe ? 0 : 1);
        });
        return QCoreApplication::exec();
    }
};

int main(int argc,char **argv) {
    QTemporaryDir config;
    if(!config.isValid())return 3;
    qputenv("XDG_CONFIG_HOME",config.path().toUtf8());
    QCoreApplication app(argc,argv);
    app.setOrganizationName("Test");
    return MonitorTest::run();
}
