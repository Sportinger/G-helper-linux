#include "GpuAppManager.h"
#include "DesktopEntries.h"
#include "SystemMonitor.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <csignal>
#include <sys/types.h>

namespace {

const QString MARKER = QStringLiteral("X-GHelper-iGPU=true");
const QString MARKER_AUTO = QStringLiteral("X-GHelper-Auto=true");   // by the on-demand mode

// Environment that keeps an app off the NVIDIA GPU:
// - GSK_RENDERER=ngl: GTK4 renders with OpenGL instead of Vulkan, whose
//   device enumeration opens (and wakes) the NVIDIA GPU
// - VK_LOADER_DRIVERS_DISABLE: hide the NVIDIA Vulkan driver
// - __EGL_VENDOR_LIBRARY_FILENAMES: only offer Mesa's EGL
// CUDA keeps working. Terminals only get fixes for their own drawing (GTK4 and
// wgpu), so programs started from them (games, prime-run) can use the dGPU.
const QString ENV_TERMINAL = QStringLiteral("env GSK_RENDERER=ngl WGPU_POWER_PREF=low ");
const QString ENV_FULL = QStringLiteral(
    "env GSK_RENDERER=ngl \"VK_LOADER_DRIVERS_DISABLE=*nvidia*\" "
    "__EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json ");

QString readText(const QString &path)
{
    QFile f(path);
    return !path.isEmpty() && f.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(f.readAll()) : QString();
}

QString pinnedLauncher(const QString &source, const QString &env, bool automatic)
{
    QStringList out;
    for (const QString &line : source.split('\n')) {
        if (line.startsWith(QLatin1String("Exec=")))
            out << "Exec=" + env + line.mid(5);
        else if (line.startsWith(QLatin1String("DBusActivatable=")))
            out << "DBusActivatable=false";   // D-Bus activation would ignore Exec
        else
            out << line;
        if (line.trimmed() == QLatin1String("[Desktop Entry]")) {
            out << MARKER;
            if (automatic)
                out << MARKER_AUTO;
        }
    }
    return out.join('\n');
}

void saveSetting(const QString &key, const QVariant &value)
{
    QSettings("g-helper-linux", "g-helper-linux").setValue(key, value);
}

QString readProcFile(int pid, const char *file)
{
    QFile f(QStringLiteral("/proc/%1/%2").arg(pid).arg(QLatin1String(file)));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromLocal8Bit(f.readAll());
}

// systemd escapes '-' and other characters in unit names as \xNN
QString unescapeUnit(QString name)
{
    static const QRegularExpression esc("\\\\x([0-9a-fA-F]{2})");
    QRegularExpressionMatch m;
    while ((m = esc.match(name)).hasMatch())
        name.replace(m.capturedStart(), m.capturedLength(), QChar(m.captured(1).toInt(nullptr, 16)));
    return name;
}

QString exePath(int pid)
{
    return QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
}

// /proc/<pid>/stat is "pid (comm) state ppid ..." - comm may contain spaces,
// so this returns the part starting at the state
QString procStat(int pid)
{
    const QString stat = readProcFile(pid, "stat");
    return stat.mid(stat.lastIndexOf(')') + 2);
}

int parentPid(int pid)
{
    return procStat(pid).section(' ', 1, 1).toInt();
}

QChar processState(int pid)
{
    const QString stat = procStat(pid);
    return stat.isEmpty() ? QChar() : stat.at(0);
}

bool isAlive(int pid)
{
    return QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid))
        && processState(pid) != 'Z';
}

}

GpuAppManager::GpuAppManager(SystemMonitor *monitor, QObject *parent)
    : QObject(parent)
    , m_monitor(monitor)
{
    connect(m_monitor, &SystemMonitor::dgpuUsersChanged, this, &GpuAppManager::rebuild);
    {
        QSettings settings("g-helper-linux", "g-helper-linux");
        m_onDemand = settings.value("DgpuApps/onDemand", false).toBool();
        m_allowed = settings.value("DgpuApps/allowed").toStringList();
    }
    m_monitor->setWatchDgpuUsers(m_onDemand);
    refreshRules();
    loadRules();
    rebuild();
}

// --- Paths ---------------------------------------------------------------------

QString GpuAppManager::overrideDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
}

QString GpuAppManager::backupDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
           + "/g-helper-linux/desktop-backup";
}

QString GpuAppManager::overridePathFor(const QString &desktopId)
{
    return overrideDir() + "/" + desktopId + ".desktop";
}

bool GpuAppManager::isOurOverride(const QString &path)
{
    return readText(path).contains(MARKER);
}

