#include "SingleInstance.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDebug>

namespace {
const QString SERVICE = QStringLiteral("io.github.sportinger.GHelperLinux");
const QString PATH = QStringLiteral("/io/github/sportinger/GHelperLinux");
}

bool SingleInstance::acquire()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qWarning() << "SingleInstance: no session bus, can't look for a running instance";
        return true;
    }
    // Object first: whoever sees the name can call it
    bus.registerObject(PATH, this, QDBusConnection::ExportScriptableSlots);
    if (bus.registerService(SERVICE))
        return true;
    bus.unregisterObject(PATH);
    return false;
}

bool SingleInstance::activateOther()
{
    const QDBusMessage msg = QDBusMessage::createMethodCall(SERVICE, PATH, SERVICE, "Activate");
    return QDBusConnection::sessionBus().call(msg, QDBus::Block, 3000).type() == QDBusMessage::ReplyMessage;
}
