#include "DBusWatcher.h"
#include "AsusdClient.h"
#include <QDBusConnectionInterface>
#include <QDBusServiceWatcher>

DBusWatcher::DBusWatcher(QObject *parent)
    : QObject(parent)
    , m_watcher(new QDBusServiceWatcher(AsusdClient::SERVICE, QDBusConnection::systemBus(),
                                        QDBusServiceWatcher::WatchForRegistration
                                            | QDBusServiceWatcher::WatchForUnregistration, this))
{
    connect(m_watcher, &QDBusServiceWatcher::serviceRegistered, this, [this]() { setAsusdConnected(true); });
    connect(m_watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this]() { setAsusdConnected(false); });

    const QDBusConnectionInterface *bus = QDBusConnection::systemBus().interface();
    m_asusdConnected = bus && bus->isServiceRegistered(AsusdClient::SERVICE);
}

void DBusWatcher::setAsusdConnected(bool connected)
{
    if (m_asusdConnected != connected) {
        m_asusdConnected = connected;
        emit asusdConnectedChanged(connected);
    }
}