// --- Process -> launcher ----------------------------------------------------------

GpuAppManager::ProcessInfo GpuAppManager::processInfo(int pid) const
{
    ProcessInfo info;

    // GIO records the launcher it started a process from. The variable is
    // inherited by children, so only trust it for the launched process itself:
    // this one or, for the GPU process of a browser, the browser above it.
    QString launchedFile;
    const QString exe = exePath(pid);
    for (int p = pid; p > 1 && launchedFile.isEmpty() && !exe.isEmpty() && exePath(p) == exe; p = parentPid(p)) {
        QString file, filePid;
        for (const QString &var : readProcFile(p, "environ").split(QChar('\0'))) {
            if (var.startsWith(QLatin1String("GIO_LAUNCHED_DESKTOP_FILE=")))
                file = var.section('=', 1);
            else if (var.startsWith(QLatin1String("GIO_LAUNCHED_DESKTOP_FILE_PID=")))
                filePid = var.section('=', 1);
        }
        // An override only works for launchers of the app menu, not for files
        // lying on the desktop
        const QString id = QFileInfo(file).completeBaseName();
        if (filePid.toInt() == p && !QStandardPaths::locate(QStandardPaths::ApplicationsLocation, id + ".desktop").isEmpty())
            launchedFile = file;
    }

    // systemd app units: app-<launcher>-<AppID>-<random>.scope,
    // app-<launcher>-<AppID>@<random>.service or, for D-Bus activated apps,
    // app-dbus\x2d<bus>\x2d<AppID>.slice/...
    QString appId;
    const QString cgroupPath = readProcFile(pid, "cgroup").section("::", 1).trimmed();
    const QStringList parts = cgroupPath.split('/', Qt::SkipEmptyParts);
    static const QRegularExpression appUnit("^app-[^-]+-(.+?)(?:-[^-]+\\.scope|@[^/]*\\.service|\\.service)$");
    static const QRegularExpression dbusSlice("^app-dbus\\\\x2d.+?\\\\x2d(.+)\\.slice$");
    for (int i = parts.size() - 1; i >= 0 && appId.isEmpty(); --i) {
        QRegularExpressionMatch m = dbusSlice.match(parts[i]);
        if (!m.hasMatch())
            m = appUnit.match(parts[i]);
        if (m.hasMatch()) {
            appId = unescapeUnit(m.captured(1));
            info.appUnit = "/" + parts.mid(0, i + 1).join('/');
        }
    }

    if (!launchedFile.isEmpty() && QFileInfo::exists(launchedFile))
        info.desktopFile = launchedFile;
    else if (!appId.isEmpty())
        info.desktopFile = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, appId + ".desktop");

    // Launched as a web app: the process still is the whole browser, so
    // closing or pinning it concerns the browser, not that one web app
    if (DesktopEntries::isWebApp(DesktopEntries::value(info.desktopFile, "Exec")))
        info.desktopFile.clear();

    info.launched = !info.desktopFile.isEmpty();

    // Started some other way (e.g. a browser opened through the desktop
    // portal): find the launcher that runs the same program
    if (info.desktopFile.isEmpty())
        info.desktopFile = desktopFileForExe(QFileInfo(exe).canonicalFilePath());

    return info;
}

QString GpuAppManager::desktopFileForExe(const QString &exe) const
{
    if (exe.isEmpty())
        return QString();
    if (!m_exeDesktopCache.contains(exe)) {
        // Match the original launcher, not our copy
        m_exeDesktopCache.insert(exe, DesktopEntries::launcherForExe(
            exe, QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation), &isOurOverride));
    }
    return m_exeDesktopCache.value(exe);
}

