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
            && !backend.retryableDownloadFailure(-EUCLEAN)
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
                    && backend.errorDetails().isEmpty();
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
    static int downloadNetwork(bool expect) {
        UpdateBackend backend;
        return backend.networkAllowsAutomaticDownload()==expect?0:1;
    }
    static int reconnect() {
        UpdateBackend backend;
        backend.m_installedVersion="20261218010101";
        bool good=true,awaiting=false;
        QTimer taps;
        taps.setInterval(20);
        QObject::connect(&taps,&QTimer::timeout,&backend,&UpdateBackend::refresh);
        QTimer::singleShot(22000,[]{QCoreApplication::exit(2);});
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&]{
            if(backend.checking()){
                awaiting=true;
                good &= backend.errorString().isEmpty() && backend.errorDetails().isEmpty();
                return;
            }
            if(!awaiting)return;
            taps.stop();
            good &= backend.checkSucceeded() && backend.availableVersion()=="20261220123456"
                && backend.errorString().isEmpty() && backend.errorDetails().isEmpty()
                && backend.m_checkRetries==4;
            QCoreApplication::exit(good?0:1);
        });
        QTimer::singleShot(0,&backend,[&]{taps.start();backend.refresh();});
        return QCoreApplication::exec();
    }
    static int repeatedSearch() {
        UpdateBackend backend;
        backend.m_installedVersion="20261218010101";
        int stage=0;
        bool good=true, awaiting=false;
        QTimer taps;
        taps.setInterval(15);
        QObject::connect(&taps,&QTimer::timeout,&backend,&UpdateBackend::refresh);
        QTimer::singleShot(10000,[]{QCoreApplication::exit(2);});
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&]{
            if(backend.checking()){
                awaiting=true;
                good &= backend.errorString().isEmpty() && backend.errorDetails().isEmpty();
                return;
            }
            if(!awaiting)return;
            awaiting=false;
            taps.stop();
            if(stage==0){
                // The user can tap the button again as soon as checking is
                // false. It must not reappear while the delayed Describe
                // for this candidate is still outstanding.
                if(backend.releaseNotes().isEmpty()){
                    backend.refresh();
                    QTimer::singleShot(500,[]{QCoreApplication::exit(1);});
                    return;
                }
                good &= backend.checkSucceeded() && backend.availableVersion()=="20261220123456"
                    && backend.releaseNotes().contains("https://example.invalid/new")
                    && backend.errorString().isEmpty();
            }else if(stage==1){
                // An actual optional metadata error does not negate the
                // successful check, and must not retain the old notes.
                good &= backend.checkSucceeded() && backend.updateAvailable()
                    && backend.releaseNotes().isEmpty() && backend.errorString().isEmpty();
            }else if(stage==2){
                // A genuine CheckNew error remains visible.
                good &= !backend.checkSucceeded() && !backend.updateAvailable()
                    && backend.checkTitle()=="Update check failed"
                    && !backend.errorString().isEmpty()
                    && backend.errorDetails().contains("denied");
            }else{
                good &= backend.checkSucceeded() && !backend.updateAvailable()
                    && backend.errorString().isEmpty() && backend.errorDetails().isEmpty();
                QCoreApplication::exit(good?0:1);
                return;
            }
            ++stage;
            QTimer::singleShot(0,&backend,[&]{taps.start();backend.refresh();backend.refresh();});
        });
        QTimer::singleShot(0,&backend,[&]{taps.start();backend.refresh();backend.refresh();});
        return QCoreApplication::exec();
    }
    static int rebootCheck(bool expect) {
        UpdateBackend backend;
        backend.m_installedVersion="20261224122430";
        backend.m_settings.setValue("downloadedVersion","20261225220551");
        backend.m_availableVersion="20261225220551";
        // Persisted cache is never proof of a verified pending update.
        if(backend.downloadReady()) return 1;
        QTimer::singleShot(10000,[]{QCoreApplication::exit(2);});
        QTimer::singleShot(0,&backend,[&]{
            backend.checkPendingReboot([&]{QCoreApplication::exit(backend.rebootRequired()==expect?0:1);});
        });
        return QCoreApplication::exec();
    }
    static int restartNotice(const QString &scenario) {
        UpdateBackend backend;
        backend.m_installedVersion="20261224122430";
        backend.m_jobVersion="20261225220551";
        backend.m_jobPath="/job/42";
        backend.m_phase="Install";
        backend.m_busy=true;
        backend.m_progress=17;
        backend.setForegroundStatusVisible(scenario=="visible"||scenario=="closing");
        if(scenario=="disabled")backend.m_settings.setValue("notificationsEnabled",false);
        if(!backend.keepAliveForCompletion()||!backend.progressIndeterminate())return 1;
        backend.m_phase="Acquire";
        if(backend.progressIndeterminate()||backend.progress()!=17)return 1;
        backend.m_phase="Install";
        bool sawPending=false;
        int completed=0;
        QTimer::singleShot(10000,[]{QCoreApplication::exit(2);});
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&]{
            if(backend.rebootRequired()&&backend.keepAliveForCompletion())sawPending=true;
            if(sawPending&&scenario=="focus-settles"&&completed==0&&!backend.foregroundStatusVisible()){
                // A compositor focus transition can arrive after the real
                // installed state. It must settle before a restart banner.
                QTimer::singleShot(100,&backend,[&]{backend.setForegroundStatusVisible(true);});
            }
            if(!backend.rebootRequired()||backend.keepAliveForCompletion())return;
            if(!sawPending||backend.progress()!=100||backend.progressIndeterminate()){QCoreApplication::exit(1);return;}
            const bool acknowledged=backend.m_settings.value("notifiedRebootVersion").toString()==backend.m_jobVersion;
            if(completed++==0){
                // A delivery failure must not permanently mark it as notified.
                if(acknowledged!=(scenario!="failed-then-retry")){QCoreApplication::exit(1);return;}
                // Reconciliation of the same installed version is idempotent.
                backend.checkPendingReboot();
                return;
            }
            QCoreApplication::exit(acknowledged?0:1);
        });
        QTimer::singleShot(0,&backend,[&]{
            backend.finishJob(1,QDBusObjectPath("/job/42"),0);
            // Installation finished, but signed local state and its announcement
            // are still outstanding. Closing the last window cannot quit yet.
            if(!backend.keepAliveForCompletion())QCoreApplication::exit(1);
            if(scenario=="closing")QTimer::singleShot(25,&backend,[&]{backend.setForegroundStatusVisible(false);});
        });
        return QCoreApplication::exec();
    }
    static int visibleRestartPeer() {
        UpdateBackend backend;
        backend.m_installedVersion="20261224122430";
        backend.setForegroundStatusVisible(true);
        // Independently reconcile authoritative installed state on the real
        // private D-Bus. Keep the second UI observer alive for the test.
        QTimer::singleShot(20000,[]{QCoreApplication::exit(0);});
        QTimer::singleShot(0,&backend,[&]{backend.checkPendingReboot();});
        return QCoreApplication::exec();
    }
    static int genericNotice() {
        UpdateBackend backend;
        backend.setForegroundStatusVisible(true);
        QTimer::singleShot(5000,[]{QCoreApplication::exit(2);});
        QTimer::singleShot(0,&backend,[&]{
            backend.sendNotification("Update ready to install","Background download verified",
                                     [](bool delivered){QCoreApplication::exit(delivered?0:1);});
        });
        return QCoreApplication::exec();
    }
    static int cleanupCheck(bool alreadyRecovered) {
        UpdateBackend backend;
        backend.m_installedVersion="20261224122430";
        backend.m_jobVersion="20261225220551";
        backend.m_availableVersion=backend.m_jobVersion;
        backend.m_recoveryAttempted=alreadyRecovered;
        backend.m_busy=true;
        QTimer::singleShot(10000,[]{QCoreApplication::exit(2);});
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&]{
            if(!backend.busy())QCoreApplication::exit(!backend.rebootRequired()&&!backend.errorString().isEmpty()?0:1);
        });
        // Exercise the pre-submission state machine after its outer lock/guard.
        // The mock changes CheckNew after a valid Vacuum, so no retry may submit.
        QTimer::singleShot(0,&backend,[&]{backend.prepareJob("Install");});
        return QCoreApplication::exec();
    }
    static int supersededInstall(const QString &scenario) {
        UpdateBackend backend;
        const QString old="20261225220551", newer="20261226220551";
        backend.m_installedVersion="20261224122430";
        backend.m_jobVersion=old;
        backend.m_availableVersion=old;
        backend.m_verifiedDownloadVersion=old;
        backend.m_releaseNotes="Old release notes";
        backend.m_checkSucceeded=true;
        backend.m_settings.setValue("downloadedVersion",old);
        backend.m_settings.setValue("jobVersion",old);
        backend.m_settings.setValue("jobPhase","Install");
        // Exercise the real pre-Install D-Bus guard, with its actual
        // submission lock held, without installing any real image.
        backend.m_submitting=QDBusConnection::sessionBus().registerService("ch.spacefun.Tuxupdate.Submission");
        if(!backend.m_submitting)return 3;
        QTimer::singleShot(10000,[]{QCoreApplication::exit(2);});
        QObject::connect(&backend,&UpdateBackend::stateChanged,[&]{
            if(backend.busy()||backend.checking())return;
            if(scenario=="newer" && !backend.checkSucceeded() && backend.errorString().isEmpty())return;
            if(scenario=="reboot" && !backend.rebootRequired() && backend.errorString().isEmpty())return;
            bool good=!backend.m_submitting && !backend.m_settings.contains("jobVersion")
                && !backend.m_settings.contains("jobPhase");
            if(scenario=="newer"){
                good &= backend.checkSucceeded() && backend.availableVersion()==newer
                    && backend.errorString().isEmpty() && !backend.downloadReady()
                    && !backend.m_settings.contains("downloadedVersion")
                    && backend.releaseNotes().contains("https://example.invalid/newer");
            }else if(scenario=="reboot"){
                good &= backend.rebootRequired() && !backend.updateAvailable()
                    && backend.errorString().isEmpty();
            }else{
                good &= !backend.errorString().isEmpty() && !backend.rebootRequired();
            }
            QCoreApplication::exit(good?0:1);
        });
        QTimer::singleShot(0,&backend,[&]{backend.submitJob("Install");});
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
    if(auto i=app.arguments().indexOf("--superseded-install-test");i>=0)return MonitorTest::supersededInstall(app.arguments().value(i+1));
    if(app.arguments().contains("--download-network-test"))return MonitorTest::downloadNetwork(app.arguments().contains("--expect-allowed"));
    if(app.arguments().contains("--reconnect-test"))return MonitorTest::reconnect();
    if(app.arguments().contains("--repeated-search-test"))return MonitorTest::repeatedSearch();
    if(app.arguments().contains("--cleanup-check"))return MonitorTest::cleanupCheck(app.arguments().contains("--already-recovered"));
    if(app.arguments().contains("--reboot-check"))return MonitorTest::rebootCheck(app.arguments().contains("--expect-reboot"));
    if(auto i=app.arguments().indexOf("--restart-notice-test");i>=0)return MonitorTest::restartNotice(app.arguments().value(i+1));
    if(app.arguments().contains("--visible-restart-peer"))return MonitorTest::visibleRestartPeer();
    if(app.arguments().contains("--generic-notice-test"))return MonitorTest::genericNotice();
    if(app.arguments().contains("--background-equal-test"))return MonitorTest::backgroundEqual();
    return app.arguments().contains("--check-test") ? MonitorTest::check() : MonitorTest::run();
}

