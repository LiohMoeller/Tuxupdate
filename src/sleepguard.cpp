#include <QDebug>
#include "sleepguard.h"
#include <QDBusConnectionInterface>
#include <QDBusUnixFileDescriptor>
#include <QDBusArgument>
#include <QDBusReply>
#include <QCoreApplication>
#include <QProcess>
#include <QUuid>
#include <QThread>

bool SleepGuard::begin()
{
    auto session = QDBusConnection::sessionBus();
    if (!lease.isEmpty()) {
        if (session.interface() && session.interface()->isServiceRegistered(lease + ".Ready").value())
            return true;
        end();
    }
    lease = "ch.spacefun.Tuxupdate.g" + QUuid::createUuid().toString(QUuid::Id128);
    if (!session.registerService(lease)) {
        lease.clear();
        return false;
    }
    // Type=dbus makes startup synchronous with successful Inhibit. A separate
    // user unit survives both a GUI crash and the timer service's cgroup.
    if (QProcess::execute("/usr/bin/systemd-run",
        {"--user", "--collect", "--quiet", "--service-type=dbus",
         "--property=TimeoutStartSec=15s", "--property=BusName=" + lease + ".Ready",
         QCoreApplication::applicationFilePath(), "--guard", lease}) == 0)
        return true;
    end();
    return false;
}

void SleepGuard::end()
{
    if (!lease.isEmpty()) QDBusConnection::sessionBus().unregisterService(lease);
    lease.clear();
}

static bool active(const QDBusConnection &bus, int &failures)
{
    auto msg = QDBusMessage::createMethodCall("org.freedesktop.sysupdate1",
        "/org/freedesktop/sysupdate1", "org.freedesktop.sysupdate1.Manager", "ListJobs");
    const auto reply = bus.call(msg, QDBus::Block, 5000);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.signature() != "a(tsuo)") {
        // A crashed client must not inhibit sleep forever if sysupdated disappears.
        return bus.isConnected() && ++failures < 10;
    }
    failures = 0;
    const auto a = reply.arguments().first().value<QDBusArgument>();
    a.beginArray();
    bool busy = false;
    while (!a.atEnd()) {
        quint64 id; QString type; quint32 progress; QDBusObjectPath object;
        a.beginStructure(); a >> id >> type >> progress >> object; a.endStructure();
        busy |= type == "acquire" || type == "install" || type == "update" || type == "vacuum";
    }
    a.endArray();
    return busy;
}

int SleepGuard::run(const QString &owner)
{
    auto session = QDBusConnection::sessionBus();
    auto bus = QDBusConnection::systemBus();
    auto msg = QDBusMessage::createMethodCall("org.freedesktop.login1",
        "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "Inhibit");
    msg.setArguments({"sleep", "Tuxupdate", "System update", "block"});
    QDBusReply<QDBusUnixFileDescriptor> fd = bus.call(msg, QDBus::Block, 10000);
    if (!fd.isValid() || !fd.value().isValid()) {
        qWarning() << "Inhibit:" << fd.error().message();
        return 1;
    }
    if (!session.registerService(owner + ".Ready")) return 1;
    // The caller keeps its lease through CheckNew and phase transitions.
    // After disconnect, allow delayed job registration, then follow sysupdated.
    int empty = 0, failures = 0;
    while (empty < 2) {
        QThread::msleep(500);
        if ((session.interface() && session.interface()->isServiceRegistered(owner).value())
            || active(bus, failures)) empty = 0;
        else ++empty;
    }
    return 0;
}