void GpuAppManager::rebuild()
{
    QMap<QString, QVariantMap> groups;
    QStringList order;

    for (const QVariant &u : m_monitor->dgpuUsers()) {
        const QVariantMap user = u.toMap();
        const int pid = user.value("pid").toInt();
        const bool desktop = user.value("desktop").toBool();
        const ProcessInfo info = desktop ? ProcessInfo{} : processInfo(pid);

        const QString key = desktop ? "desktop:" + user.value("name").toString()
                          : !info.desktopFile.isEmpty() ? info.desktopFile
                          : "process:" + user.value("name").toString();

        QVariantMap app = groups.value(key);
        if (app.isEmpty()) {
            order << key;
            QString name = user.value("name").toString();
            if (!info.desktopFile.isEmpty()) {
                const QString desktopName = DesktopEntries::value(info.desktopFile, "Name");
                if (!desktopName.isEmpty())
                    name = desktopName;
            }
            const QString desktopId = QFileInfo(info.desktopFile).completeBaseName();
            app = {
                {"key", key},
                {"name", name},
                {"pids", QVariantList{}},
                {"units", QStringList{}},
                {"kind", desktop ? "desktop" : "graphics"},
                {"desktopFile", info.desktopFile},
                {"desktopId", desktopId},
                {"launched", false},
                {"forced", !info.desktopFile.isEmpty() && isOurOverride(overridePathFor(desktopId))},
            };
        }

        QVariantList pids = app.value("pids").toList();
        pids << pid;
        app["pids"] = pids;
        if (!info.appUnit.isEmpty()) {
            QStringList units = app.value("units").toStringList();
            if (!units.contains(info.appUnit))
                units << info.appUnit;
            app["units"] = units;
        }
        if (info.launched)
            app["launched"] = true;
        if (user.value("cuda").toBool())
            app["kind"] = "cuda";
        groups[key] = app;
    }

    QVariantList apps;
    for (const QString &key : order) {
        QVariantMap app = groups.value(key);
        const bool launcher = !app.value("desktopFile").toString().isEmpty();
        app["canForce"] = launcher && app.value("kind") == "graphics";
        app["canRestart"] = app.value("canForce");
        app["wantsDgpu"] = launcher && wantsDgpu(app.value("desktopFile").toString());
        apps << app;
    }

    if (apps != m_apps) {
        m_apps = apps;
        emit appsChanged();
    }
    pinNewApps();
}

// --- NVIDIA only on demand -----------------------------------------------------------

bool GpuAppManager::wantsDgpu(const QString &desktopFile)
{
    return DesktopEntries::value(desktopFile, "PrefersNonDefaultGPU") == QLatin1String("true")
        || DesktopEntries::value(desktopFile, "X-KDE-RunOnDiscreteGpu") == QLatin1String("true")
        || DesktopEntries::value(desktopFile, "Categories").split(';').contains(QLatin1String("Game"));
}

void GpuAppManager::pinNewApps()
{
    if (!m_onDemand)
        return;

    QStringList pinned;
    for (const QVariant &a : std::as_const(m_apps)) {
        const QVariantMap app = a.toMap();
        // "launched": a test browser started by some script is no reason to
        // change the launcher of the real browser
        if (!app.value("canForce").toBool() || !app.value("launched").toBool()
            || app.value("forced").toBool() || app.value("wantsDgpu").toBool()
            || m_allowed.contains(app.value("desktopId").toString()))
            continue;
        if (writeOverride(app.value("desktopFile").toString(), true))
            pinned << app.value("name").toString();
    }
    if (pinned.isEmpty())
        return;

    loadRules();
    rebuild();   // now "forced", so this doesn't recurse any further
    for (const QString &name : pinned)
        emit autoPinned(name);
}

void GpuAppManager::setOnDemand(bool onDemand)
{
    if (m_onDemand == onDemand)
        return;
    m_onDemand = onDemand;
    saveSetting("DgpuApps/onDemand", onDemand);
    m_monitor->setWatchDgpuUsers(onDemand);
    emit onDemandChanged();

    if (!onDemand) {
        // Undo what the mode did; rules set by hand stay
        for (const QVariant &r : std::as_const(m_rules)) {
            const QVariantMap rule = r.toMap();
            if (rule.value("automatic").toBool())
                deleteOverride(rule.value("desktopId").toString());
        }
        loadRules();
    }
    rebuild();
}

QVariantList GpuAppManager::allowedApps() const
{
    QVariantList apps;
    for (const QString &id : m_allowed) {
        const QString file = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, id + ".desktop");
        const QString name = DesktopEntries::value(file, "Name");
        apps << QVariantMap{{"desktopId", id}, {"name", name.isEmpty() ? id : name}};
    }
    return apps;
}

void GpuAppManager::setAllowed(const QString &desktopId, bool allowed)
{
    if (m_allowed.contains(desktopId) == allowed)
        return;
    if (allowed)
        m_allowed << desktopId;
    else
        m_allowed.removeAll(desktopId);
    saveSetting("DgpuApps/allowed", m_allowed);
    emit allowedAppsChanged();
}

void GpuAppManager::removeAllowed(const QString &desktopId)
{
    setAllowed(desktopId, false);
    rebuild();
}

QVariantMap GpuAppManager::findApp(const QString &key) const
{
    for (const QVariant &a : m_apps) {
        if (a.toMap().value("key").toString() == key)
            return a.toMap();
    }
    return {};
}

// --- Rules (launcher overrides) ------------------------------------------------------

