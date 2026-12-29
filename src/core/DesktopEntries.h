#ifndef DESKTOPENTRIES_H
#define DESKTOPENTRIES_H

#include <QString>
#include <QStringList>
#include <functional>

// Helpers for .desktop launchers
namespace DesktopEntries {

// Value of a key in the [Desktop Entry] group
QString value(const QString &path, const QString &key);

// Program of an Exec line ("env A=1 foo %U" -> /usr/bin/foo), "" if not found
QString execProgram(const QString &exec);

// Launchers of web apps run the browser with --app-id=... or --app=...
bool isWebApp(const QString &exec);

// The launcher that starts the given program. Launchers for which skip()
// returns true are ignored, and so are web apps: they share the browser's
// processes, so the browser itself is the right answer.
QString launcherForExe(const QString &exe, const QStringList &dirs,
                       const std::function<bool(const QString &path)> &skip = nullptr);

}

#endif // DESKTOPENTRIES_H
