#include "updatebackend.h"
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusInterface>
#include <QDBusReply>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QLocale>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>
#include <QProcess>
#include <QCoreApplication>
static const QString service="org.freedesktop.sysupdate1";
static const QString path="/org/freedesktop/sysupdate1/target/host";
static const QString iface="org.freedesktop.sysupdate1.Target";
static const QString manager="/org/freedesktop/sysupdate1";
static const QString managerIface="org.freedesktop.sysupdate1.Manager";
UpdateBackend::UpdateBackend(QObject *p):QObject(p) {
    m_status=tr("Ready"); loadInstalledVersion();
    const auto last=QDateTime::fromString(m_settings.value("lastCheck").toString(),Qt::ISODate);
    if(last.isValid())m_lastCheck=QLocale().toString(last,QLocale::ShortFormat);
    m_poll.setInterval(1000);
    connect(&m_poll,&QTimer::timeout,this,&UpdateBackend::pollJob);
    m_bus.connect(service,manager,managerIface,"JobRemoved",this,SLOT(finishJob(quint64,QDBusObjectPath,int)));
    if (!QCoreApplication::arguments().contains("--background-check")) {
        m_bus.connect("org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
                      "org.freedesktop.NetworkManager", "StateChanged", this, SLOT(networkStateChanged(uint)));
        applyTimerState(); checkPendingReboot(); loadJob();
    }
}
void UpdateBackend::call(const QString &object,const QString &interface,const QString &method,
                         const QList<QVariant> &args,ReplyHandler done) {
    auto msg=QDBusMessage::createMethodCall(service,object,interface,method);
    msg.setArguments(args);
    auto *w=new QDBusPendingCallWatcher(m_bus.asyncCall(msg),this);
    connect(w,&QDBusPendingCallWatcher::finished,this,[w,done](){auto r=w->reply();w->deleteLater();done(r);});
}
void UpdateBackend::loadInstalledVersion() {
    QFile f("/etc/os-release"); if(!f.open(QIODevice::ReadOnly|QIODevice::Text)) return;
    while(!f.atEnd()) {
        const auto l=QString::fromUtf8(f.readLine()).trimmed();
        if(l.startsWith("IMAGE_VERSION=")){m_installedVersion=l.section('=',1).remove('"');break;}
        if(m_installedVersion.isEmpty()&&l.startsWith("VERSION_ID="))m_installedVersion=l.section('=',1).remove('"');
    }
}
void UpdateBackend::sendNotification(const QString &title,const QString &body){
    if(!notificationsEnabled())return;
    auto notify=QDBusMessage::createMethodCall("org.freedesktop.Notifications","/org/freedesktop/Notifications","org.freedesktop.Notifications","Notify");
    notify.setArguments({"Tuxupdate",uint(0),"system-software-update",title,body,QStringList{},QVariantMap{{"urgency",uint(1)},{"desktop-entry","ch.spacefun.tuxupdate"}},int(0)});
    QDBusConnection::sessionBus().asyncCall(notify);
}
void UpdateBackend::checkPendingReboot(){
    // A newer staged version is not sufficient evidence that the update
    // transaction has finished: sysupdated may still be acquiring/installing.
    // Always let active jobs take precedence over the reboot notification.
    call(manager,managerIface,"ListJobs",{},[this](const QDBusMessage &jobsReply){
        if(jobsReply.type()==QDBusMessage::ErrorMessage||jobsReply.signature()!="a(tsuo)"||jobsReply.arguments().isEmpty())
            return; // Unknown job state: do not announce reboot yet.
        bool active=false;
        const auto jobs=jobsReply.arguments().first().value<QDBusArgument>();
        jobs.beginArray();
        while(!jobs.atEnd()){
            quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
            jobs.beginStructure();jobs>>id>>type>>percent>>object;jobs.endStructure();
            if(type=="acquire"||type=="install"||type=="update"){active=true;break;}
        }
        jobs.endArray();
        if(active)return;
        call(path,iface,"GetVersion",{},[this](const QDBusMessage&r){
            if(r.type()==QDBusMessage::ErrorMessage||r.arguments().isEmpty())return;
            const QString installed=r.arguments().first().toString();
            if(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion){
                m_rebootRequired=true;m_busy=false;m_progress=100;
                m_status=tr("An installed update is waiting for a restart.");
                if(m_settings.value("notifiedRebootVersion").toString()!=installed){
                    sendNotification(tr("Restart required"),tr("The update is installed. Restart the system to use the new version."));
                    m_settings.setValue("notifiedRebootVersion",installed);
                }
                emit stateChanged();
            }
        });
    });
}
bool UpdateBackend::batterySafe(QString *reason) const {
    const QDir root("/sys/class/power_supply");
    const auto batteries=root.entryList(QStringList{"BAT*"},QDir::Dirs|QDir::NoDotAndDotDot);
    for(const auto &battery:batteries){
        QFile capacity(root.filePath(battery+"/capacity")),status(root.filePath(battery+"/status"));
        if(!capacity.open(QIODevice::ReadOnly|QIODevice::Text)||!status.open(QIODevice::ReadOnly|QIODevice::Text))continue;
        bool ok=false;const int percent=QString::fromLatin1(capacity.readAll()).trimmed().toInt(&ok);
        const QString state=QString::fromLatin1(status.readAll()).trimmed();
        if(ok&&percent<30&&state!="Charging"&&state!="Full"){
            *reason=tr("Battery level is below 30%. Connect the charger before installing the update.");
            return false;
        }
    }
    return true;
}
void UpdateBackend::applyTimerState(){
    auto msg=QDBusMessage::createMethodCall("org.freedesktop.systemd1","/org/freedesktop/systemd1",
        "org.freedesktop.systemd1.Manager",autoCheck()?"StartUnit":"StopUnit");
    msg.setArguments({"tuxupdate-check.timer","replace"});
    QDBusConnection::sessionBus().asyncCall(msg);
}
void UpdateBackend::setAutoCheck(bool enabled){
    m_settings.setValue("autoCheck",enabled);
    if(!enabled){m_settings.setValue("autoDownload",false);m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);}
    applyTimerState();emit stateChanged();
}
void UpdateBackend::setAutoDownload(bool enabled){
    const bool active=autoCheck()&&enabled;
    m_settings.setValue("autoDownload",active);
    if(!active){m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);}
    if(active){
        m_settings.remove("lastCheck");
        QProcess::startDetached(QCoreApplication::applicationFilePath(),{"--background-check"});
    }
    emit stateChanged();
}
void UpdateBackend::setDownloadOnMobile(bool enabled){
    m_settings.setValue("downloadOnMobile",enabled);emit stateChanged();
}
void UpdateBackend::setAutoRetry(bool enabled){
    m_settings.setValue("autoRetry",enabled);
    if(!enabled){
        m_settings.remove("retryPending");
        m_settings.remove("retryCount");
        applyRetryTimer(false);
    }
    emit stateChanged();
}
void UpdateBackend::applyRetryTimer(bool enabled){
    auto bus=QDBusConnection::sessionBus();
    auto reload=QDBusMessage::createMethodCall("org.freedesktop.systemd1","/org/freedesktop/systemd1",
        "org.freedesktop.systemd1.Manager","Reload");
    bus.call(reload,QDBus::Block,5000);
    auto msg=QDBusMessage::createMethodCall("org.freedesktop.systemd1","/org/freedesktop/systemd1",
        "org.freedesktop.systemd1.Manager",enabled?"StartUnit":"StopUnit");
    msg.setArguments({"tuxupdate-retry.timer","replace"});
    bus.asyncCall(msg);
}
bool UpdateBackend::vacuumIncomplete(QString *error) const {
    auto msg=QDBusMessage::createMethodCall(service,path,iface,"Vacuum");
    const auto reply=m_bus.call(msg,QDBus::Block,60000);
    if(reply.type()==QDBusMessage::ErrorMessage){
        if(error)*error=reply.errorMessage();
        return false;
    }
    return true;
}
bool UpdateBackend::networkAllowsAutomaticDownload() const {
    const auto bus=QDBusConnection::systemBus();
    auto property=[&](const QString &object,const QString &interface,const QString &name)->QVariant {
        auto msg=QDBusMessage::createMethodCall("org.freedesktop.NetworkManager",object,
            "org.freedesktop.DBus.Properties","Get");
        msg.setArguments({interface,name});
        const auto reply=bus.call(msg,QDBus::Block,5000);
        if(reply.type()==QDBusMessage::ErrorMessage||reply.arguments().isEmpty())return {};
        const auto wrapped=reply.arguments().first();
        return wrapped.canConvert<QDBusVariant>()?wrapped.value<QDBusVariant>().variant():QVariant{};
    };
    const auto active=property("/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager","ActiveConnections");
    if(!active.isValid())return false;
    const auto paths=qdbus_cast<QList<QDBusObjectPath>>(active.value<QDBusArgument>());
    for(const auto &connection:paths){
        const auto object=connection.path();
        const auto defaultRoute=property(object,"org.freedesktop.NetworkManager.Connection.Active","Default");
        if(!defaultRoute.toBool())continue;
        const auto type=property(object,"org.freedesktop.NetworkManager.Connection.Active","Type").toString();
        if(type=="802-11-wireless")return true;
        if(downloadOnMobile()&&(type=="gsm"||type=="cdma"))return true;
    }
    return false;
}
void UpdateBackend::setNotificationsEnabled(bool enabled){
    m_settings.setValue("notificationsEnabled",enabled);emit stateChanged();
}
QString UpdateBackend::checkTitle() const {
    if(m_checking)return tr("Checking for updates…");
    if(m_checkFailed)return m_offline ? tr("No internet connection") : tr("Update check failed");
    if(!m_checkSucceeded)return tr("Update status unknown");
    return m_availableVersion.isEmpty() ? tr("The system is up to date.") : tr("A new version is available.");
}
void UpdateBackend::setCheckError(bool offline, const QString &details){
    m_checking=false;
    m_checkSucceeded=false;
    m_checkFailed=true;
    m_offline=offline;
    m_errorDetails=details;
    m_error=offline
        ? tr("Connect your device to the internet and try again.")
        : tr("Could not check for updates. Check your internet connection or try again later.");
    emit stateChanged();
}
void UpdateBackend::networkStateChanged(uint state){
    m_networkState=state;
    // NetworkManager states SITE (60) and GLOBAL (70) indicate a usable
    // network route. The actual CheckNew request still determines success.
    if(state>=60 && m_checkFailed && autoCheck() && !m_busy && !m_checking && !m_rebootRequired)
        refresh();
}
void UpdateBackend::refresh() {
    if(m_busy||m_checking||m_rebootRequired)return;
    m_checking=true;m_checkSucceeded=false;m_checkFailed=false;m_offline=false;
    m_error.clear();m_errorDetails.clear();m_availableVersion.clear();m_releaseNotes.clear();
    m_status=tr("Checking for updates…");emit stateChanged();
    const auto check=[this]{
        call(path,iface,"CheckNew",{},[this](const QDBusMessage&r){
            if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
            if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="s"||r.arguments().size()!=1){
                setCheckError(m_networkState==10||m_networkState==20,
                              r.errorMessage().isEmpty()?tr("System update service unavailable."):r.errorMessage());
                return;
            }
            m_availableVersion=r.arguments().first().toString();
            m_checking=false;m_checkSucceeded=true;
            const auto now=QDateTime::currentDateTime();
            m_lastCheck=QLocale().toString(now,QLocale::ShortFormat);
            m_settings.setValue("lastCheck",now.toString(Qt::ISODate));
            m_settings.setValue("lastAvailableVersion",m_availableVersion);
            if(m_availableVersion.isEmpty()){m_status=tr("The system is up to date.");emit stateChanged();return;}
            m_status=tr("A new version is available.");
            const QString version=m_availableVersion;
            call(path,iface,"Describe",{version,QVariant::fromValue(quint64(0))},[this,version](const QDBusMessage&d){
                // Release notes are optional, and an outdated response must
                // never replace the result of a more recent check.
                if(m_checking||!m_checkSucceeded||m_availableVersion!=version||
                   d.type()==QDBusMessage::ErrorMessage||d.arguments().isEmpty())return;
                const auto j=QJsonDocument::fromJson(d.arguments().first().toString().toUtf8()).object();
                const auto urls=j.value("changelogUrls").toArray();
                if(!urls.isEmpty()){QUrl u(urls.first().toString());if(u.isValid()&&(u.scheme()=="https"||u.scheme()=="http"))m_releaseNotes=tr("Release notes: %1").arg(u.toString());}
                emit stateChanged();
            }); emit stateChanged();
        });
    };
    // Use NetworkManager's standard state, not a public ping endpoint.
    // If NetworkManager is absent/unknown, let sysupdated attempt the check.
    auto msg=QDBusMessage::createMethodCall("org.freedesktop.NetworkManager","/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties","Get");
    msg.setArguments({"org.freedesktop.NetworkManager","State"});
    auto *watcher=new QDBusPendingCallWatcher(m_bus.asyncCall(msg,3000),this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,check]{
        const auto reply=watcher->reply();watcher->deleteLater();
        const uint state=reply.type()==QDBusMessage::ReplyMessage&&!reply.arguments().isEmpty()
            ? reply.arguments().first().value<QDBusVariant>().variant().toUInt() : 0;
        if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
        m_networkState=state;
        if(state==10||state==20){setCheckError(true);return;}
        check();
    });
}
void UpdateBackend::installUpdate(){
    if(m_busy||m_checking||!m_checkSucceeded||m_rebootRequired||m_availableVersion.isEmpty())return;
    QString reason;if(!batterySafe(&reason)){setError(reason);return;}
    m_recoveryAttempted=false;
    m_jobVersion=m_availableVersion;
    if(downloadReady()){startJob("Install");return;}
    startJob("Acquire");
}
bool UpdateBackend::protect() {
    if (m_guard.begin()) return true;
    m_busy=false;
    setError(tr("Could not prevent sleep during the update."));
    qWarning() << m_error;
    return false;
}
void UpdateBackend::startJob(const QString &method) {
    m_busy=true;
    if(!m_submitting){
        m_submitting=QDBusConnection::sessionBus().registerService("ch.spacefun.Tuxupdate.Submission");
        if(!m_submitting){m_busy=false;setError(tr("A system update is already running."));return;}
    }
    call(manager,managerIface,"ListJobs",{},[this,method](const QDBusMessage &jobs){
        if(jobs.type()==QDBusMessage::ErrorMessage){m_busy=false;setError(jobs.errorMessage());return;}
        if(!jobs.arguments().isEmpty()){
            const QDBusArgument a=jobs.arguments().first().value<QDBusArgument>();a.beginArray();
            while(!a.atEnd()){
                quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
                a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
                if(type=="acquire"||type=="install"||type=="update"){
                    if (!protect()) return;
                    m_phase="external-"+type;
                    m_jobPath=object.path();m_progress=int(percent);m_busy=true;
                    m_status=tr("A system update is already running.");
                    m_poll.start();emit stateChanged();return;
                }
            }
            a.endArray();
        }
        if (!protect()) return;
        m_busy=true;m_progress=0;
        m_status=method=="Acquire"?tr("Downloading and verifying update…"):tr("Installing update…");
        emit stateChanged();
        const auto submit=[this,method](){
            call(path,iface,method,{m_jobVersion,QVariant::fromValue(quint64(0))},[this,method](const QDBusMessage&r){
                if(r.type()==QDBusMessage::ErrorMessage||r.arguments().size()<3){m_busy=false;setError(r.errorMessage().isEmpty()?tr("Could not start update."):r.errorMessage());return;}
                m_jobVersion=r.arguments().at(0).toString();m_jobPath=r.arguments().at(2).value<QDBusObjectPath>().path();m_phase=method;
                m_settings.setValue("jobPath",m_jobPath);m_settings.setValue("jobVersion",m_jobVersion);m_settings.setValue("jobPhase",method);
                m_settings.sync();m_poll.start();pollJob();
            });
        };
        if(method!="Install"){submit();return;}
        // Cover cached downloads, completed acquisitions and resumed jobs.
        const QString expected=m_jobVersion;
        call(path,iface,"CheckNew",{},[this,expected,submit](const QDBusMessage &reply){
            if(reply.type()==QDBusMessage::ErrorMessage || reply.arguments().isEmpty() ||
               expected.isEmpty() || m_jobVersion!=expected || reply.arguments().first().toString()!=expected){
                m_busy=false;
                m_availableVersion.clear();
                m_releaseNotes.clear();
                m_settings.remove("jobPhase");
                m_settings.remove("jobVersion");
                m_settings.remove("jobPath");
                setError(reply.errorMessage().isEmpty()?tr("Could not start update."):reply.errorMessage());
                return;
            }
            submit();
        });
    });
}
void UpdateBackend::loadJob(){
    m_jobPath=m_settings.value("jobPath").toString();m_jobVersion=m_settings.value("jobVersion").toString();
    m_busy=true;
    const QString savedPath=m_jobPath;
    call(manager,managerIface,"ListJobs",{},[this,savedPath](const QDBusMessage &reply){
        if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="a(tsuo)"){
            m_busy=false;m_jobPath.clear();setCheckError(false,tr("System update service unavailable."));return;
        }
        bool found=false;
        if(reply.type()!=QDBusMessage::ErrorMessage&&!reply.arguments().isEmpty()){
            const QDBusArgument a=reply.arguments().first().value<QDBusArgument>();a.beginArray();
            while(!a.atEnd()){
                quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
                a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
                const bool ours=!savedPath.isEmpty()&&object.path()==savedPath;
                const bool updateJob=type=="acquire"||type=="install"||type=="update";
                if(updateJob){
                    found=true;m_jobPath=object.path();m_progress=int(percent);
                    m_phase=ours?m_settings.value("jobPhase").toString():"external-"+type;
                    if(m_phase!="AutoAcquire")m_phase="external-"+type;
                    break;
                }
            }
            a.endArray();
        }
        if(found){
            if(!protect())return;
            m_busy=true;m_status=tr("An update is still running.");
            m_poll.start();pollJob();emit stateChanged();return;
        }
        if(savedPath.isEmpty()){m_busy=false;emit stateChanged();refresh();return;}
        // A missing job is not proof of a verified download.
        call(path,iface,"GetVersion",{},[this](const QDBusMessage &version){
            const QString installed=version.type()==QDBusMessage::ErrorMessage||version.arguments().isEmpty()?QString():version.arguments().first().toString();
            m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
            if(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion&&installed==m_jobVersion){
                m_rebootRequired=true;m_progress=100;m_status=tr("Update installed. Restart the system to finish.");
                sendNotification(tr("Restart required"),m_status);
            } else {m_status=tr("The previous update job is no longer active.");}
            m_jobPath.clear();m_busy=false;emit stateChanged();refresh();
        });
    });
}
void UpdateBackend::pollJob(){
    if(m_jobPath.isEmpty()||m_pollPending)return;
    m_pollPending=true;
    const auto current=m_jobPath;
    call(manager,managerIface,"ListJobs",{},[this,current](const QDBusMessage &r){
        m_pollPending=false;
        if(current!=m_jobPath)return;
        const auto lost=[this](){
            if(++m_pollFailures<10)return;
            m_pollFailures=0;
            m_poll.stop();
            // Keep persistent job metadata for loadJob(). No result means no Vacuum.
            m_jobPath.clear();
            m_busy=false;
            setError(tr("System update service unavailable."));
        };
        if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="a(tsuo)"){
            lost();
            return;
        }
        const auto a=r.arguments().first().value<QDBusArgument>();
        a.beginArray();
        bool found=false;
        while(!a.atEnd()){
            quint64 id;QString type;quint32 percent;QDBusObjectPath object;
            a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
            if(object.path()==current){found=true;m_progress=int(percent);}
        }
        a.endArray();
        if(found){m_pollFailures=0;emit stateChanged();}
        else lost(); // JobRemoved may still arrive after the snapshot.
    });
}
void UpdateBackend::finishJob(quint64,const QDBusObjectPath &object,int status){
    if(object.path()!=m_jobPath||m_backgroundLoop)return;
    m_poll.stop();
    m_pollFailures=0;
    const auto phase=m_phase;
    if(status!=0&&phase=="Install"&&!m_recoveryAttempted){
        // A failed installation may leave a partially installed sysupdate target.
        // Vacuum once through the native systemd-sysupdated API, then retry the
        // same version. The current booted version is never changed by Vacuum.
        m_recoveryAttempted=true;
        m_guard.end();
        m_status=tr("Cleaning up incomplete update…");
        emit stateChanged();
        call(path,iface,"Vacuum",{},[this](const QDBusMessage &reply){
            if(reply.type()==QDBusMessage::ErrorMessage){
                m_busy=false;m_jobPath.clear();
                m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
                setError(tr("Could not clean up incomplete update: %1").arg(reply.errorMessage()));
                return;
            }
            m_jobPath.clear();
            m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
            m_progress=0;
            startJob("Install");
        });
        return;
    }
    if(status!=0||phase!="Acquire"){m_guard.end();releaseSubmission();}
    if(phase.startsWith("external-")){
        m_busy=false;m_jobPath.clear();
        m_status=tr("The previous update job is no longer active.");
        checkPendingReboot();emit stateChanged();return;
    }
    if(status!=0&&phase=="Acquire"){
        m_status=tr("Cleaning up incomplete download…");emit stateChanged();
        call(path,iface,"Vacuum",{},[this,status](const QDBusMessage &reply){
            m_busy=false;m_jobPath.clear();
            m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
            if(reply.type()==QDBusMessage::ErrorMessage){
                m_errorDetails=reply.errorMessage();
                m_error=tr("The incomplete download could not be cleaned up. No further download will be started. Check the system update authorization or logs.");
            }else{
                m_errorDetails=tr("systemd-sysupdate job result: %1").arg(status);
                m_error=tr("The download failed. Incomplete update data was cleaned up. You can safely try the download again.");
            }
            m_status=tr("Download could not be completed.");emit stateChanged();
        });
        return;
    }
    if(status!=0){
        m_busy=false;m_jobPath.clear();m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_errorDetails=tr("systemd-sysupdate job result: %1").arg(status);
        m_error=tr("The update service could not complete the operation. Your currently installed system remains in place. Try again later or inspect the technical details.");
        m_status=tr("Update could not be completed.");emit stateChanged();return;
    }
    m_jobPath.clear();
    if(phase=="AutoAcquire"){
        m_busy=false;m_progress=100;
        m_settings.setValue("downloadedVersion",m_jobVersion);
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_status=tr("Update ready to install");emit stateChanged();return;
    }m_settings.remove("jobPath");
    if(phase=="Acquire"){m_settings.setValue("jobPhase","Install");startJob("Install");return;}
    m_busy=false;m_settings.remove("jobVersion");m_settings.remove("jobPhase");m_settings.remove("downloadedVersion");m_progress=100;m_rebootRequired=true;
    m_status=tr("Update installed. Restart the system to finish.");
    const QString version=m_settings.value("notifiedRebootVersion").toString();
    if(version!=m_jobVersion){sendNotification(tr("Update installed"),m_status);m_settings.setValue("notifiedRebootVersion",m_jobVersion);}
    emit stateChanged();
}
void UpdateBackend::releaseSubmission(){
    if(m_submitting)QDBusConnection::sessionBus().unregisterService("ch.spacefun.Tuxupdate.Submission");
    m_submitting=false;
}
void UpdateBackend::setError(const QString&s){
    if(!m_busy){m_guard.end();releaseSubmission();}
    m_errorDetails=s;
    const QString lower=s.toLower();
    if(lower.contains("no space left")||lower.contains("enospc"))
        m_error=tr("There is not enough free storage to download the update. Free some space and try again.");
    else if(lower.contains("not authorized")||lower.contains("access denied")||lower.contains("polkit"))
        m_error=tr("Permission was denied. Check the system update authorization and try again.");
    else if(lower.contains("timed out")||lower.contains("timeout")||lower.contains("network")||lower.contains("connection"))
        m_error=tr("The connection to the update service was interrupted. Check your network connection and try again.");
    else if(lower.contains("structure needs cleaning")||lower.contains("euclean"))
        m_error=tr("The update data is inconsistent. Tuxupdate will not continue automatically; check the system logs before trying again.");
    else
        m_error=tr("The update could not be completed. Your currently installed system remains in place. Try again later or inspect the technical details.");
    m_status=tr("Update could not be completed.");emit stateChanged();
}
void UpdateBackend::reboot(){
    if(!m_rebootRequired)return;auto msg=QDBusMessage::createMethodCall("org.freedesktop.login1","/org/freedesktop/login1","org.freedesktop.login1.Manager","Reboot");
    msg.setArguments({true});m_bus.asyncCall(msg);
}
void UpdateBackend::backgroundJobRemoved(quint64,const QDBusObjectPath &jobPath,int status){
    if(!m_backgroundLoop||jobPath.path()!=m_backgroundJobPath)return;
    m_backgroundJobStatus=status;
    m_backgroundLoop->quit();
}
int UpdateBackend::backgroundCheck(){
    if(!autoCheck())return 0;
    if(m_settings.value("retryPending").toBool()&&!autoRetry()){
        m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);
    }
    const auto last=QDateTime::fromString(m_settings.value("lastCheck").toString(),Qt::ISODate);
    QString version;
    if(last.isValid()&&last.secsTo(QDateTime::currentDateTime())<20*60*60){
        if(!autoDownload())return 0;
        version=m_settings.value("lastAvailableVersion").toString();
        if(version.isEmpty())return 0;
    } else {
        auto check=QDBusMessage::createMethodCall(service,path,iface,"CheckNew");
        const auto result=m_bus.call(check,QDBus::Block,45000);
        if(result.type()!=QDBusMessage::ReplyMessage||result.signature()!="s"||result.arguments().size()!=1)return 1;
        version=result.arguments().first().toString();
        m_settings.setValue("lastCheck",QDateTime::currentDateTime().toString(Qt::ISODate));
        m_settings.setValue("lastAvailableVersion",version);
    }
    if(version.isEmpty())return 0;
    if(!autoDownload()){
        if(m_settings.value("notifiedVersion").toString()!=version){
            sendNotification(tr("System update available"),tr("Version %1 is ready to review. Open Tuxupdate.").arg(version));
            m_settings.setValue("notifiedVersion",version);
        }
        return 0;
    }
    // Also protect an external job discovered on a timer tick.
    auto running=QDBusMessage::createMethodCall(service,manager,managerIface,"ListJobs");
    const auto snapshot=m_bus.call(running,QDBus::Block,10000);
    if(snapshot.signature()!="a(tsuo)")return 1;
    const auto queue=snapshot.arguments().first().value<QDBusArgument>();
    queue.beginArray();
    bool existing=false;
    while(!queue.atEnd()){
        quint64 id;QString type;quint32 percent;QDBusObjectPath object;
        queue.beginStructure();queue>>id>>type>>percent>>object;queue.endStructure();
        existing |= type=="acquire"||type=="install"||type=="update";
    }
    queue.endArray();
    if(existing){
        if(!protect()){sendNotification(tr("Automatic download failed"),m_error);return 1;}
        return 0;
    }
    if(!networkAllowsAutomaticDownload())return 0;
    if(m_settings.value("downloadedVersion").toString()==version){m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);return 0;}
    // The background process exits on return, releasing this bus name.
    if(!QDBusConnection::sessionBus().registerService("ch.spacefun.Tuxupdate.Submission"))return 0;
    SleepGuard guard;
    if(!guard.begin()){
        sendNotification(tr("Automatic download failed"),tr("Could not prevent sleep during the update."));
        qWarning()<<tr("Could not prevent sleep during the update.");
        return 1;
    }
    auto list=QDBusMessage::createMethodCall(service,manager,managerIface,"ListJobs");
    const auto jobs=m_bus.call(list,QDBus::Block,10000);
    if(jobs.type()==QDBusMessage::ErrorMessage)return 1;
    if(!jobs.arguments().isEmpty()){
        const QDBusArgument array=jobs.arguments().first().value<QDBusArgument>();
        array.beginArray();
        while(!array.atEnd()){
            quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
            array.beginStructure();array>>id>>type>>percent>>object;array.endStructure();
            if(type=="acquire"||type=="install"||type=="update")return 0;
        }
        array.endArray();
    }
    m_bus.connect(service,manager,managerIface,"JobRemoved",this,SLOT(backgroundJobRemoved(quint64,QDBusObjectPath,int)));
    auto acquire=QDBusMessage::createMethodCall(service,path,iface,"Acquire");
    acquire.setArguments({version,QVariant::fromValue(quint64(0))});
    const auto started=m_bus.call(acquire,QDBus::Block,30000);
    if(started.type()==QDBusMessage::ErrorMessage||started.arguments().size()<3)return 1;
    m_backgroundJobPath=started.arguments().at(2).value<QDBusObjectPath>().path();
    m_settings.setValue("jobPath",m_backgroundJobPath);
    m_settings.setValue("jobVersion",version);
    m_settings.setValue("jobPhase","AutoAcquire");
    m_settings.sync();
    m_backgroundJobStatus=-1;
    QEventLoop loop;m_backgroundLoop=&loop;
    int failures=0;
    bool unknown=false;
    QTimer watchdog;
    connect(&watchdog,&QTimer::timeout,&loop,[&]{
        const auto reply=m_bus.call(list,QDBus::Block,5000);
        if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="a(tsuo)"){
            if(++failures>=4){unknown=true;loop.quit();}
            return;
        }
        const auto a=reply.arguments().first().value<QDBusArgument>();
        a.beginArray();
        bool found=false;
        while(!a.atEnd()){
            quint64 id;QString type;quint32 percent;QDBusObjectPath object;
            a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
            found |= object.path()==m_backgroundJobPath;
        }
        a.endArray();
        if(found)failures=0;
        else if(++failures>=4){unknown=true;loop.quit();}
    });
    watchdog.start(15000);
    loop.exec();
    m_bus.disconnect(service,manager,managerIface,"JobRemoved",this,SLOT(backgroundJobRemoved(quint64,QDBusObjectPath,int)));
    m_backgroundLoop=nullptr;
    if(unknown){
        qWarning()<<"Tuxupdate lost job status; preserving job for reconciliation";
        return 1;
    }
    if(m_backgroundJobStatus!=0){
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        QString vacuumError;
        if(!vacuumIncomplete(&vacuumError)){
            m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);
            sendNotification(tr("Download cleanup failed"),tr("The incomplete download could not be cleaned up. No retry will be started. Check update authorization or system logs."));
            qWarning()<<"Tuxupdate Vacuum failed:"<<vacuumError;
            return 1;
        }
        if(autoRetry()){
            const bool wasRetry=m_settings.value("retryPending").toBool();
            const int retriesDone=m_settings.value("retryCount",0).toInt()+(wasRetry?1:0);
            if(retriesDone<3){
                m_settings.setValue("retryPending",true);
                m_settings.setValue("retryCount",retriesDone);
                m_settings.sync();
                applyRetryTimer(true);
                sendNotification(tr("Download interrupted"),tr("The download failed. Tuxupdate will retry automatically when the permitted network is available."));
                return 1;
            }
        }
        m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);
        sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
        return 1;
    }
    m_settings.setValue("downloadedVersion",version);
    m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
    m_settings.remove("retryPending");m_settings.remove("retryCount");applyRetryTimer(false);
    sendNotification(tr("Update ready to install"),tr("Version %1 has been downloaded and verified. Open Tuxupdate to install it.").arg(version));
    return 0;
}

