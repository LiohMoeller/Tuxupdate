#include "updatebackend.h"
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusInterface>
#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <memory>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>
#include <QProcess>
#include <QCoreApplication>
#include <cerrno>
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
        applyTimerState(); loadJob();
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
void UpdateBackend::sendNotification(const QString &title,const QString &body,std::function<void(bool)> done){
    if(!notificationsEnabled()){if(done)done(false);return;}
    auto notify=QDBusMessage::createMethodCall("org.freedesktop.Notifications","/org/freedesktop/Notifications","org.freedesktop.Notifications","Notify");
    notify.setArguments({"Tuxupdate",uint(0),"system-software-update",title,body,QStringList{},QVariantMap{{"urgency",uint(1)},{"desktop-entry","ch.spacefun.tuxupdate"}},int(0)});
    auto pending=QDBusConnection::sessionBus().asyncCall(notify,done?5000:-1);
    if(!done)return;
    auto *watcher=new QDBusPendingCallWatcher(pending,this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[watcher,done]{
        const auto reply=watcher->reply();watcher->deleteLater();
        done(reply.type()==QDBusMessage::ReplyMessage&&reply.signature()=="u");
    });
}
UpdateBackend::~UpdateBackend(){
    if(!m_visibleRestartService.isEmpty())
        QDBusConnection::sessionBus().unregisterService(m_visibleRestartService);
}
QString UpdateBackend::visibleRestartService(const QString &version){
    // OTA versions are UTC timestamps. Only a verified exact version is
    // advertised, never a generic "window exists" or an acquired candidate.
    static const QRegularExpression timestamp(QStringLiteral("^[0-9]{14}$"));
    if(!timestamp.match(version).hasMatch())return {};
    return QStringLiteral("ch.spacefun.Tuxupdate.RestartVisible.v")+version;
}
void UpdateBackend::syncVisibleRestart(){
    const QString desired=(m_foregroundStatusVisible&&m_rebootRequired)
            ?visibleRestartService(m_rebootVersion):QString();
    if(desired==m_visibleRestartService)return;
    auto session=QDBusConnection::sessionBus();
    if(!m_visibleRestartService.isEmpty()){
        session.unregisterService(m_visibleRestartService);
        m_visibleRestartService.clear();
    }
    if(!desired.isEmpty()&&session.registerService(desired))m_visibleRestartService=desired;
}
bool UpdateBackend::restartVisibleElsewhere(const QString &version) const {
    const auto name=visibleRestartService(version);
    if(name.isEmpty())return false;
    auto session=QDBusConnection::sessionBus();
    if(!session.interface())return false;
    const QDBusReply<bool> reply=session.interface()->isServiceRegistered(name);
    return reply.isValid()&&reply.value();
}
void UpdateBackend::setForegroundStatusVisible(bool visible){
    if(m_foregroundStatusVisible==visible)return;
    m_foregroundStatusVisible=visible;
    syncVisibleRestart();
    emit foregroundStatusVisibleChanged();
}
bool UpdateBackend::keepAliveForCompletion() const {
    // When the user closes the window during an accepted installation, keep
    // observing its real job and final signed local state until the result is
    // known. Do not keep an idle UI process running or change download timers.
    return m_pendingRebootChecks>0 ||
           (m_busy&&(m_submitting||m_phase=="Install"||
                     m_phase=="external-install"||m_phase=="external-update"));
}
void UpdateBackend::announceRestart(const QString &version,std::function<void()> done){
    if(!m_rebootRequired||m_rebootVersion!=version){done();return;}
    // Two instances can briefly observe the same finished job after reopening
    // the UI. Serialize the existing per-version announcement record.
    auto lock=std::make_shared<QLockFile>(m_settings.fileName()+".restart-notice");
    QDir().mkpath(QFileInfo(m_settings.fileName()).absolutePath());
    if(!lock->tryLock(0)&&lock->error()==QLockFile::LockFailedError){done();return;}
    m_settings.sync();
    if(m_settings.value("notifiedRebootVersion").toString()==version){done();return;}
    const auto remember=[this,version]{
        m_settings.setValue("notifiedRebootVersion",version);
        m_settings.sync();
    };
    // An active visible Updates page already displays the actual restart
    // state. Treat that as communicated; do not emit a redundant banner.
    // A hidden observer from a previously closed window must not win the
    // race against a reopened foreground window presenting this same version.
    syncVisibleRestart();
    if(m_foregroundStatusVisible||restartVisibleElsewhere(version)||!notificationsEnabled()){
        remember();done();return;
    }
    // Keep a closed window's observer alive until the notification service
    // has accepted the message. A failed delivery is not a notification.
    sendNotification(tr("Restart required"),tr("The update is installed. Restart the system to use the new version."),
                     [remember,lock,done](bool delivered){if(delivered)remember();done();});
}
// systemd's GetVersion returns the newest local set, including acquired and
// incomplete sets. Only Describe is authoritative about installation state.
static constexpr quint64 offlineDescribe=1; // SD_SYSUPDATE_OFFLINE
UpdateBackend::VersionState UpdateBackend::describeState(const QDBusMessage &reply,const QString &expected){
    if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="s"||reply.arguments().size()!=1)
        return VersionState::Unknown;
    const auto doc=QJsonDocument::fromJson(reply.arguments().first().toString().toUtf8());
    if(!doc.isObject())return VersionState::Unknown;
    const auto j=doc.object();
    if(j.value("version").toString()!=expected||expected.isEmpty())return VersionState::Unknown;
    for(const auto key:{"installed","partial","pending","incomplete","obsolete","protected"})
        if(!j.value(key).isBool())return VersionState::Unknown;
    if(j.value("incomplete").toBool()||j.value("obsolete").toBool())return VersionState::Unknown;
    if(j.value("partial").toBool())
        return j.value("installed").toBool()&&!j.value("protected").toBool()?VersionState::Partial:VersionState::Unknown;
    if(j.value("pending").toBool())
        return j.value("installed").toBool()?VersionState::Pending:VersionState::Unknown;
    if(j.value("installed").toBool())return VersionState::Installed;
    return j.value("available").toBool()?VersionState::Available:VersionState::Unknown;
}
bool UpdateBackend::jobsIdle(const QDBusMessage &reply){
    if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="a(tsuo)"||reply.arguments().size()!=1)return false;
    const auto jobs=reply.arguments().first().value<QDBusArgument>();
    jobs.beginArray();bool idle=true;
    while(!jobs.atEnd()){
        quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
        jobs.beginStructure();jobs>>id>>type>>percent>>object;jobs.endStructure();
        if(type=="acquire"||type=="install"||type=="update"||type=="vacuum")idle=false;
    }
    jobs.endArray();return idle;
}
void UpdateBackend::describeLocal(const QString &version,std::function<void(VersionState)> done){
    call(path,iface,"Describe",{version,QVariant::fromValue(offlineDescribe)},[version,done](const QDBusMessage &r){done(describeState(r,version));});
}
void UpdateBackend::checkPendingReboot(std::function<void()> done){
    ++m_pendingRebootChecks;
    const auto finish=[this,done](bool installed,const QString &version={}){
        m_rebootRequired=installed;
        m_rebootVersion=installed?version:QString();
        if(installed){
            m_busy=false;m_progress=100;
            m_status=tr("An installed update is waiting for a restart.");
        }
        // Publish the authoritative state before deciding how to announce it.
        emit stateChanged();
        syncVisibleRestart();
        const auto complete=[this,done]{
            --m_pendingRebootChecks;
            if(done)done();
            emit stateChanged();
        };
        if(!installed){complete();return;}
        // Allow the compositor focus transition and the newly rendered
        // restart page (including another UI instance) to settle. This is
        // bounded: a genuinely background/closed app still gets its notice.
        QTimer::singleShot(800,this,[this,version,complete]{announceRestart(version,complete);});
    };
    call(manager,managerIface,"ListJobs",{},[this,finish](const QDBusMessage &jobs){
        if(!jobsIdle(jobs)){finish(false);return;}
        call(path,iface,"GetVersion",{},[this,finish](const QDBusMessage&r){
            if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="s"||r.arguments().size()!=1){finish(false);return;}
            const QString version=r.arguments().first().toString();
            if(version.isEmpty()||m_installedVersion.isEmpty()||version<=m_installedVersion){finish(false);return;}
            describeLocal(version,[this,finish,version](VersionState state){
                if(state!=VersionState::Installed){finish(false);return;}
                // Check again after asynchronous Describe, never announce a
                // restart while another client is acquiring/installing/vacuuming.
                call(manager,managerIface,"ListJobs",{},[finish,version](const QDBusMessage &r){finish(jobsIdle(r),version);});
            });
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
    if(!enabled){m_settings.setValue("autoDownload",false);clearDownloadRetry();}
    applyTimerState();emit stateChanged();
}
void UpdateBackend::setAutoDownload(bool enabled){
    const bool active=autoCheck()&&enabled;
    m_settings.setValue("autoDownload",active);
    if(!active){clearDownloadRetry();}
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
        clearDownloadRetry();
    }
    emit stateChanged();
}
// JobRemoved returns a negative errno or an opaque positive exit code.
// A positive exit code (or generic I/O error) cannot safely distinguish
// network failures from disk, signature or checksum failures.
int UpdateBackend::retryDelay(int completed){
    constexpr int delays[]={5,10,20,40,60};
    return completed>=0&&completed<5 ? delays[completed] : 0;
}
bool UpdateBackend::retryableDownloadFailure(int status){
    switch(status){
    case -ECONNRESET: case -ECONNREFUSED: case -ECONNABORTED:
    case -ETIMEDOUT: case -ENETDOWN: case -ENETUNREACH: case -EHOSTUNREACH:
    case -EPIPE: return true;
    default: return false;
    }
}
void UpdateBackend::clearDownloadRetry(){
    const bool pending=m_settings.value("retryPending").toBool();
    m_settings.remove("retryPending");m_settings.remove("retryCount");m_settings.remove("retryVersion");m_settings.remove("retryWaitSince");
    m_settings.sync();
    if(pending)applyRetryTimer(false);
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
    if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="uu"||reply.arguments().size()!=2){
        if(error)*error=reply.errorMessage().isEmpty()?tr("System update service unavailable."):reply.errorMessage();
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
        // Default routes can appear before activation finishes. Never start
        // an automatic download on an activating/deactivating connection.
        if(property(object,"org.freedesktop.NetworkManager.Connection.Active","State").toUInt()!=2)continue;
        const auto defaultRoute=property(object,"org.freedesktop.NetworkManager.Connection.Active","Default");
        if(!defaultRoute.toBool() &&
           !property(object,"org.freedesktop.NetworkManager.Connection.Active","Default6").toBool())continue;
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
        beginCheck(false);
}
void UpdateBackend::refresh() {
    beginCheck(true);
}
void UpdateBackend::beginCheck(bool manual) {
    if(m_busy||m_checking||m_rebootRequired)return;
    m_checking=true;m_checkSucceeded=false;m_checkFailed=false;m_offline=false;
    m_error.clear();m_errorDetails.clear();m_availableVersion.clear();m_verifiedDownloadVersion.clear();m_releaseNotes.clear();
    m_checkRetries=0;
    m_status=tr("Checking for updates…");emit stateChanged();
    probeNetwork(manual);
}
int UpdateBackend::checkRetryDelay(int completed) {
    constexpr int delays[]={1000,2000,4000,8000};
    return completed>=0&&completed<4?delays[completed]:0;
}
bool UpdateBackend::retryCheck() {
    const int delay=checkRetryDelay(m_checkRetries);
    if(!delay||!m_checking||m_rebootRequired)return false;
    ++m_checkRetries;
    // Keep the original search in progress. Never overlap calls or start
    // a new search just because NetworkManager changed state meanwhile.
    QTimer::singleShot(delay,this,[this]{
        if(!m_checking)return;
        if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
        probeNetwork(true);
    });
    return true;
}
void UpdateBackend::checkNew() {
    call(path,iface,"CheckNew",{},[this](const QDBusMessage&r){
        if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
        if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="s"||r.arguments().size()!=1){
            // A reconnect may precede recovery of the update transport.
            // Retry only the read-only search, never an unverified download.
            // EPROTO can also be genuine: expose the final failure after a
            // bounded shared retry budget and keep authentication errors visible.
            const bool protocolError=r.type()==QDBusMessage::ErrorMessage &&
                (r.errorMessage().trimmed().compare("Protocol error",Qt::CaseInsensitive)==0 ||
                 r.errorName()=="System.Error.EPROTO");
            if(protocolError&&retryCheck())return;
            setCheckError(m_networkState==10||m_networkState==20,
                          r.errorMessage().isEmpty()?tr("System update service unavailable."):r.errorMessage());
            return;
        }
        const QString candidate=r.arguments().first().toString();
        const bool alreadyInstalled=!candidate.isEmpty()&&candidate==m_installedVersion;
        m_availableVersion=alreadyInstalled?QString():candidate;
        const auto complete=[this]{
            m_checking=false;
            if(m_rebootRequired){emit stateChanged();return;}
            m_checkSucceeded=true;
            const auto now=QDateTime::currentDateTime();
            m_lastCheck=QLocale().toString(now,QLocale::ShortFormat);
            m_settings.setValue("lastCheck",now.toString(Qt::ISODate));
            m_settings.setValue("lastAvailableVersion",m_availableVersion);
            m_status=m_availableVersion.isEmpty()?tr("The system is up to date."):tr("A new version is available.");
            emit stateChanged();
        };
        if(alreadyInstalled)
            qWarning()<<"Tuxupdate: systemd-sysupdated returned the already installed version"
                      <<candidate<<"; no download will be offered. Check sysupdate transfer detection.";
        if(m_availableVersion.isEmpty()){complete();return;}
        const QString version=m_availableVersion;
        // CheckNew and the optional Describe are one search. Keep the
        // in-flight guard until the actual Describe reply (or D-Bus error /
        // timeout), so another click cannot race the same version's state.
        call(path,iface,"Describe",{version,QVariant::fromValue(quint64(0))},[this,version,complete](const QDBusMessage&d){
            if(!m_checking||m_availableVersion!=version)return;
            if(!m_rebootRequired&&d.type()!=QDBusMessage::ErrorMessage&&!d.arguments().isEmpty()){
                const auto j=QJsonDocument::fromJson(d.arguments().first().toString().toUtf8()).object();
                if(describeState(d,version)==VersionState::Pending){
                    m_verifiedDownloadVersion=version;
                    m_settings.setValue("downloadedVersion",version);
                } else if(m_settings.value("downloadedVersion").toString()==version){
                    m_settings.remove("downloadedVersion");
                    m_verifiedDownloadVersion.clear();
                }
                const auto urls=j.value("changelogUrls").toArray();
                if(!urls.isEmpty()){QUrl u(urls.first().toString());if(u.isValid()&&(u.scheme()=="https"||u.scheme()=="http"))m_releaseNotes=tr("Release notes: %1").arg(u.toString());}
            }
            // Release notes are optional; a failed Describe cannot negate
            // the successful CheckNew, but it must release the search guard.
            complete();
        });
    });
}
void UpdateBackend::probeNetwork(bool active) {
    // An explicit click requests a fresh connectivity check rather than just
    // reading the last known state. Never enable connectivity checks or add an
    // external endpoint: NM uses its own configured policy. If unavailable,
    // fall back to the State property and the real update service.
    const QString nm="org.freedesktop.NetworkManager";
    const QString nmPath="/org/freedesktop/NetworkManager";
    const auto readState=[this,nm,nmPath](uint connectivity){
        auto msg=QDBusMessage::createMethodCall(nm,nmPath,"org.freedesktop.DBus.Properties","Get");
        msg.setArguments({nm,"State"});
        auto *watcher=new QDBusPendingCallWatcher(m_bus.asyncCall(msg,3000),this);
        connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,connectivity]{
            const auto reply=watcher->reply();watcher->deleteLater();
            const uint state=reply.type()==QDBusMessage::ReplyMessage&&!reply.arguments().isEmpty()
                ? reply.arguments().first().value<QDBusVariant>().variant().toUInt() : 0;
            if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
            // A fresh FULL connectivity result can precede the State update.
            m_networkState=connectivity==4 ? 70 : state;
            if(m_networkState==10||m_networkState==20){setCheckError(true);return;}
            // CONNECTING means DHCP/routing may not be available yet. Wait
            // before asking the update service; share the same bounded budget
            // with transport retries. If NM never settles, report offline.
            if(m_networkState==40){
                if(retryCheck())return;
                setCheckError(true);return;
            }
            checkNew();
        });
    };
    if(!active){readState(0);return;}
    auto msg=QDBusMessage::createMethodCall(nm,nmPath,nm,"CheckConnectivity");
    auto *watcher=new QDBusPendingCallWatcher(m_bus.asyncCall(msg,5000),this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,readState]{
        const auto reply=watcher->reply();watcher->deleteLater();
        if(m_rebootRequired){m_checking=false;emit stateChanged();return;}
        const uint connectivity=reply.type()==QDBusMessage::ReplyMessage&&reply.signature()=="u"&&reply.arguments().size()==1
            ? reply.arguments().first().toUInt() : 0;
        readState(connectivity);
    });
}
void UpdateBackend::installUpdate(){
    if(m_busy||m_checking||!m_checkSucceeded||m_rebootRequired||m_availableVersion.isEmpty())return;
    QString reason;if(!batterySafe(&reason)){setError(reason);return;}
    m_recoveryAttempted=false;
    m_downloadRetries=0;m_retryNetworkWaits=0;
    clearDownloadRetry();
    m_jobVersion=m_availableVersion;
    // Never submit Install using only the saved downloadedVersion.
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
        if(jobs.type()!=QDBusMessage::ReplyMessage||jobs.signature()!="a(tsuo)"||jobs.arguments().size()!=1){m_busy=false;setError(jobs.errorMessage().isEmpty()?tr("System update service unavailable."):jobs.errorMessage());return;}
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
        if(!jobsIdle(jobs)){m_busy=false;setError(tr("A system update is already running."));return;}
        if (!protect()) return;
        prepareJob(method);
    });
}
void UpdateBackend::prepareJob(const QString &method){
    const QString version=m_jobVersion;
    describeLocal(version,[this,method,version](VersionState state){
        if(m_jobVersion!=version||version.isEmpty()||m_installedVersion.isEmpty()||version<=m_installedVersion){
            m_busy=false;setError(tr("Could not start update."));return;
        }
        if(state==VersionState::Partial){recoverPartial(version);return;}
        if(state==VersionState::Installed){
            m_busy=false;m_guard.end();releaseSubmission();checkPendingReboot();return;
        }
        if(state==VersionState::Pending){submitJob("Install");return;}
        // A successful Acquire must actually produce a pending installation;
        // do not repeatedly acquire or install an unverified saved download.
        if(method=="Install"){m_busy=false;setError(tr("Could not start update."));return;}
        m_settings.remove("downloadedVersion");m_verifiedDownloadVersion.clear();
        submitJob("Acquire");
    });
}
void UpdateBackend::recoverPartial(const QString &version){
    if(m_recoveryAttempted||version!=m_jobVersion||m_installedVersion.isEmpty()||version<=m_installedVersion){
        m_busy=false;setError(QStringLiteral("EUCLEAN"));return;
    }
    // Confirm the same candidate and fresh partial state before global
    // Vacuum. Keep the submission lock and sleep guard through the retry.
    call(path,iface,"CheckNew",{},[this,version](const QDBusMessage &candidate){
        if(candidate.type()!=QDBusMessage::ReplyMessage||candidate.signature()!="s"||
           candidate.arguments().size()!=1||candidate.arguments().first().toString()!=version||
           m_jobVersion!=version){
            m_busy=false;setError(tr("Could not start update."));return;
        }
        describeLocal(version,[this,version](VersionState state){
            if(state!=VersionState::Partial){m_busy=false;setError(QStringLiteral("EUCLEAN"));return;}
            call(manager,managerIface,"ListJobs",{},[this,version](const QDBusMessage &jobs){
                if(!jobsIdle(jobs)){m_busy=false;setError(tr("A system update is already running."));return;}
                m_recoveryAttempted=true;
                m_settings.remove("downloadedVersion");m_verifiedDownloadVersion.clear();
                m_status=tr("Cleaning up incomplete update…");emit stateChanged();
                call(path,iface,"Vacuum",{},[this,version](const QDBusMessage &reply){
                    if(reply.type()!=QDBusMessage::ReplyMessage||reply.signature()!="uu"||reply.arguments().size()!=2){
                        m_busy=false;setError(tr("Could not clean up incomplete update: %1").arg(reply.errorMessage()));return;
                    }
                    call(path,iface,"CheckNew",{},[this,version](const QDBusMessage&r){
                        if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="s"||r.arguments().size()!=1||r.arguments().first().toString()!=version){
                            m_busy=false;setError(tr("Could not start update."));return;
                        }
                        startJob("Acquire");
                    });
                });
            });
        });
    });
}
void UpdateBackend::submitJob(const QString &method){
    // systemd v263 emits numeric progress for Acquire but not Install. The
    // UI can indicate real activity before Install even returns its job path.
    m_phase=method;
    m_busy=true;m_progress=0;
    m_status=method=="Acquire"?tr("Downloading and verifying update…"):tr("Installing update…");
    emit stateChanged();
    const auto submit=[this,method](){
        call(path,iface,method,{m_jobVersion,QVariant::fromValue(quint64(0))},[this,method](const QDBusMessage&r){
            if(r.type()!=QDBusMessage::ReplyMessage||r.signature()!="sto"||r.arguments().size()!=3){
                const auto detail=r.errorMessage().isEmpty()?tr("Could not start update."):r.errorMessage();
                // sysupdated can reject Acquire before returning any job.
                // EUCLEAN itself is not a diagnosis; require exact partial state.
                if(r.errorName()=="System.Error.EUCLEAN"&&!m_recoveryAttempted){
                    const auto version=m_jobVersion;
                    describeLocal(version,[this,version,detail](VersionState state){
                        if(state==VersionState::Partial){recoverPartial(version);return;}
                        m_busy=false;setError(detail);
                    });
                    return;
                }
                m_busy=false;setError(detail);return;
            }
            m_jobVersion=r.arguments().at(0).toString();m_jobPath=r.arguments().at(2).value<QDBusObjectPath>().path();m_phase=method;
            m_settings.setValue("jobPath",m_jobPath);m_settings.setValue("jobVersion",m_jobVersion);m_settings.setValue("jobPhase",method);
            m_settings.sync();m_poll.start();pollJob();
        });
    };
    if(method!="Install"){submit();return;}
    const QString expected=m_jobVersion;
    call(path,iface,"CheckNew",{},[this,expected,submit](const QDBusMessage &reply){
        const bool valid=reply.type()==QDBusMessage::ReplyMessage&&reply.signature()=="s"&&reply.arguments().size()==1;
        const QString candidate=valid?reply.arguments().first().toString():QString();
        // A newer signed candidate appeared after we acquired the reviewed
        // version. Refresh it without treating normal feed advancement as
        // a failure or silently installing a different, unreviewed version.
        static const QRegularExpression imageVersion(QStringLiteral("\\A[0-9]{14}\\z"));
        if(valid&&imageVersion.match(expected).hasMatch()&&imageVersion.match(candidate).hasMatch()&&
           m_jobVersion==expected&&candidate>expected){
            m_poll.stop();
            m_checkSucceeded=false;
            m_status=tr("Checking for updates…");
            m_jobPath.clear();m_jobVersion.clear();m_phase.clear();
            m_availableVersion.clear();m_verifiedDownloadVersion.clear();m_releaseNotes.clear();
            m_settings.remove("jobPhase");m_settings.remove("jobVersion");m_settings.remove("jobPath");
            if(m_settings.value("downloadedVersion").toString()==expected)
                m_settings.remove("downloadedVersion");
            m_settings.sync();
            m_guard.end();releaseSubmission();
            checkPendingReboot([this]{m_busy=false;if(!m_rebootRequired)beginCheck(false);});
            return;
        }
        if(!valid||expected.isEmpty()||m_jobVersion!=expected||candidate!=expected){
            m_busy=false;m_availableVersion.clear();m_releaseNotes.clear();
            m_settings.remove("jobPhase");m_settings.remove("jobVersion");m_settings.remove("jobPath");
            setError(reply.errorMessage().isEmpty()?tr("Could not start update."):reply.errorMessage());return;
        }
        submit();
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
        // A missing job or newer GetVersion is not proof of completion.
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_jobPath.clear();m_busy=false;
        checkPendingReboot([this]{m_busy=false;if(!m_rebootRequired)beginCheck(false);});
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
    if(status==-EUCLEAN&&(phase=="Acquire"||phase=="Install")&&!m_recoveryAttempted){
        // Keep the submission lock and guard while determining whether this
        // specific failure is sysupdate's partial-set rejection or something else.
        m_jobPath.clear();m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        const auto version=m_jobVersion;
        describeLocal(version,[this,version](VersionState state){
            if(state==VersionState::Partial){recoverPartial(version);return;}
            m_busy=false;setError(QStringLiteral("EUCLEAN"));
        });
        return;
    }
    if(status!=0||phase!="Acquire"){
        m_guard.end();
        // Release the lock before a bounded transport retry delay.
        if(status==0||phase!="Acquire")releaseSubmission();
    }
    if(phase.startsWith("external-")){
        m_busy=false;m_jobPath.clear();
        m_status=tr("The previous update job is no longer active.");
        checkPendingReboot();emit stateChanged();return;
    }
    if(status!=0&&phase=="Acquire"){
        m_jobPath.clear();releaseSubmission();
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_settings.remove("downloadedVersion");m_verifiedDownloadVersion.clear();m_settings.sync();
        // Retry only known transport failures. Any next attempt must inspect
        // Describe and check for active jobs before it can Vacuum.
        const int delay=retryDelay(m_downloadRetries);
        if(autoRetry()&&retryableDownloadFailure(status)&&delay>0){
            m_failedDownloadStatus=status;m_retryNetworkWaits=0;waitForDownloadRetry(delay);return;
        }
        finishFailedDownload(status);return;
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
        m_settings.remove("downloadedVersion");m_verifiedDownloadVersion.clear();
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_status=tr("Ready");emit stateChanged();beginCheck(false);return;
    }m_settings.remove("jobPath");
    if(phase=="Acquire"){m_downloadRetries=0;m_settings.setValue("jobPhase","Install");startJob("Install");return;}
    m_busy=false;m_settings.remove("jobVersion");m_settings.remove("jobPhase");m_settings.remove("downloadedVersion");m_verifiedDownloadVersion.clear();
    checkPendingReboot([this]{if(!m_rebootRequired)setError(tr("Could not start update."));});
}
void UpdateBackend::finishFailedDownload(int status){
    m_busy=false;
    m_errorDetails=tr("systemd-sysupdate job result: %1").arg(status);
    m_error=tr("The update service could not complete the operation. Your currently installed system remains in place. Try again later or inspect the technical details.");
    m_status=tr("Download could not be completed.");emit stateChanged();
}
void UpdateBackend::waitForDownloadRetry(int delay){
    // This timer holds neither a sleep inhibitor nor the submission lock.
    m_busy=true;
    m_status=tr("Download interrupted")+" ("+QString::number(m_downloadRetries+1)+"/5 · "+QString::number(delay)+" s)";
    emit stateChanged();
    QTimer::singleShot(delay*1000,this,[this]{
        m_settings.sync();
        if(!autoRetry()||m_rebootRequired){
            finishFailedDownload(m_failedDownloadStatus);return;
        }
        if(!networkAllowsAutomaticDownload()){
            // Do not consume a retry while the network is disallowed. Bound
            // foreground waiting; the user can start a new attempt afterward.
            if(++m_retryNetworkWaits>=5){finishFailedDownload(m_failedDownloadStatus);return;}
            waitForDownloadRetry(60);return;
        }
        QString reason;
        if(!batterySafe(&reason)){m_busy=false;setError(reason);return;}
        ++m_downloadRetries;
        m_error.clear();m_errorDetails.clear();
        startJob("Acquire");
    });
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
    if(!m_rebootRequired)return;
    checkPendingReboot([this]{
        if(!m_rebootRequired)return;
        auto msg=QDBusMessage::createMethodCall("org.freedesktop.login1","/org/freedesktop/login1","org.freedesktop.login1.Manager","Reboot");
        msg.setArguments({true});m_bus.asyncCall(msg);
    });
}
void UpdateBackend::backgroundJobRemoved(quint64,const QDBusObjectPath &jobPath,int status){
    if(!m_backgroundLoop||jobPath.path()!=m_backgroundJobPath)return;
    m_backgroundJobStatus=status;
    m_backgroundLoop->quit();
}
int UpdateBackend::backgroundCheck(){
    // Only one background retry sequence, including the wait intervals.
    const QString owner="ch.spacefun.Tuxupdate.BackgroundRetry";
    auto bus=QDBusConnection::sessionBus();
    if(!bus.registerService(owner))return 0;
    int result;
    do {
        result=backgroundAttempt();
        // The local SleepGuard in backgroundAttempt has already been destroyed.
        releaseSubmission();
        if(result!=2)break;
        m_settings.sync();
        const int delay=retryDelay(m_settings.value("retryCount",0).toInt());
        if(!autoRetry()||!delay){clearDownloadRetry();result=1;break;}
        QEventLoop wait;
        QTimer::singleShot(delay*1000,&wait,&QEventLoop::quit);
        wait.exec();
        m_settings.sync();
        if(!autoRetry()||!m_settings.value("retryPending").toBool()){
            clearDownloadRetry();result=1;break;
        }
    } while(true);
    bus.unregisterService(owner);
    return result;
}
int UpdateBackend::backgroundAttempt(){
    m_settings.sync();
    if(!autoCheck()){clearDownloadRetry();return 0;}
    if(m_settings.value("retryPending").toBool()&&!autoRetry()){
        clearDownloadRetry();return 0;
    }
    // A remembered candidate is not an authoritative update: it might
    // already have been installed by another client or a previous boot.
    // Always ask upstream sysupdated before beginning an automatic Acquire.
    auto check=QDBusMessage::createMethodCall(service,path,iface,"CheckNew");
    const auto result=m_bus.call(check,QDBus::Block,45000);
    if(result.type()!=QDBusMessage::ReplyMessage||result.signature()!="s"||
       result.arguments().size()!=1){
        qWarning()<<"Tuxupdate background CheckNew failed:"
                  <<result.errorName()<<result.errorMessage()<<result.signature();
        return 1;
    }
    const QString version=result.arguments().first().toString();
    m_settings.setValue("lastCheck",QDateTime::currentDateTime().toString(Qt::ISODate));
    if(version.isEmpty()||m_installedVersion.isEmpty()||version<=m_installedVersion){
        m_settings.setValue("lastAvailableVersion",QString());
        clearDownloadRetry();
        if(!version.isEmpty())
            qWarning()<<"Tuxupdate background CheckNew returned no newer verified candidate"<<version<<"; no download will be started";
        return 0;
    }
    m_settings.setValue("lastAvailableVersion",version);
    if(m_settings.value("retryPending").toBool()){
        if(m_settings.value("retryVersion").toString()!=version)clearDownloadRetry();
        else if(const auto since=QDateTime::fromString(m_settings.value("retryWaitSince").toString(),Qt::ISODate);
                since.isValid()&&since.secsTo(QDateTime::currentDateTime())>=30*60){
            clearDownloadRetry();
            sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
            return 1;
        }
    }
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
    if(snapshot.signature()!="a(tsuo)"){clearDownloadRetry();return 1;}
    const auto queue=snapshot.arguments().first().value<QDBusArgument>();
    queue.beginArray();
    bool existing=false;
    while(!queue.atEnd()){
        quint64 id;QString type;quint32 percent;QDBusObjectPath object;
        queue.beginStructure();queue>>id>>type>>percent>>object;queue.endStructure();
        existing |= type=="acquire"||type=="install"||type=="update"||type=="vacuum";
    }
    queue.endArray();
    if(existing){
        if(!protect()){sendNotification(tr("Automatic download failed"),m_error);return 1;}
        return 0;
    }
    if(!networkAllowsAutomaticDownload())return 0;
    // The persisted downloadedVersion is not authoritative; inspect Describe below under the lock.
    // The wrapper releases this lock before each retry delay.
    m_submitting=QDBusConnection::sessionBus().registerService("ch.spacefun.Tuxupdate.Submission");
    if(!m_submitting)return 0;
    SleepGuard guard;
    if(!guard.begin()){
        sendNotification(tr("Automatic download failed"),tr("Could not prevent sleep during the update."));
        qWarning()<<tr("Could not prevent sleep during the update.");
        clearDownloadRetry();
        return 1;
    }
    auto list=QDBusMessage::createMethodCall(service,manager,managerIface,"ListJobs");
    const auto jobs=m_bus.call(list,QDBus::Block,10000);
    if(jobs.type()!=QDBusMessage::ReplyMessage||jobs.signature()!="a(tsuo)"){clearDownloadRetry();return 1;}
    if(!jobs.arguments().isEmpty()){
        const QDBusArgument array=jobs.arguments().first().value<QDBusArgument>();
        array.beginArray();
        while(!array.atEnd()){
            quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
            array.beginStructure();array>>id>>type>>percent>>object;array.endStructure();
            if(type=="acquire"||type=="install"||type=="update"||type=="vacuum")return 0;
        }
        array.endArray();
    }
    m_settings.sync();
    if(!autoDownload()||!networkAllowsAutomaticDownload())return 0;
    const auto describe=[&](){
        auto msg=QDBusMessage::createMethodCall(service,path,iface,"Describe");
        msg.setArguments({version,QVariant::fromValue(offlineDescribe)});
        return describeState(m_bus.call(msg,QDBus::Block,45000),version);
    };
    const auto local=describe();
    if(local==VersionState::Pending){m_settings.setValue("downloadedVersion",version);clearDownloadRetry();return 0;}
    m_settings.remove("downloadedVersion");
    if(local==VersionState::Installed){clearDownloadRetry();return 0;}
    const auto recover=[&](){
        const auto candidate=m_bus.call(check,QDBus::Block,45000);
        if(candidate.type()!=QDBusMessage::ReplyMessage||candidate.signature()!="s"||
           candidate.arguments().size()!=1||candidate.arguments().first().toString()!=version)return false;
        if(describe()!=VersionState::Partial||m_installedVersion.isEmpty()||version<=m_installedVersion||
           m_settings.value("partialRecoveryVersion").toString()==version||
           !jobsIdle(m_bus.call(list,QDBus::Block,10000)))return false;
        // Persist the one cleanup attempt across timer processes. An explicit
        // manual attempt may retry once after the user has reviewed the failure.
        m_settings.setValue("partialRecoveryVersion",version);m_settings.sync();
        QString vacuumError;
        if(!vacuumIncomplete(&vacuumError)){
            sendNotification(tr("Download cleanup failed"),tr("The incomplete download could not be cleaned up. No retry will be started. Check update authorization or system logs."));
            qWarning()<<"Tuxupdate Vacuum failed:"<<vacuumError;return false;
        }
        const auto refreshed=m_bus.call(check,QDBus::Block,45000);
        return refreshed.type()==QDBusMessage::ReplyMessage&&refreshed.signature()=="s"&&refreshed.arguments().size()==1&&
           refreshed.arguments().first().toString()==version&&describe()!=VersionState::Partial&&
           jobsIdle(m_bus.call(list,QDBus::Block,10000));
    };
    if(local==VersionState::Partial&&!recover()){clearDownloadRetry();return 1;}
    m_settings.sync();
    if(!autoDownload()||!networkAllowsAutomaticDownload())return 0;
    if(m_settings.value("retryPending").toBool()){
        const int count=m_settings.value("retryCount",0).toInt();
        if(!autoRetry()||!retryDelay(count)){clearDownloadRetry();return 1;}
        m_settings.setValue("retryCount",count+1);
        m_settings.sync();
    }
    m_bus.connect(service,manager,managerIface,"JobRemoved",this,SLOT(backgroundJobRemoved(quint64,QDBusObjectPath,int)));
    auto acquire=QDBusMessage::createMethodCall(service,path,iface,"Acquire");
    acquire.setArguments({version,QVariant::fromValue(quint64(0))});
    auto started=m_bus.call(acquire,QDBus::Block,30000);
    if(started.errorName()=="System.Error.EUCLEAN"&&recover()){
        m_settings.sync();
        if(autoDownload()&&networkAllowsAutomaticDownload())started=m_bus.call(acquire,QDBus::Block,30000);
    }
    if(started.type()!=QDBusMessage::ReplyMessage||started.signature()!="sto"||started.arguments().size()!=3){
        m_bus.disconnect(service,manager,managerIface,"JobRemoved",this,SLOT(backgroundJobRemoved(quint64,QDBusObjectPath,int)));
        qWarning()<<"Tuxupdate background Acquire failed for"<<version<<":"
                  <<started.errorName()<<started.errorMessage()<<started.signature();
        clearDownloadRetry();
        sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
        return 1;
    }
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
        clearDownloadRetry();
        return 1;
    }
    if(m_backgroundJobStatus!=0){
        guard.end();
        m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
        m_settings.sync();
        const int retriesDone=m_settings.value("retryCount",0).toInt();
        if(autoRetry()&&retryableDownloadFailure(m_backgroundJobStatus)&&retryDelay(retriesDone)>0){
            const bool first=!m_settings.value("retryPending").toBool();
            m_settings.setValue("retryPending",true);
            m_settings.setValue("retryVersion",version);
            m_settings.setValue("retryWaitSince",QDateTime::currentDateTime().toString(Qt::ISODate));
            m_settings.setValue("retryCount",retriesDone);
            m_settings.sync();
            if(first){
                // The standard timer remains as a fallback when offline or suspended.
                applyRetryTimer(true);
                sendNotification(tr("Download interrupted"),tr("The download failed. Tuxupdate will retry automatically when the permitted network is available."));
            }
            return 2; // Run the bounded short backoff after releasing the guard.
        }
        clearDownloadRetry();
        sendNotification(tr("Automatic download failed"),tr("The update could not be downloaded. You can try again in Tuxupdate."));
        return 1;
    }
    if(describe()!=VersionState::Pending){
        m_settings.remove("downloadedVersion");clearDownloadRetry();return 1;
    }
    m_settings.remove("partialRecoveryVersion");
    m_settings.setValue("downloadedVersion",version);
    m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
    clearDownloadRetry();
    sendNotification(tr("Update ready to install"),tr("Version %1 has been downloaded and verified. Open Tuxupdate to install it.").arg(version));
    return 0;
}

