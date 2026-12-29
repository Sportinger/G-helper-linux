// GpuAppManager with real processes, launchers in a temporary directory and an
// invented list of dGPU users. No GPU needed.
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>
#include "GpuAppManager.h"
#include "SystemMonitor.h"

class TestGpuApps : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_tmp;
    std::unique_ptr<SystemMonitor> m_monitor;
    std::unique_ptr<GpuAppManager> m_apps;
    QList<QProcess *> m_processes;

    QString user(const QString &id) const { return m_tmp->path() + "/user/applications/" + id + ".desktop"; }
    QString system(const QString &id) const { return m_tmp->path() + "/system/applications/" + id + ".desktop"; }

    static QString read(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }
    static void write(const QString &path, const QString &text)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text.toUtf8());
    }
    // A program of its own with a launcher (a copy of the shell, which waits
    // for input)
    void install(const QString &launcher, const QString &extra = {})
    {
        const QString id = QFileInfo(launcher).completeBaseName();
        const QString dir = m_tmp->path() + "/opt/" + id;
        QDir().mkpath(dir);
        QVERIFY(QFile::copy(QFileInfo("/bin/sh").canonicalFilePath(), dir + "/" + id) || QFile::exists(dir + "/" + id));
        write(launcher, "[Desktop Entry]\nName=App " + id + "\nExec=" + dir + "/" + id + " 100\n" + extra);
    }
    // Starts it like GIO does (or, without a launcher, like a script)
    int run(const QString &id, const QString &launcher)
    {
        const QString program = m_tmp->path() + "/opt/" + id + "/" + id;
        auto *process = new QProcess(this);
        m_processes << process;
        const QString env = launcher.isEmpty() ? QString()
            : "GIO_LAUNCHED_DESKTOP_FILE='" + launcher + "' GIO_LAUNCHED_DESKTOP_FILE_PID=$$ ";
        process->start("/bin/sh", {"-c", env + "exec '" + program + "'"});
        [&]() {
            QVERIFY(process->waitForStarted());
            QTRY_COMPARE(QFileInfo("/proc/" + QString::number(process->processId()) + "/exe").symLinkTarget(), program);
        }();
        return int(process->processId());
    }
    void onDgpu(const QList<int> &pids, bool cuda = false)
    {
        QVariantList users;
        for (int pid : pids)
            users << QVariantMap{{"pid", pid}, {"name", "x"}, {"desktop", false}, {"cuda", cuda}};
        m_monitor->setDgpuUsers(users);
    }
    void startApp()
    {
        m_apps.reset();
        m_monitor = std::make_unique<SystemMonitor>();
        m_apps = std::make_unique<GpuAppManager>(m_monitor.get());
    }

