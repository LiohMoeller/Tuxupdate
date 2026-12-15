#include "updatebackend.h"
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusArgument>
#include <QDBusObjectPath>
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
    m_bus.connect(service,manager,managerIface,"JobRemoved",this,SLOT(finishJob(quint64,QString,int)));
    applyTimerState(); checkPendingReboot(); loadJob();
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
    notify.setArguments({"Tuxphone Update",uint(0),"system-software-update",title,body,QStringList{},QVariantMap{{"urgency",uint(1)},{"desktop-entry","ch.spacefun.tuxphone-update"}},int(0)});
    QDBusConnection::sessionBus().asyncCall(notify);
}
void UpdateBackend::checkPendingReboot(){
    call(path,iface,"GetVersion",{},[this](const QDBusMessage&r){
        if(r.type()==QDBusMessage::ErrorMessage||r.arguments().isEmpty())return;
        const QString installed=r.arguments().first().toString();
        if(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion){
            m_rebootRequired=true;m_status=tr("An installed update is waiting for a restart.");
            if(m_settings.value("notifiedRebootVersion").toString()!=installed){
                sendNotification(tr("Restart required"),tr("The update is installed. Restart Tuxphone to use the new version."));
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
    msg.setArguments({"tuxphone-update-check.timer","replace"});
    QDBusConnection::sessionBus().asyncCall(msg);
}
void UpdateBackend::setAutoCheck(bool enabled){
    m_settings.setValue("autoCheck",enabled);applyTimerState();emit stateChanged();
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
        if(m_availableVersion.isEmpty()){m_status=tr("Tuxphone is up to date.");m_releaseNotes.clear();emit stateChanged();return;}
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
    m_jobVersion=m_availableVersion;startJob("Acquire");
}
void UpdateBackend::startJob(const QString &method) {
    call(manager,managerIface,"ListJobs",{},[this,method](const QDBusMessage &jobs){
        if(jobs.type()==QDBusMessage::ErrorMessage){m_busy=false;setError(jobs.errorMessage());return;}
        if(!jobs.arguments().isEmpty()){
            QDBusArgument a=jobs.arguments().first().value<QDBusArgument>();a.beginArray();
            while(!a.atEnd()){
                quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
                a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
                if(type=="acquire"||type=="install"||type=="update"){
                    m_jobPath=object.path();m_progress=int(percent);m_busy=true;
                    m_status=tr("A system update is already running.");
                    m_settings.setValue("jobPath",m_jobPath);m_settings.setValue("jobVersion",m_jobVersion);m_settings.setValue("jobPhase","external-"+type);
                    m_poll.start();emit stateChanged();return;
                }
            }
            a.endArray();
        }
        m_busy=true;m_progress=0;
        m_status=method=="Acquire"?tr("Downloading and verifying update…"):tr("Installing update…");
        emit stateChanged();
        call(path,iface,method,{m_jobVersion,QVariant::fromValue(quint64(0))},[this,method](const QDBusMessage&r){
            if(r.type()==QDBusMessage::ErrorMessage||r.arguments().size()<3){m_busy=false;setError(r.errorMessage().isEmpty()?tr("Could not start update."):r.errorMessage());return;}
            m_jobVersion=r.arguments().at(0).toString();m_jobPath=r.arguments().at(2).toString();
            m_settings.setValue("jobPath",m_jobPath);m_settings.setValue("jobVersion",m_jobVersion);m_settings.setValue("jobPhase",method);
            m_poll.start();pollJob();
        });
    });
}
void UpdateBackend::loadJob(){
    m_jobPath=m_settings.value("jobPath").toString();m_jobVersion=m_settings.value("jobVersion").toString();
    const QString savedPath=m_jobPath;
    call(manager,managerIface,"ListJobs",{},[this,savedPath](const QDBusMessage &reply){
        bool found=false;
        if(reply.type()!=QDBusMessage::ErrorMessage&&!reply.arguments().isEmpty()){
            QDBusArgument a=reply.arguments().first().value<QDBusArgument>();a.beginArray();
            while(!a.atEnd()){
                quint64 id=0;QString type;quint32 percent=0;QDBusObjectPath object;
                a.beginStructure();a>>id>>type>>percent>>object;a.endStructure();
                const bool ours=!savedPath.isEmpty()&&object.path()==savedPath;
                const bool updateJob=type=="acquire"||type=="install"||type=="update";
                if(ours|| (savedPath.isEmpty()&&updateJob)){
                    found=true;m_jobPath=object.path();m_progress=int(percent);
                    if(savedPath.isEmpty())m_settings.setValue("jobPhase","external-"+type);
                    if(m_settings.value("jobPhase").toString().isEmpty())m_settings.setValue("jobPhase",type);
                    break;
                }
            }
            a.endArray();
        }
        if(found){m_busy=true;m_status=tr("An update is still running.");m_settings.setValue("jobPath",m_jobPath);m_poll.start();pollJob();emit stateChanged();return;}
        if(savedPath.isEmpty())return;
        const QString phase=m_settings.value("jobPhase").toString();
        if(phase=="Acquire"){
            m_jobPath.clear();m_settings.remove("jobPath");m_settings.setValue("jobPhase","Install");
            startJob("Install");return;
        }
        call(path,iface,"GetVersion",{},[this](const QDBusMessage &version){
            const QString installed=version.type()==QDBusMessage::ErrorMessage||version.arguments().isEmpty()?QString():version.arguments().first().toString();
            m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");
            if(installed==m_jobVersion||(!installed.isEmpty()&&!m_installedVersion.isEmpty()&&installed>m_installedVersion)){
                m_rebootRequired=true;m_progress=100;m_status=tr("Update installed. Restart Tuxphone to finish.");
                sendNotification(tr("Restart required"),m_status);
            } else {m_status=tr("The previous update job is no longer active.");}
            m_jobPath.clear();m_busy=false;emit stateChanged();
        });
    });
}
void UpdateBackend::pollJob(){
    if(m_jobPath.isEmpty()){m_poll.stop();return;}
    auto msg=QDBusMessage::createMethodCall(service,m_jobPath,"org.freedesktop.DBus.Properties","Get");
    msg.setArguments({"org.freedesktop.sysupdate1.Job","Progress"});
    auto*w=new QDBusPendingCallWatcher(m_bus.asyncCall(msg),this);
    connect(w,&QDBusPendingCallWatcher::finished,this,[this,w](){auto r=w->reply();w->deleteLater();if(r.type()==QDBusMessage::ErrorMessage||r.arguments().isEmpty())return;
        auto v=r.arguments().first();if(v.canConvert<QDBusVariant>())m_progress=v.value<QDBusVariant>().variant().toUInt();emit stateChanged();});
}
void UpdateBackend::finishJob(quint64,const QString &jobPath,int status){
    if(jobPath!=m_jobPath)return;m_poll.stop();
    if(status!=0){m_busy=false;m_jobPath.clear();m_settings.remove("jobPath");m_settings.remove("jobVersion");m_settings.remove("jobPhase");setError(tr("Update failed (status %1).").arg(status));return;}
    const auto phase=m_settings.value("jobPhase").toString();m_jobPath.clear();m_settings.remove("jobPath");
    if(phase=="Acquire"){m_settings.setValue("jobPhase","Install");startJob("Install");return;}
    m_busy=false;m_settings.remove("jobVersion");m_settings.remove("jobPhase");m_progress=100;m_rebootRequired=true;
    m_status=tr("Update installed. Restart Tuxphone to finish.");
    const QString version=m_settings.value("notifiedRebootVersion").toString();
    if(version!=m_jobVersion){sendNotification(tr("Update installed"),m_status);m_settings.setValue("notifiedRebootVersion",m_jobVersion);}
    emit stateChanged();
}
void UpdateBackend::setError(const QString&s){m_error=s;m_status=tr("Update could not be completed.");emit stateChanged();}
void UpdateBackend::reboot(){
    if(!m_rebootRequired)return;auto msg=QDBusMessage::createMethodCall("org.freedesktop.login1","/org/freedesktop/login1","org.freedesktop.login1.Manager","Reboot");
    msg.setArguments({true});m_bus.asyncCall(msg);
}
int UpdateBackend::backgroundCheck(){
    if(!autoCheck())return 0;
    const auto last=QDateTime::fromString(m_settings.value("lastCheck").toString(),Qt::ISODate);
    if(last.isValid()&&last.secsTo(QDateTime::currentDateTime())<20*60*60)return 0;
    QEventLoop loop;QString version;bool complete=false,successful=false;
    auto msg=QDBusMessage::createMethodCall(service,path,iface,"CheckNew");
    auto*w=new QDBusPendingCallWatcher(m_bus.asyncCall(msg),this);
    connect(w,&QDBusPendingCallWatcher::finished,&loop,[&](){auto r=w->reply();successful=r.type()!=QDBusMessage::ErrorMessage&&!r.arguments().isEmpty();if(successful)version=r.arguments().first().toString();complete=true;loop.quit();});
    QTimer::singleShot(45000,&loop,&QEventLoop::quit);loop.exec();w->deleteLater();if(!complete||!successful)return 1;
    m_settings.setValue("lastCheck",QDateTime::currentDateTime().toString(Qt::ISODate));
    if(version.isEmpty()||!notificationsEnabled())return 0;
    if(m_settings.value("notifiedVersion").toString()==version)return 0;
    sendNotification(tr("Tuxphone update available"),tr("Version %1 is ready to review. Open Tuxphone Update.").arg(version));
    m_settings.setValue("notifiedVersion",version);return 0;
}
