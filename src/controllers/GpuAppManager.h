#ifndef GPUAPPMANAGER_H
#define GPUAPPMANAGER_H

#include <QObject>
#include <QVariantList>
#include <QHash>

class SystemMonitor;

// Lists the apps that keep the NVIDIA dGPU awake and can pin apps to the
// iGPU. A running process can't be moved to another GPU, so "force iGPU"
// means: the app's launcher (.desktop file) gets a user override that
// starts it with iGPU-only settings, and the app can be restarted with it.
class GpuAppManager : public QObject
{
    Q_OBJECT
    // Apps currently using the dGPU, grouped per app:
    // [{key, name, pids, kind ("graphics"|"cuda"|"desktop"), desktopFile, forced, canForce, canRestart}]
    Q_PROPERTY(QVariantList apps READ apps NOTIFY appsChanged)
    // Launchers that are pinned to the iGPU: [{desktopId, name, file}]
    Q_PROPERTY(QVariantList rules READ rules NOTIFY rulesChanged)

public:
    explicit GpuAppManager(SystemMonitor *monitor, QObject *parent = nullptr);

    QVariantList apps() const { return m_apps; }
    QVariantList rules() const { return m_rules; }

    // Pin/unpin the launcher of an app to the iGPU (takes effect on next start)
    Q_INVOKABLE bool setForceIgpu(const QString &desktopFile, bool force);
    Q_INVOKABLE bool removeRule(const QString &desktopId);
    // Pin to iGPU, close the app and start it again through its launcher
    Q_INVOKABLE void restartOnIgpu(const QString &key);
    // Close the app's processes that use the dGPU (SIGTERM)
    Q_INVOKABLE void terminate(const QString &key);

signals:
    void appsChanged();
    void rulesChanged();
    void errorOccurred(const QString &error);
    void info(const QString &message);

private slots:
    void rebuild();

private:
    struct ProcessInfo {
        QString desktopFile;   // launcher the process was started from
        QString appUnit;       // systemd app scope/service (cgroup path)
    };

    ProcessInfo processInfo(int pid) const;
    QVariantMap findApp(const QString &key) const;
    void loadRules();
    void launchWhenGone(const QList<int> &pids, const QString &desktopFile, int attempt);
    QList<int> appProcesses(const QVariantMap &app) const;
    QString desktopFileForExe(const QString &exe) const;

    static QString overrideDir();
    static QString backupDir();
    static QString overridePathFor(const QString &desktopId);
    static bool isOurOverride(const QString &path);
    static QString desktopEntryValue(const QString &path, const QString &key);

    SystemMonitor *m_monitor;
    QVariantList m_apps;
    QVariantList m_rules;
    mutable QHash<QString, QString> m_exeDesktopCache;   // program -> launcher
};

#endif // GPUAPPMANAGER_H
