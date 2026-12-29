#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include "DesktopEntries.h"
#include "ModeController.h"

class TestCore : public QObject
{
    Q_OBJECT

    static void write(const QString &path, const QByteArray &content, bool executable = false)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(content);
        if (executable)
            f.setPermissions(f.permissions() | QFile::ExeOwner);
    }

private slots:
    // A browser process must not be taken for a web app that uses the browser
    void browserIsNotAWebApp()
    {
        QTemporaryDir tmp;
        QDir(tmp.path()).mkpath("chrome");
        QDir(tmp.path()).mkpath("apps");
        const QString browser = tmp.path() + "/chrome/google-chrome";
        write(browser, "#!/bin/sh\n", true);
        write(tmp.path() + "/apps/chrome-abc-Default.desktop",
              "[Desktop Entry]\nName=Web App\nExec=" + browser.toUtf8() + " --app-id=abc\n");
        const QString launcher = tmp.path() + "/apps/google-chrome.desktop";
        write(launcher, "[Desktop Entry]\nName=Chrome\nExec=env A=1 " + browser.toUtf8() + " %U\n"
                        "[Desktop Action new]\nName=New Window\nExec=other\n");

        const QStringList dirs{tmp.path() + "/apps"};
        QCOMPARE(DesktopEntries::launcherForExe(tmp.path() + "/chrome/chrome", dirs), launcher);
        QCOMPARE(DesktopEntries::launcherForExe(browser, dirs), launcher);
        QCOMPARE(DesktopEntries::launcherForExe("/usr/bin/unknown-program", dirs), QString());
        QCOMPARE(DesktopEntries::launcherForExe(browser, dirs, [](const QString &) { return true; }), QString());
        QCOMPARE(DesktopEntries::value(launcher, "Name"), QString("Chrome"));
    }

    void webAppExec()
    {
        QVERIFY(DesktopEntries::isWebApp("/opt/x/chrome --profile-directory=Default --app-id=abc"));
        QVERIFY(DesktopEntries::isWebApp("chromium --app=https://example.org"));
        QVERIFY(!DesktopEntries::isWebApp("/usr/bin/google-chrome-stable %U"));
    }

    void curvesNeverDecrease()
    {
        auto p = [](int temp, double fan) { return QVariantMap{{"temp", temp}, {"fan", fan}}; };
        const FanCurve curve = ModeController::normalizedCurve({p(60, 50), p(40, 10), p(70, 20), p(300, 120)});
        QCOMPARE(curve.size(), 4);
        QCOMPARE(curve[0].temp, 40);
        QCOMPARE(curve[2].pwm, curve[1].pwm);
        QCOMPARE(curve[3].temp, 255);
        QCOMPARE(curve[3].pwm, 255);
    }

    void curveSurvivesTheRoundTripThroughPercent()
    {
        for (int pwm = 0; pwm <= 255; ++pwm) {
            const QVariantMap p{{"temp", 50}, {"fan", pwm * 100.0 / 255.0}};
            QCOMPARE(ModeController::normalizedCurve({p})[0].pwm, pwm);
        }
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "tst_core.moc"