private slots:
    void init()
    {
        m_tmp = std::make_unique<QTemporaryDir>();
        QDir(m_tmp->path()).mkpath("user/applications");
        QDir(m_tmp->path()).mkpath("system/applications");
        qputenv("XDG_DATA_HOME", (m_tmp->path() + "/user").toUtf8());
        qputenv("XDG_DATA_DIRS", (m_tmp->path() + "/system").toUtf8());
        qputenv("XDG_CONFIG_HOME", (m_tmp->path() + "/config").toUtf8());
        QSettings("g-helper-linux", "g-helper-linux").clear();
        startApp();
    }
    void cleanup()
    {
        for (QProcess *p : std::as_const(m_processes)) {
            p->kill();
            p->waitForFinished();
        }
        qDeleteAll(m_processes);
        m_processes.clear();
        m_apps.reset();
        m_monitor.reset();
    }

    void temperatureWithAndWithoutDecimals()
    {
        const QByteArray xml = "<nvidia_smi_log><gpu><utilization><gpu_util>30 %</gpu_util></utilization>"
                               "<temperature><gpu_temp>%1 C</gpu_temp></temperature></gpu></nvidia_smi_log>";
        m_monitor->parseNvidiaSmi(QByteArray(xml).replace("%1", "74"));
        QCOMPARE(m_monitor->dgpuTemp(), 74);
        m_monitor->parseNvidiaSmi(QByteArray(xml).replace("%1", "71.75"));
        QCOMPARE(m_monitor->dgpuTemp(), 72);
        QCOMPARE(m_monitor->dgpuUsage(), 30.0);
    }

    void doesNothingUnlessTurnedOn()
    {
        install(system("viewer"));
        onDgpu({run("viewer", system("viewer"))});
        QCOMPARE(m_apps->apps().size(), 1);
        QVERIFY(!QFile::exists(user("viewer")));
    }

    void pinsAnAppThatWakesTheCard()
    {
        install(system("viewer"));
        QSignalSpy pinned(m_apps.get(), &GpuAppManager::autoPinned);
        m_apps->setOnDemand(true);
        const int pid = run("viewer", system("viewer"));
        onDgpu({pid});
        QCOMPARE(pinned.size(), 1);
        QCOMPARE(pinned[0][0].toString(), QString("App viewer"));
        QVERIFY(read(user("viewer")).contains("Exec=env GSK_RENDERER=ngl \"VK_LOADER_DRIVERS_DISABLE=*nvidia*\""));
        QVERIFY(m_apps->apps()[0].toMap()["forced"].toBool());
        // Still on the dGPU until it is restarted: not reported again
        onDgpu({});
        onDgpu({pid});
        QCOMPARE(pinned.size(), 1);
    }

    void exceptions()
    {
        install(system("game"), "Categories=Game;ActionGame;\n");
        install(system("render"), "PrefersNonDefaultGPU=true\n");
        install(system("compute"));
        install(system("script"));
        m_apps->setOnDemand(true);
        onDgpu({run("game", system("game")), run("render", system("render")), run("script", {})});
        QCOMPARE(m_apps->apps().size(), 3);
        onDgpu({run("compute", system("compute"))}, true);
        QCOMPARE(QDir(m_tmp->path() + "/user/applications").entryList(QDir::Files), QStringList());
    }

    void allowedAppStaysAllowed()
    {
        install(system("browser"));
        m_apps->setOnDemand(true);
        const int pid = run("browser", system("browser"));
        onDgpu({pid});
        QVERIFY(QFile::exists(user("browser")));

        m_apps->removeRule("browser");
        QVERIFY(!QFile::exists(user("browser")));
        QCOMPARE(m_apps->allowedApps().size(), 1);
        QCOMPARE(m_apps->allowedApps()[0].toMap()["name"].toString(), QString("App browser"));

        startApp();   // remembered
        QVERIFY(m_apps->onDemand());
        onDgpu({pid});
        QVERIFY(!QFile::exists(user("browser")));

        m_apps->removeAllowed("browser");
        QVERIFY(QFile::exists(user("browser")));
    }

    void turningItOffRestoresEverything()
    {
        install(system("a"));
        install(user("own"), "X-Mine=1\n");
        install(system("manual"));
        const QString own = read(user("own"));
        m_apps->setForceIgpu(system("manual"), true);
        m_apps->setOnDemand(true);
        onDgpu({run("a", system("a")), run("own", user("own"))});
        QCOMPARE(m_apps->rules().size(), 3);
        QVERIFY(read(user("own")) != own);

        m_apps->setOnDemand(false);
        QCOMPARE(read(user("own")), own);
        QVERIFY(!QFile::exists(user("a")));
        QCOMPARE(m_apps->rules().size(), 1);   // the one set by hand
    }

    void overrideFollowsUpdatesOfTheApp()
    {
        install(system("viewer"));
        m_apps->setForceIgpu(system("viewer"), true);
        write(system("viewer"), "[Desktop Entry]\nName=Viewer 2\nExec=/opt/new/viewer\n");
        startApp();
        QCOMPARE(m_apps->rules()[0].toMap()["name"].toString(), QString("Viewer 2"));
        QVERIFY(read(user("viewer")).contains("50_mesa.json /opt/new/viewer\n"));
    }

    void terminalKeepsNvidiaForItsPrograms()
    {
        // Its process runs in no app unit here, so children can't be ruled out
        install(system("term"), "Categories=System;TerminalEmulator;\n");
        m_apps->setOnDemand(true);
        onDgpu({run("term", system("term"))});
        const QString text = read(user("term"));
        QVERIFY(text.contains("Exec=env GSK_RENDERER=ngl WGPU_POWER_PREF=low /"));
        QVERIFY(!text.contains("VK_LOADER"));
    }
};

QTEST_GUILESS_MAIN(TestGpuApps)
#include "tst_gpuapps.moc"
