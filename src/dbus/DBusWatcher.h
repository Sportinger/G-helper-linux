#ifndef DBUSWATCHER_H
#define DBUSWATCHER_H

#include <QObject>

class QDBusServiceWatcher;

// Tells the UI whether asusd is running. The bus reports every change, so
// nothing has to be polled. (supergfxd is optional, see GpuController.)
class DBusWatcher : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool asusdConnected READ asusdConnected NOTIFY asusdConnectedChanged)

public:
    explicit DBusWatcher(QObject *parent = nullptr);

    bool asusdConnected() const { return m_asusdConnected; }

signals:
    void asusdConnectedChanged(bool connected);

private:
    void setAsusdConnected(bool connected);

    QDBusServiceWatcher *m_watcher;
    bool m_asusdConnected = false;
};

#endif // DBUSWATCHER_H
