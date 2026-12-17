#include "updatebackend.h"
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusInterface>
#include <QDBusServiceWatcher>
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
        applyTimerState(); checkPendingReboot(); loadJob();
        // Observe new jobs without repeatedly waking or keeping sysupdated alive.
        auto *watcher=new QDBusServiceWatcher(service,m_bus,QDBusServiceWatcher::WatchForRegistration,this);
        connect(watcher,&QDBusServiceWatcher::serviceRegistered,this,[this](const QString &){observeJobs();});
        m_bus.connect(service,QString(),"org.freedesktop.DBus.Properties","PropertiesChanged",this,
                      SLOT(observedPropertiesChanged(QString,QVariantMap,QStringList)));
        m_backgroundStatePoll.setInterval(2000);
        connect(&m_backgroundStatePoll,&QTimer::timeout,this,&UpdateBackend::syncBackgroundState);
        m_backgroundStatePoll.start();
    }
}
void UpdateBackend::call(const QString &object,const QString &interface,const QString &method,
                         const QList<QVariant> &args,ReplyHandler done) {
    auto msg=QDBusMessage::createMethodCall(service,object,interface,method);
    msg.setArguments(args);
    // Never trigger a password prompt; authorization belongs to the OS policy.
    msg.setInteractiveAuthorizationAllowed(false);
    auto *w=new QDBusPendingCallWatcher(m_bus.asyncCall(msg,45000),this);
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
    call(path,iface,"GetVersion",{},[this](const QDBusMessage&r){
        if(r.type()==QDBusMessage::ErrorMessage||r.arguments().isEmpty())return;
        const QString installed=r.arguments().first().toString();
        if(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion){
            m_rebootRequired=true;m_status=tr("An installed update is waiting for a restart.");
            if(m_settings.value("notifiedRebootVersion").toString()!=installed){
                sendNotification(tr("Restart required"),tr("The update is installed. Restart the system to use the new version."));
                m_settings.setValue("notifiedRebootVersion",installed);
            }
            emit stateChanged();
        }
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
    if(!enabled)m_settings.setValue("autoDownload",false);
    applyTimerState();emit stateChanged();
}
void UpdateBackend::setAutoDownload(bool enabled){
    const bool active=autoCheck()&&enabled;
    m_settings.setValue("autoDownload",active);
    if(active){
        m_settings.remove("lastCheck");
        QProcess::startDetached(QCoreApplication::applicationFilePath(),{"--background-check"});
    }
    emit stateChanged();
}
void UpdateBackend::setDownloadOnMobile(bool enabled){
    m_settings.setValue("downloadOnMobile",enabled);emit stateChanged();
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
void UpdateBackend::refresh() {
    if(m_busy)return; m_error.clear();m_status=tr("Checking for updates…");emit stateChanged();
    call(path,iface,"CheckNew",{},[this](const QDBusMessage&r){
        if(r.type()==QDBusMessage::ErrorMessage||r.arguments().isEmpty()){setError(r.errorMessage().isEmpty()?tr("System update service unavailable."):r.errorMessage());return;}
        m_availableVersion=r.arguments().first().toString();
        const auto now=QDateTime::currentDateTime();
        m_lastCheck=QLocale().toString(now,QLocale::ShortFormat);
        m_settings.setValue("lastCheck",now.toString(Qt::ISODate));
        m_settings.setValue("lastAvailableVersion",m_availableVersion);
        if(m_availableVersion.isEmpty()){m_status=tr("The system is up to date.");m_releaseNotes.clear();emit stateChanged();return;}
        m_status=tr("A new version is available.");
        call(path,iface,"Describe",{m_availableVersion,QVariant::fromValue(quint64(0))},[this](const QDBusMessage&d){
            if(d.type()==QDBusMessage::ErrorMessage||d.arguments().isEmpty()){setError(d.errorMessage());return;}
            const auto j=QJsonDocument::fromJson(d.arguments().first().toString().toUtf8()).object();
            const auto urls=j.value("changelogUrls").toArray();
            if(!urls.isEmpty()){QUrl u(urls.first().toString());if(u.isValid()&&(u.scheme()=="https"||u.scheme()=="http"))m_releaseNotes=tr("Release notes: %1").arg(u.toString());}
            emit stateChanged();
        }); emit stateChanged();
    });
}
void UpdateBackend::installUpdate(){
    if(m_busy||m_availableVersion.isEmpty())return;
    QString reason;if(!batterySafe(&reason)){setError(reason);return;}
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
                    m_status=jobStatus(type);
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
        if(reply.type()==QDBusMessage::ErrorMessage){m_busy=false;setError(reply.errorMessage());return;}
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
                    // Observers never take ownership of another process's settings or job.
                    Q_UNUSED(ours);
                    m_phase="external-"+type;
                    m_status=jobStatus(type);
                    break;
                }
            }
            a.endArray();
        }
        if(found){
            m_busy=true;
            m_poll.start();pollJob();emit stateChanged();return;
        }
        if(savedPath.isEmpty()){m_busy=false;syncBackgroundState();emit stateChanged();refresh();return;}
        // A missing job is not proof of a verified download.
        call(path,iface,"GetVersion",{},[this](const QDBusMessage &version){
            const QString installed=version.type()==QDBusMessage::ErrorMessage||version.arguments().isEmpty()?QString():version.arguments().first().toString();
            m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
            if(installed==m_jobVersion||(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion)){
                m_rebootRequired=true;m_progress=100;m_status=tr("Update installed. Restart the system to finish.");
                sendNotification(tr("Restart required"),m_status);
            } else {m_status=tr("The previous update job is no longer active.");}
            m_jobPath.clear();m_busy=false;emit stateChanged();
        });
    });
}
QString UpdateBackend::jobStatus(const QString &type) const {
    if(type=="acquire")return tr("Downloading and verifying update…");
    if(type=="install")return tr("Installing update…");
    return tr("An update is still running.");
}
void UpdateBackend::observedPropertiesChanged(const QString &interface,const QVariantMap &,const QStringList &) {
    if(interface=="org.freedesktop.sysupdate1.Job")observeJobs();
}
void UpdateBackend::observeJobs(){
    if(m_busy||m_observePending)return;
    m_observePending=true;
    auto msg=QDBusMessage::createMethodCall(service,manager,managerIface,"ListJobs");
    msg.setAutoStartService(false);
    auto *watcher=new QDBusPendingCallWatcher(m_bus.asyncCall(msg,5000),this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher](){
        const auto reply=watcher->reply();watcher->deleteLater();m_observePending=false;
        if(m_busy||reply.signature()!="a(tsuo)")return;
        const auto jobs=reply.arguments().first().value<QDBusArgument>();
        jobs.beginArray();
        while(!jobs.atEnd()){
            quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
            jobs.beginStructure();jobs>>id>>type>>percent>>object;jobs.endStructure();
            if(m_busy||(type!="acquire"&&type!="install"&&type!="update"))continue;
            m_jobPath=object.path();m_phase="external-"+type;
            m_progress=qBound(0,int(percent),100);m_busy=true;
            m_status=jobStatus(type);m_error.clear();
            // The initiating client or the OS owns the sleep guard.
            // Never make displaying a running job dependent on acquiring another lock.
            m_poll.start();emit stateChanged();
        }
        jobs.endArray();
    });
}
void UpdateBackend::syncBackgroundState(){
    m_settings.sync();
    const auto downloaded=m_settings.value("downloadedVersion").toString();
    const auto candidate=m_settings.value("lastAvailableVersion").toString();
    const auto last=QDateTime::fromString(m_settings.value("lastCheck").toString(),Qt::ISODate);
    const auto lastText=last.isValid()?QLocale().toString(last,QLocale::ShortFormat):QString();
    bool changed=downloaded!=m_seenDownloadedVersion||lastText!=m_lastCheck;
    m_seenDownloadedVersion=downloaded;m_lastCheck=lastText;
    if(!m_busy){
        const auto available=!candidate.isEmpty()&&candidate>m_installedVersion?candidate:QString();
        if(available!=m_availableVersion){m_availableVersion=available;changed=true;}
        if(downloadReady()&&!m_rebootRequired&&changed)m_status=tr("Update ready to install");
        // Tuxupdate backgrounds persist a job path at submission, so detect it even
        // before the first progress signal. Do not activate sysupdated if it exited.
        const auto backgroundPath=m_settings.value("jobPath").toString();
        if(backgroundPath!=m_seenBackgroundJobPath){
            m_seenBackgroundJobPath=backgroundPath;
            if(!backgroundPath.isEmpty())observeJobs();
        }
    }
    if(changed)emit stateChanged();
}
void UpdateBackend::pollJob(){
    if(m_jobPath.isEmpty()||m_pollPending)return;
    m_pollPending=true;
    const auto current=m_jobPath;
    call(manager,managerIface,"ListJobs",{},[this,current](const QDBusMessage &r){
        m_pollPending=false;
        if(current!=m_jobPath||r.signature()!="a(tsuo)")return;
        const auto a=r.arguments().first().value<QDBusArgument>();
        a.beginArray();
        bool found=false;
        while(!a.atEnd()){
            quint64 id;QString type;quint32 percent;QDBusObjectPath object;
            a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
            if(object.path()==current){found=true;m_progress=qBound(0,int(percent),100);}
        }
        a.endArray();
        if(found)emit stateChanged();
        else finishJob(0,QDBusObjectPath(current),-1);
    });
}
void UpdateBackend::finishJob(quint64,const QDBusObjectPath &object,int status){
    if(object.path()!=m_jobPath||m_backgroundLoop)return;
    m_poll.stop();
    const auto phase=m_phase;
    if(status!=0||phase!="Acquire"){m_guard.end();releaseSubmission();}
    if(phase.startsWith("external-")){
        m_busy=false;m_jobPath.clear();
        m_status=tr("The previous update job is no longer active.");
        syncBackgroundState();checkPendingReboot();emit stateChanged();return;
    }
    if(status!=0){m_busy=false;m_jobPath.clear();m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");setError(tr("Update failed (status %1).").arg(status));return;}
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
void UpdateBackend::setError(const QString&s){if(!m_busy){m_guard.end();releaseSubmission();}m_error=s; if(s.contains("interactive authentication", Qt::CaseInsensitive)){qWarning()<<s;m_error=tr("The system did not authorize this update. Use a locally signed-in administrator account.");}m_status=tr("Update could not be completed.");emit stateChanged();}
void UpdateBackend::reboot(){
    if(!m_rebootRequired)return;auto msg=QDBusMessage::createMethodCall("org.freedesktop.login1","/org/freedesktop/login1","org.freedesktop.login1.Manager","Reboot");
    msg.setArguments({true});msg.setInteractiveAuthorizationAllowed(false);m_bus.asyncCall(msg);
}
void UpdateBackend::backgroundJobRemoved(quint64,const QDBusObjectPath &jobPath,int status){
    if(!m_backgroundLoop||jobPath.path()!=m_backgroundJobPath)return;
    m_backgroundJobStatus=status;
    m_backgroundLoop->quit();
}
int UpdateBackend::backgroundCheck(){
    if(!autoCheck())return 0;
    const auto last=QDateTime::fromString(m_settings.value("lastCheck").toString(),Qt::ISODate);
    QString version;
    if(last.isValid()&&last.secsTo(QDateTime::currentDateTime())<20*60*60){
        if(!autoDownload())return 0;
        version=m_settings.value("lastAvailableVersion").toString();
        if(version.isEmpty())return 0;
    } else {
        auto check=QDBusMessage::createMethodCall(service,path,iface,"CheckNew");
        const auto result=m_bus.call(check,QDBus::Block,45000);
        if(result.type()==QDBusMessage::ErrorMessage||result.arguments().isEmpty())return 1;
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
    if(m_settings.value("downloadedVersion").toString()==version)return 0;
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
    // systemd authorizes automatic acquisition of the latest version separately from
    // explicitly selecting a potentially older version. Never request interactive auth here.
    acquire.setArguments({QString(),QVariant::fromValue(quint64(0))});
    const auto started=m_bus.call(acquire,QDBus::Block,30000);
    if(started.type()==QDBusMessage::ErrorMessage||started.arguments().size()<3){
        qWarning()<<started.errorName()<<started.errorMessage();
        sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
        return 1;
    }
    const QString acquiredVersion=started.arguments().at(0).toString();
    m_backgroundJobPath=started.arguments().at(2).value<QDBusObjectPath>().path();
    m_settings.setValue("jobPath",m_backgroundJobPath);
    m_settings.setValue("jobVersion",acquiredVersion);
    m_settings.setValue("jobPhase","AutoAcquire");
    m_settings.sync();
    m_backgroundJobStatus=-1;
    QEventLoop loop;m_backgroundLoop=&loop;
    QTimer watchdog;
    connect(&watchdog,&QTimer::timeout,&loop,[&]{
        const auto reply=m_bus.call(list,QDBus::Block,5000);
        if(reply.signature()!="a(tsuo)")return;
        const auto a=reply.arguments().first().value<QDBusArgument>();
        a.beginArray();
        bool found=false;
        while(!a.atEnd()){
            quint64 id;QString type;quint32 percent;QDBusObjectPath object;
            a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
            found |= object.path()==m_backgroundJobPath;
        }
        a.endArray();
        if(!found)loop.quit();
    });
    watchdog.start(15000);
    loop.exec();
    m_bus.disconnect(service,manager,managerIface,"JobRemoved",this,SLOT(backgroundJobRemoved(quint64,QDBusObjectPath,int)));
    m_backgroundLoop=nullptr;
    if(m_backgroundJobStatus!=0||acquiredVersion.isEmpty()){
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
        return 1;
    }
    // The channel may have advanced since CheckNew. Record only the version actually
    // acquired and verified by sysupdated, never the earlier cached candidate.
    m_settings.setValue("downloadedVersion",acquiredVersion);
    m_settings.setValue("lastAvailableVersion",acquiredVersion);
    m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
    sendNotification(tr("Update ready to install"),tr("Version %1 has been downloaded and verified. Open Tuxupdate to install it.").arg(acquiredVersion));
    return 0;
}