void GpuAppManager::loadRules()
{
    QVariantList rules;
    const QDir dir(overrideDir());
    for (const QFileInfo &fi : dir.entryInfoList(QStringList() << "*.desktop", QDir::Files, QDir::Name)) {
        if (!isOurOverride(fi.filePath()))
            continue;
        rules << QVariantMap{
            {"desktopId", fi.completeBaseName()},
            {"name", DesktopEntries::value(fi.filePath(), "Name")},
            {"file", fi.filePath()},
            {"automatic", readText(fi.filePath()).contains(MARKER_AUTO)}
        };
    }
    if (rules != m_rules) {
        m_rules = rules;
        emit rulesChanged();
    }
}

// An override is a copy. After an update of the app the original may start
// something else, so bring the copies up to date.
void GpuAppManager::refreshRules()
{
    for (const QFileInfo &fi : QDir(overrideDir()).entryInfoList(QStringList() << "*.desktop", QDir::Files)) {
        const QString current = readText(fi.filePath());
        if (!current.contains(MARKER))
            continue;
        QString source = backupDir() + "/" + fi.fileName();
        if (!QFileInfo::exists(source)) {
            source.clear();
            for (const QString &file : QStandardPaths::locateAll(QStandardPaths::ApplicationsLocation, fi.fileName())) {
                if (QFileInfo(file).absolutePath() != fi.absolutePath()) {
                    source = file;
                    break;
                }
            }
        }
        const QString content = readText(source);
        if (content.isEmpty())
            continue;
        const bool full = current.contains(QLatin1String("VK_LOADER_DRIVERS_DISABLE"));
        const QString updated = pinnedLauncher(content, full ? ENV_FULL : ENV_TERMINAL, current.contains(MARKER_AUTO));
        if (updated == current)
            continue;
        QSaveFile file(fi.filePath());
        if (file.open(QIODevice::WriteOnly)) {
            file.write(updated.toUtf8());
            file.commit();
        }
    }
}

// Does the app run other programs, like the shell in a terminal? They would
// inherit its environment.
bool GpuAppManager::hasOtherPrograms(const QVariantMap &app) const
{
    const QString exe = exePath(app.value("pids").toList().value(0).toInt());
    const QStringList units = app.value("units").toStringList();
    if (exe.isEmpty() || units.isEmpty())
        return true;
    for (const QString &unit : units) {
        for (const QString &pid : readText("/sys/fs/cgroup" + unit + "/cgroup.procs").split('\n', Qt::SkipEmptyParts)) {
            if (exePath(pid.toInt()) != exe)
                return true;
        }
    }
    return false;
}

bool GpuAppManager::writeOverride(const QString &desktopFile, bool automatic)
{
    const QString desktopId = QFileInfo(desktopFile).completeBaseName();
    const QString override = overridePathFor(desktopId);
    if (isOurOverride(override))
        return true;

    QString source = desktopFile;
    const QString backup = backupDir() + "/" + desktopId + ".desktop";
    if (QFileInfo::exists(override)) {
        // The user's own launcher lives at the override location: keep a
        // copy so removing the rule restores it exactly
        QDir().mkpath(backupDir());
        QFile::remove(backup);
        if (!QFile::copy(override, backup)) {
            emit errorOccurred(tr("Could not back up %1").arg(override));
            return false;
        }
        source = backup;
    } else {
        // Left over from a launcher that is gone; must not come back later
        QFile::remove(backup + ".old");
        QFile::rename(backup, backup + ".old");
    }

    const QString content = readText(source);
    if (content.isEmpty()) {
        emit errorOccurred(tr("Could not read %1").arg(source));
        return false;
    }

    QVariantMap running;
    for (const QVariant &a : std::as_const(m_apps)) {
        if (a.toMap().value("desktopFile").toString() == desktopFile)
            running = a.toMap();
    }
    const bool terminal = DesktopEntries::value(source, "Categories").contains(QLatin1String("TerminalEmulator"))
                          && hasOtherPrograms(running);

    QDir().mkpath(overrideDir());
    QSaveFile file(override);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(pinnedLauncher(content, terminal ? ENV_TERMINAL : ENV_FULL, automatic).toUtf8()) < 0
        || !file.commit()) {
        emit errorOccurred(tr("Could not write %1").arg(override));
        return false;
    }
    qDebug() << "GpuAppManager: pinned" << desktopId << "to the iGPU via" << override;
    return true;
}

