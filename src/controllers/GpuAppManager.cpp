#include "GpuAppManager.h"
#include "SystemMonitor.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <csignal>
#include <sys/types.h>

namespace {

const QString MARKER = QStringLiteral("X-GHelper-iGPU=true");

// Environment that keeps an app off the NVIDIA GPU:
// - GSK_RENDERER=ngl: GTK4 renders with OpenGL instead of Vulkan, whose
//   device enumeration opens (and wakes) the NVIDIA GPU
// - VK_LOADER_DRIVERS_DISABLE: hide the NVIDIA Vulkan driver
// - __EGL_VENDOR_LIBRARY_FILENAMES: only offer Mesa's EGL
// Terminals only get the GTK fix so programs started from them (games,
// prime-run, CUDA) can still use the dGPU.
const QString ENV_GTK = QStringLiteral("env GSK_RENDERER=ngl ");
const QString ENV_FULL = QStringLiteral(
    "env GSK_RENDERER=ngl \"VK_LOADER_DRIVERS_DISABLE=*nvidia*\" "
    "__EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json ");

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

int parentPid(int pid)
{
    // /proc/<pid>/stat: "pid (comm) state ppid ..." - comm may contain spaces
    const QString stat = readProcFile(pid, "stat");
    return stat.mid(stat.lastIndexOf(')') + 2).section(' ', 1, 1).toInt();
}

// Resolves the program of a desktop file's Exec line ("env A=1 foo %U" -> /usr/bin/foo)
QString execProgram(const QString &exec)
{
    QStringList args = QProcess::splitCommand(exec);
    while (!args.isEmpty() && (args.first() == QLatin1String("env") || args.first().contains('=')))
        args.removeFirst();
    if (args.isEmpty())
        return QString();
    const QString program = args.first().startsWith('/') ? args.first()
                                                         : QStandardPaths::findExecutable(args.first());
    return program.isEmpty() ? QString() : QFileInfo(program).canonicalFilePath();
}

bool isAlive(int pid)
{
    return QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid))
        && !readProcFile(pid, "stat").section(' ', 2, 2).startsWith('Z');
}

}

GpuAppManager::GpuAppManager(SystemMonitor *monitor, QObject *parent)
    : QObject(parent)
    , m_monitor(monitor)
{
    connect(m_monitor, &SystemMonitor::dgpuUsersChanged, this, &GpuAppManager::rebuild);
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
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    return QString::fromUtf8(f.readAll()).contains(MARKER);
}

QString GpuAppManager::desktopEntryValue(const QString &path, const QString &key)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    bool inMain = false;
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith('['))
            inMain = (line == QLatin1String("[Desktop Entry]"));
        else if (inMain && line.startsWith(key + "="))
            return line.mid(key.size() + 1);
    }
    return QString();
}

// --- Process -> launcher ----------------------------------------------------------

GpuAppManager::ProcessInfo GpuAppManager::processInfo(int pid) const
{
    ProcessInfo info;

    // GIO records the launcher it started a process from. The variable is
    // inherited by children, so only trust it for the launched process itself.
    QString launchedFile, launchedPid;
    for (const QString &var : readProcFile(pid, "environ").split(QChar('\0'))) {
        if (var.startsWith(QLatin1String("GIO_LAUNCHED_DESKTOP_FILE=")))
            launchedFile = var.section('=', 1);
        else if (var.startsWith(QLatin1String("GIO_LAUNCHED_DESKTOP_FILE_PID=")))
            launchedPid = var.section('=', 1);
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

    if (!launchedFile.isEmpty() && launchedPid.toInt() == pid && QFileInfo::exists(launchedFile))
        info.desktopFile = launchedFile;
    else if (!appId.isEmpty())
        info.desktopFile = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, appId + ".desktop");

    // Started some other way (e.g. a browser opened through the desktop
    // portal): find the launcher that runs the same program
    if (info.desktopFile.isEmpty())
        info.desktopFile = desktopFileForExe(QFileInfo(exePath(pid)).canonicalFilePath());

    return info;
}

