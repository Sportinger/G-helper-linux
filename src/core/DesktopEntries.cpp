#include "DesktopEntries.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace DesktopEntries {

QString value(const QString &path, const QString &key)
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

bool isWebApp(const QString &exec)
{
    for (const QString &arg : QProcess::splitCommand(exec)) {
        if (arg.startsWith(QLatin1String("--app-id=")) || arg.startsWith(QLatin1String("--app=")))
            return true;
    }
    return false;
}

QString launcherForExe(const QString &exe, const QStringList &dirs,
                       const std::function<bool(const QString &)> &skip)
{
    if (exe.isEmpty())
        return QString();

    // Generic bin directories say nothing about which app a program belongs to
    static const QStringList genericDirs = {"/usr/bin", "/bin", "/usr/local/bin", "/usr/sbin", "/usr/libexec"};
    const QString exeDir = QFileInfo(exe).path();
    QString sameDirMatch;

    for (const QString &dir : dirs) {
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QStringList() << "*.desktop", QDir::Files, QDir::Name)) {
            if (skip && skip(fi.filePath()))
                continue;
            const QString exec = value(fi.filePath(), "Exec");
            if (isWebApp(exec))
                continue;
            const QString program = execProgram(exec);
            if (program.isEmpty())
                continue;
            if (program == exe)
                return fi.filePath();
            // e.g. /usr/bin/google-chrome -> /opt/google/chrome/google-chrome
            // for the process /opt/google/chrome/chrome
            if (sameDirMatch.isEmpty() && QFileInfo(program).path() == exeDir && !genericDirs.contains(exeDir))
                sameDirMatch = fi.filePath();
        }
    }
    return sameDirMatch;
}

}
