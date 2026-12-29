#ifndef SINGLEINSTANCE_H
#define SINGLEINSTANCE_H

#include <QObject>

// Makes sure only one G-Helper runs per session. A second start asks the
// running one to show its window and exits.
class SingleInstance : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.sportinger.GHelperLinux")

public:
    explicit SingleInstance(QObject *parent = nullptr) : QObject(parent) {}

    // Returns false if another instance is already running
    bool acquire();
    // Asks the running instance to show its window
    static bool activateOther();

public slots:
    Q_SCRIPTABLE void Activate() { emit activated(); }

signals:
    void activated();
};

#endif // SINGLEINSTANCE_H