QString GpuAppManager::desktopFileForExe(const QString &exe) const
{
    if (exe.isEmpty())
        return QString();
    if (m_exeDesktopCache.contains(exe))
        return m_exeDesktopCache.value(exe);

    // Generic bin directories say nothing about which app a program belongs to
    static const QStringList genericDirs = {"/usr/bin", "/bin", "/usr/local/bin", "/usr/sbin", "/usr/libexec"};
    const QString exeDir = QFileInfo(exe).path();
    QString sameDirMatch;

    const QStringList dirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    for (const QString &dir : dirs) {
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QStringList() << "*.desktop", QDir::Files)) {
            if (isOurOverride(fi.filePath()))
                continue;   // match the original launcher, not our copy
            const QString program = execProgram(desktopEntryValue(fi.filePath(), "Exec"));
            if (program.isEmpty())
                continue;
            if (program == exe) {
                m_exeDesktopCache.insert(exe, fi.filePath());
                return fi.filePath();
            }
            // e.g. /usr/bin/google-chrome -> /opt/google/chrome/google-chrome
            // for the process /opt/google/chrome/chrome
            if (sameDirMatch.isEmpty() && QFileInfo(program).path() == exeDir && !genericDirs.contains(exeDir))
                sameDirMatch = fi.filePath();
        }
    }
    m_exeDesktopCache.insert(exe, sameDirMatch);
    return sameDirMatch;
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
                const QString desktopName = desktopEntryValue(info.desktopFile, "Name");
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
        apps << app;
    }

    if (apps != m_apps) {
        m_apps = apps;
        emit appsChanged();
    }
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
            {"name", desktopEntryValue(fi.filePath(), "Name")},
            {"file", fi.filePath()}
        };
    }
    if (rules != m_rules) {
        m_rules = rules;
        emit rulesChanged();
    }
}

bool GpuAppManager::setForceIgpu(const QString &desktopFile, bool force)
{
    const QString desktopId = QFileInfo(desktopFile).completeBaseName();
    if (desktopId.isEmpty())
        return false;
    if (!force)
        return removeRule(desktopId);

    const QString override = overridePathFor(desktopId);
    if (isOurOverride(override))
        return true;

    QString source = desktopFile;
    if (QFileInfo::exists(override)) {
        // The user's own launcher lives at the override location: keep a
        // copy so removing the rule restores it exactly
        QDir().mkpath(backupDir());
        const QString backup = backupDir() + "/" + desktopId + ".desktop";
        QFile::remove(backup);
        if (!QFile::copy(override, backup)) {
            emit errorOccurred(tr("Could not back up %1").arg(override));
            return false;
        }
        source = backup;
    }

    QFile in(source);
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        emit errorOccurred(tr("Could not read %1").arg(source));
        return false;
    }
    const QStringList lines = QString::fromUtf8(in.readAll()).split('\n');
    in.close();

    const bool terminal = desktopEntryValue(source, "Categories").contains(QLatin1String("TerminalEmulator"));
    const QString env = terminal ? ENV_GTK : ENV_FULL;

    QStringList out;
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("Exec=")))
            out << "Exec=" + env + line.mid(5);
        else if (line.startsWith(QLatin1String("DBusActivatable=")))
            out << "DBusActivatable=false";   // D-Bus activation would ignore Exec
        else
            out << line;
        if (line.trimmed() == QLatin1String("[Desktop Entry]"))
            out << MARKER;
    }

    QDir().mkpath(overrideDir());
    QFile file(override);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        emit errorOccurred(tr("Could not write %1").arg(override));
        return false;
    }
    file.write(out.join('\n').toUtf8());
    file.close();

    qDebug() << "GpuAppManager: pinned" << desktopId << "to the iGPU via" << override;
    loadRules();
    rebuild();
    return true;
}

bool GpuAppManager::removeRule(const QString &desktopId)
{
    const QString override = overridePathFor(desktopId);
    if (!isOurOverride(override))
        return false;

    QFile::remove(override);
    const QString backup = backupDir() + "/" + desktopId + ".desktop";
    if (QFileInfo::exists(backup))
        QFile::rename(backup, override);

    qDebug() << "GpuAppManager: removed iGPU rule for" << desktopId;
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
