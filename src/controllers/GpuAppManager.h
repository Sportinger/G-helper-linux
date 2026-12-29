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
    // "NVIDIA only on demand": every app that is found on the dGPU gets pinned
    // to the iGPU from its next start on. Exempt are games, launchers that ask
    // for the dGPU, CUDA programs and the apps in allowedApps.
    Q_PROPERTY(bool onDemand READ onDemand WRITE setOnDemand NOTIFY onDemandChanged)
    // Apps the user lets use the dGPU: [{desktopId, name}]
    Q_PROPERTY(QVariantList allowedApps READ allowedApps NOTIFY allowedAppsChanged)

public:
    explicit GpuAppManager(SystemMonitor *monitor, QObject *parent = nullptr);

    QVariantList apps() const { return m_apps; }
    QVariantList rules() const { return m_rules; }

    bool onDemand() const { return m_onDemand; }
    void setOnDemand(bool onDemand);
    QVariantList allowedApps() const;
    Q_INVOKABLE void removeAllowed(const QString &desktopId);

    // Launcher that asks for the dGPU itself (games, PrefersNonDefaultGPU)
    static bool wantsDgpu(const QString &desktopFile);

    // Pin/unpin the launcher of an app to the iGPU (takes effect on next start).
    // Unpinning in on-demand mode allows the app to use the dGPU.
    Q_INVOKABLE bool setForceIgpu(const QString &desktopFile, bool force);
    Q_INVOKABLE bool removeRule(const QString &desktopId);
    // Pin to iGPU, close the app and start it again through its launcher
    Q_INVOKABLE void restartOnIgpu(const QString &key);
    // Close the app's processes that use the dGPU (SIGTERM)
    Q_INVOKABLE void terminate(const QString &key);

signals:
    void appsChanged();
    void rulesChanged();
    void onDemandChanged();
    void allowedAppsChanged();
    // An app was pinned by the on-demand mode
    void autoPinned(const QString &name);
    void errorOccurred(const QString &error);
    void info(const QString &message);

private slots:
    void rebuild();

private:
    struct ProcessInfo {
        QString desktopFile;   // launcher the process was started from
        QString appUnit;       // systemd app scope/service (cgroup path)
        bool launched = false; // really started by it, not just the same program
    };

    ProcessInfo processInfo(int pid) const;
    QVariantMap findApp(const QString &key) const;
    void loadRules();
    void refreshRules();
    void pinNewApps();
    void setAllowed(const QString &desktopId, bool allowed);
    bool writeOverride(const QString &desktopFile, bool automatic);
    bool deleteOverride(const QString &desktopId);
    bool hasOtherPrograms(const QVariantMap &app) const;
    void launchWhenGone(const QList<int> &pids, const QString &desktopFile, int attempt);
    QList<int> appProcesses(const QVariantMap &app) const;
    QString desktopFileForExe(const QString &exe) const;

    static QString overrideDir();
    static QString backupDir();
    static QString overridePathFor(const QString &desktopId);
    static bool isOurOverride(const QString &path);

    SystemMonitor *m_monitor;
    QVariantList m_apps;
    QVariantList m_rules;
    bool m_onDemand = false;
    QStringList m_allowed;   // desktop ids
    mutable QHash<QString, QString> m_exeDesktopCache;   // program -> launcher
};

#endif // GPUAPPMANAGER_H