bool GpuAppManager::deleteOverride(const QString &desktopId)
{
    const QString override = overridePathFor(desktopId);
    if (!isOurOverride(override))
        return false;

    QFile::remove(override);
    const QString backup = backupDir() + "/" + desktopId + ".desktop";
    if (QFileInfo::exists(backup))
        QFile::rename(backup, override);
    qDebug() << "GpuAppManager: removed iGPU rule for" << desktopId;
    return true;
}

bool GpuAppManager::setForceIgpu(const QString &desktopFile, bool force)
{
    const QString desktopId = QFileInfo(desktopFile).completeBaseName();
    if (desktopId.isEmpty())
        return false;
    if (!force)
        return removeRule(desktopId);

    if (!writeOverride(desktopFile, false))
        return false;
    setAllowed(desktopId, false);
    loadRules();
    rebuild();
    return true;
}

bool GpuAppManager::removeRule(const QString &desktopId)
{
    if (!deleteOverride(desktopId))
        return false;
    if (m_onDemand)
        setAllowed(desktopId, true);   // or it would be pinned again at once
    loadRules();
    rebuild();
    return true;
}

// --- Closing / restarting ----------------------------------------------------------------

QList<int> GpuAppManager::appProcesses(const QVariantMap &app) const
{
    const qint64 ownPid = QCoreApplication::applicationPid();
    QList<int> pids;

    // Close the whole app (its systemd scope) so e.g. a browser doesn't just
    // respawn its GPU process. Processes started from a terminal aren't in an
    // app scope, so only they themselves are closed.
    for (const QString &unit : app.value("units").toStringList()) {
        QFile procs("/sys/fs/cgroup" + unit + "/cgroup.procs");
        if (!procs.open(QIODevice::ReadOnly))
            continue;
        for (const QByteArray &line : procs.readAll().split('\n')) {
            const int pid = line.trimmed().toInt();
            if (pid > 1 && pid != ownPid && !pids.contains(pid))
                pids << pid;
        }
    }
    for (const QVariant &p : app.value("pids").toList()) {
        int pid = p.toInt();
        if (pid <= 1 || pid == ownPid)
            continue;
        if (!pids.contains(pid))
            pids << pid;

        // Multi-process apps (browsers) respawn a killed GPU process, so also
        // close the main process: the top-most ancestor running the same program
        const QString exe = exePath(pid);
        for (int parent = parentPid(pid); parent > 1 && parent != ownPid && !exe.isEmpty()
                                          && exePath(parent) == exe; parent = parentPid(parent)) {
            if (!pids.contains(parent))
                pids.prepend(parent);
        }
    }
    return pids;
}

void GpuAppManager::terminate(const QString &key)
{
    const QVariantMap app = findApp(key);
    if (app.isEmpty() || app.value("kind") == "desktop")
        return;

    for (int pid : appProcesses(app))
        ::kill(pid, SIGTERM);
    emit info(tr("Closing %1").arg(app.value("name").toString()));
}

void GpuAppManager::restartOnIgpu(const QString &key)
{
    const QVariantMap app = findApp(key);
    if (app.isEmpty() || !app.value("canRestart").toBool()) {
        emit errorOccurred(tr("This app can't be restarted automatically"));
        return;
    }

    const QString desktopFile = app.value("desktopFile").toString();
    if (!setForceIgpu(desktopFile, true))
        return;

    const QList<int> pids = appProcesses(app);
    for (int pid : pids)
        ::kill(pid, SIGTERM);

    emit info(tr("Restarting %1 on the iGPU…").arg(app.value("name").toString()));
    launchWhenGone(pids, overridePathFor(QFileInfo(desktopFile).completeBaseName()), 0);
}

void GpuAppManager::launchWhenGone(const QList<int> &pids, const QString &desktopFile, int attempt)
{
    QTimer::singleShot(250, this, [this, pids, desktopFile, attempt]() {
        bool running = false;
        for (int pid : pids)
            running = running || isAlive(pid);

        if (running) {
            if (attempt < 40) {   // wait up to 10 s
                launchWhenGone(pids, desktopFile, attempt + 1);
            } else {
                emit errorOccurred(tr("The app didn't close; it will start on the iGPU next time"));
            }
            return;
        }

        // gio launch starts the (overridden) launcher like the desktop does.
        // Don't let the app inherit G-Helper's stdout/stderr.
        QProcess launcher;
        launcher.setProgram("gio");
        launcher.setArguments({"launch", desktopFile});
        launcher.setStandardOutputFile(QProcess::nullDevice());
        launcher.setStandardErrorFile(QProcess::nullDevice());
        if (!launcher.startDetached())
            emit errorOccurred(tr("Could not start %1").arg(desktopFile));
    });
}
