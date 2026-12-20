#include "updatebackend.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <cerrno>

// The private test bus supplies either an empty job list or a D-Bus error.
struct MonitorTest {
    static int check() {
        UpdateBackend backend;
        int stage=0;
        bool good=backend.autoRetry(), awaiting=false;
        constexpr int delays[]={5,10,20,40,60};
        for(int i=0;i<5;++i)good &= backend.retryDelay(i)==delays[i];
        good &= backend.retryDelay(5)==0 && backend.retryDelay(-1)==0;
        good &= backend.retryableDownloadFailure(-ECONNRESET)
            && backend.retryableDownloadFailure(-ETIMEDOUT)
            && !backend.retryableDownloadFailure(-EIO)
            && !backend.retryableDownloadFailure(-ENOSPC)
            && !backend.retryableDownloadFailure(-EBADMSG)
            && !backend.retryableDownloadFailure(-EPROTO)
            && !backend.retryableDownloadFailure(1);
        backend.m_settings.setValue("autoRetry",false);
        good &= !backend.autoRetry();
        backend.m_settings.remove("autoRetry");
        good &= backend.autoRetry();
        QTimer::singleShot(25000, [] { QCoreApplication::exit(2); });
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&] {
            if(backend.checking()){awaiting=true;return;}
            if(!awaiting)return;
            awaiting=false;
            if(stage==0){
                good &= backend.checkTitle()=="No internet connection" && !backend.checkSucceeded()
                    && !backend.updateAvailable() && backend.errorDetails().isEmpty() && backend.lastCheck().isEmpty();
            }else if(stage==1){
                good &= backend.checkSucceeded() && backend.availableVersion()=="20261220123456"
                    && backend.errorString().isEmpty() && !backend.lastCheck().isEmpty();
            }else if(stage==2){
                good &= backend.checkSucceeded() && !backend.updateAvailable()
                    && backend.errorString().isEmpty() && backend.errorDetails().isEmpty();
            }else if(stage==3){
                good &= !backend.checkSucceeded() && !backend.updateAvailable()
                    && backend.checkTitle()=="Update check failed" && backend.errorDetails().contains("Protocol error")
                    && !backend.lastCheck().isEmpty();
            }else{
                good &= backend.checkSucceeded() && !backend.updateAvailable()
                    && backend.errorString().isEmpty()
                    && backend.errorDetails().contains("already installed version");
                QCoreApplication::exit(good ? 0 : 1);
                return;
            }
            const int next=++stage;
            QTimer::singleShot(0,&backend,[&,next]{
                if(next==1)backend.networkStateChanged(70);
                else {
                    if(next==4)backend.m_installedVersion="20261220123456";
                    backend.refresh();
                }
            });
        });
        QTimer::singleShot(0,&backend,[&]{backend.refresh();backend.refresh();});
        return QCoreApplication::exec();
    }
    static int backgroundEqual() {
        UpdateBackend backend;
        backend.m_installedVersion="20261220123456";
        return backend.backgroundAttempt();
    }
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
    if(app.arguments().contains("--background-equal-test"))return MonitorTest::backgroundEqual();
    return app.arguments().contains("--check-test") ? MonitorTest::check() : MonitorTest::run();
}

