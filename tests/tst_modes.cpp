// Runs ModeController against tests/mock_asusd.py on a private bus.
#include <QDBusConnection>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>
#include "AsusdClient.h"
#include "ModeController.h"

class TestModes : public QObject
{
    Q_OBJECT

    std::unique_ptr<QProcess> m_mock;
    std::unique_ptr<AsusdClient> m_client;
    std::unique_ptr<ModeController> m_modes;

    bool m_battery = false;

    enum DaemonProfile { DBalanced = 0, DPerformance = 1, DQuiet = 2 };

    QVariant control(const QString &method, const QVariantList &args = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(AsusdClient::SERVICE, "/xyz/ljones", "test.Control", method);
        msg.setArguments(args);
        const QDBusMessage reply = QDBusConnection::systemBus().call(msg);
        return reply.arguments().value(0);
    }

    // What asusd really stores
    FanCurveSet slot(int profile)
    {
        FanCurveSet result;
        bool finished = false;
        m_client->readFanCurves(profile, [&](bool, const FanCurveSet &set) { result = set; finished = true; });
        [&]() { QTRY_VERIFY(finished); }();
        return result;
    }
    int profile()
    {
        int result = -1;
        m_client->readPlatformProfile([&](bool, int p) { result = p; });
        [&]() { QTRY_VERIFY(result >= 0); }();
        return result;
    }
    bool tuning()
    {
        int result = -1;
        m_client->readPowerTuning([&](bool, bool on) { result = on; });
        [&]() { QTRY_VERIFY(result >= 0); }();
        return result == 1;
    }
    int limit(const QString &attribute)
    {
        int result = -1;
        m_client->readPowerLimit(attribute, [&](bool, const PowerLimit &l) { result = l.value; });
        [&]() { QTRY_VERIFY(result >= 0); }();
        return result;
    }

    void settle()
    {
        QTest::qWait(20);
        QTRY_VERIFY(!m_modes->isBusy());
        QTest::qWait(20);
        QTRY_VERIFY(!m_modes->isBusy());
    }
    void startApp()
    {
        m_modes.reset();
        m_client = std::make_unique<AsusdClient>();
        m_modes = std::make_unique<ModeController>(m_client.get(), [this]() { return m_battery; });
        m_modes->setSettleTime(40);
        QTRY_VERIFY(m_modes->isAvailable());
        settle();
    }
    void plug(bool ac)
    {
        m_battery = !ac;
        control("SetAc", {ac});
        m_modes->setOnBattery(!ac);
        QTest::qWait(60);
        settle();
    }
    QVariantList movedCurve(const QString &preset = "balanced")
    {
        QVariantList curve = m_modes->fanPresetData(preset)["cpu"].toList();
        QVariantMap last = curve[6].toMap();
        last["fan"] = 99;
        curve[6] = last;
        return curve;
    }

private slots:
    void init()
    {
        QSettings("g-helper-linux", "g-helper-linux").clear();
        m_mock = std::make_unique<QProcess>();
        m_mock->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_mock->start("python3", {QStringLiteral(MOCK_ASUSD)});
        QVERIFY(m_mock->waitForReadyRead(10000));
        m_battery = false;
        startApp();
    }
    void cleanup()
    {
        m_modes.reset();
        m_client.reset();
        m_mock->kill();
        m_mock->waitForFinished();
        QTRY_VERIFY(!QDBusConnection::systemBus().interface()->isServiceRegistered(AsusdClient::SERVICE));
    }

    void startsWithTheStateOfTheLaptop()
    {
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QVERIFY(!m_modes->hasCustomMode());
        const QVariantMap power = m_modes->powerPresetData("balanced", false);
        QCOMPARE(power["limits"].toList().size(), 5);
        QVERIFY(!power["limitsEnabled"].toBool());
        QCOMPARE(m_modes->powerPresetData("balanced", true)["limits"].toList().size(), 0);   // not seen yet
    }

    void readingNeverWrites()
    {
        m_modes->refresh();
        settle();
        startApp();
        QCOMPARE(control("TakeWrites").toStringList(), QStringList());
    }

    void modeSetsFansAndPower()
    {
        const FanCurveSet turbo = slot(2);
        m_modes->setMode(ModeController::Turbo);
        settle();
        QCOMPARE(profile(), 2);
        QVERIFY(slot(2) == turbo);
        QCOMPARE(m_modes->fanPreset(), QString("turbo"));
        QCOMPARE(m_modes->powerPreset(), QString("turbo"));
        QCOMPARE(m_modes->currentMode(), int(ModeController::Turbo));
    }

    void fanPresetIsIndependentOfPower()
    {
        const FanCurveSet silent = slot(0), balanced = slot(1);
        m_modes->setFanPreset("silent");
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Custom));
        QCOMPARE(profile(), 1);             // power stays Balanced
        QVERIFY(slot(1) == silent);         // with the silent curve

        // ... and the mode brings the own curve back
        m_modes->setMode(ModeController::Balanced);
        settle();
        QVERIFY(slot(1) == balanced);
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));

        // Custom remembers the combination
        m_modes->setMode(ModeController::Custom);
        settle();
        QCOMPARE(m_modes->fanPreset(), QString("silent"));
        QCOMPARE(m_modes->powerPreset(), QString("balanced"));
        QVERIFY(slot(1) == silent);
    }

    void powerPresetIsIndependentOfFans()
    {
        const FanCurveSet balanced = slot(1), turbo = slot(2);
        m_modes->setPowerPreset("turbo");
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Custom));
        QCOMPARE(profile(), 2);
        QVERIFY(slot(2) == balanced);

        // Leaving it restores the slot of Turbo, so Fn+F5 gets the real one
        m_modes->setMode(ModeController::Silent);
        settle();
        QVERIFY(slot(2) == turbo);
    }

    void editingTheUsedPresetAppliesAtOnce()
    {
        const FanCurveSet balanced = slot(1);
        QVERIFY(m_modes->fanPresetData("balanced")["inUse"].toBool());
        m_modes->editFanCurve("balanced", 0, movedCurve());
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QCOMPARE(slot(1).cpu[6].pwm, 252);
        QVERIFY(slot(1).gpu == balanced.gpu);

        m_modes->setMode(ModeController::Turbo);
        settle();
        startApp();
        m_modes->setMode(ModeController::Balanced);
        settle();
        QCOMPARE(slot(1).cpu[6].pwm, 252);   // it is the preset that changed
    }

    void editingOtherPresetsSwitchesNothing()
    {
        const FanCurveSet balanced = slot(1);
        m_modes->editFanCurve("turbo", 0, movedCurve("turbo"));
        m_modes->setLimit("turbo", false, "ppt_pl1_spl", 45);
        const QString fan = m_modes->createFanPreset("Rendern", "silent");
        m_modes->editFanCurve(fan, 0, movedCurve(fan));
        m_modes->setModeFan(ModeController::Silent, fan);
        m_modes->setModePower(ModeController::Silent, "turbo");
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QCOMPARE(profile(), 1);
        QVERIFY(slot(1) == balanced);
        QVERIFY(!tuning());
        QVERIFY(!control("TakeWrites").toStringList().contains("PlatformProfile"));

        // ... until the mode is chosen
        QCOMPARE(slot(2).cpu[6].pwm, 252);   // ready for Fn+F5
        m_modes->setMode(ModeController::Turbo);
        settle();
        QCOMPARE(limit("ppt_pl1_spl"), 45);
    }

    void modesUseThePresetsMappedToThem()
    {
        const FanCurveSet turbo = slot(2);
        m_modes->setModeFan(ModeController::Silent, "turbo");
        m_modes->setMode(ModeController::Silent);
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Silent));
        QCOMPARE(profile(), 0);
        QVERIFY(slot(0) == turbo);

        // Changing the mode in use applies at once and stays that mode
        m_modes->setModePower(ModeController::Silent, "balanced");
        settle();
        QCOMPARE(profile(), 1);
        QCOMPARE(m_modes->currentMode(), int(ModeController::Silent));

        startApp();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Silent));
        QCOMPARE(m_modes->modes()[0].toMap()["fan"].toString(), QString("turbo"));

        // Choosing something else in the main window is still "Custom"
        m_modes->setFanPreset("silent");
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Custom));
    }

    void equalModesCanBeToldApart()
    {
        m_modes->setModeFan(ModeController::Silent, "balanced");
        m_modes->setModePower(ModeController::Silent, "balanced");
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        m_modes->setMode(ModeController::Silent);
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Silent));
    }

    void fnKeyWithChangedModes()
    {
        // Silent and Balanced both run the balanced profile: the quiet one
        // belongs to no mode any more
        m_modes->setModePower(ModeController::Silent, "balanced");
        settle();
        control("PressFnF5", {uint(DQuiet)});
        QTRY_COMPARE(m_modes->currentMode(), int(ModeController::Custom));
        settle();
        QCOMPARE(profile(), 0);
        QCOMPARE(m_modes->powerPreset(), QString("silent"));
        control("PressFnF5", {uint(DBalanced)});
        QTRY_COMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        settle();
        QCOMPARE(profile(), 1);
    }

    void readsBackWhatTheHardwareRuns()
    {
        QTemporaryDir hwmon;
        const QString dev = hwmon.path() + "/hwmon3/";
        QDir().mkpath(dev);
        auto put = [&](const QString &name, const QString &text) {
            QFile f(dev + name);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(text.toUtf8() + "\n");
        };
        m_modes->setHwmonRoot(hwmon.path());
        m_modes->checkHardware();
        QCOMPARE(m_modes->hardwareState(), QString());   // no such device

        put("name", "asus_custom_fan_curve");
        const FanCurveSet set = slot(1);
        int fan = 1;
        for (const FanCurve &curve : {set.cpu, set.gpu}) {
            const QString pwm = QStringLiteral("pwm%1_").arg(fan++);
            put(pwm + "enable", "1");
            for (int i = 0; i < curve.size(); ++i) {
                put(pwm + QStringLiteral("auto_point%1_temp").arg(i + 1), QString::number(curve[i].temp));
                put(pwm + QStringLiteral("auto_point%1_pwm").arg(i + 1), QString::number(curve[i].pwm));
            }
        }
        m_modes->checkHardware();
        QCOMPARE(m_modes->hardwareState(), QString("active"));
        put("pwm2_auto_point5_pwm", "1");
        m_modes->checkHardware();
        QCOMPARE(m_modes->hardwareState(), QString("different"));
        m_modes->setFanPreset("firmware");
        settle();
        m_modes->checkHardware();
        QCOMPARE(m_modes->hardwareState(), QString("different"));   // still enabled
        put("pwm1_enable", "2");
        put("pwm2_enable", "2");
        m_modes->checkHardware();
        QCOMPARE(m_modes->hardwareState(), QString("active"));
    }

    void ownFanPreset()
    {
        QSignalSpy errors(m_modes.get(), &ModeController::errorOccurred);
        const QString id = m_modes->createFanPreset(" Rendern ", "balanced");
        QVERIFY(id.startsWith("user-"));
        QCOMPARE(m_modes->fanPreset(), QString("balanced"));   // not switched to
        m_modes->editFanCurve(id, 0, movedCurve(id));
        settle();
        QVERIFY(slot(1).cpu[6].pwm != 252);
        QCOMPARE(m_modes->createFanPreset("rendern", "balanced"), QString());
        QCOMPARE(m_modes->createFanPreset("Turbo", "balanced"), QString());
        QCOMPARE(errors.size(), 2);

        m_modes->setFanPreset(id);
        settle();
        QCOMPARE(slot(1).cpu[6].pwm, 252);
        m_modes->deleteFanPreset(id);   // keeps running without the name
        settle();
        QCOMPARE(m_modes->fanPreset(), QString("custom"));
        QCOMPARE(slot(1).cpu[6].pwm, 252);
    }

    void deletingAMappedPresetRestoresTheMode()
    {
        const FanCurveSet balanced = slot(1);
        const QString fan = m_modes->createFanPreset("A", "turbo");
        const QString power = m_modes->createPowerPreset("B", "turbo");
        m_modes->setModeFan(ModeController::Balanced, fan);
        m_modes->setModePower(ModeController::Balanced, power);
        settle();
        QCOMPARE(profile(), 2);
        m_modes->deleteFanPreset(fan);
        m_modes->deletePowerPreset(power);
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QCOMPARE(profile(), 1);
        QVERIFY(slot(1) == balanced);
    }

    void limitsOfTheUsedPreset()
    {
        m_modes->setLimit("balanced", false, "ppt_pl2_sppt", 40);
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QVERIFY(tuning());
        QCOMPARE(limit("ppt_pl1_spl"), 40);    // pulled down: sustained <= boost
        QCOMPARE(limit("ppt_pl2_sppt"), 40);
        QCOMPARE(limit("ppt_pl3_fppt"), 80);

        m_modes->setMode(ModeController::Turbo);
        settle();
        QVERIFY(!tuning());
        m_modes->setMode(ModeController::Balanced);
        settle();
        QCOMPARE(limit("ppt_pl2_sppt"), 40);

        m_modes->setLimitsEnabled("balanced", false, false);
        settle();
        QVERIFY(!tuning());
    }

    void limitsNeedAFanCurve()
    {
        QSignalSpy errors(m_modes.get(), &ModeController::errorOccurred);
        m_modes->setModeFan(ModeController::Balanced, "firmware");
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QVERIFY(!slot(1).enabled);
        m_modes->setLimit("balanced", false, "ppt_pl1_spl", 30);
        settle();
        QCOMPARE(errors.size(), 1);
        QVERIFY(!tuning());
        QVERIFY(!m_modes->powerPresetData("balanced", false)["limitsEnabled"].toBool());

        // The other way round: with limits, the fans can't go back to firmware
        m_modes->setLimit("turbo", false, "ppt_pl1_spl", 30);
        m_modes->setModeFan(ModeController::Turbo, "firmware");
        QCOMPARE(m_modes->modes()[2].toMap()["fan"].toString(), QString("turbo"));
        m_modes->resetFanPreset("turbo");
        QCOMPARE(errors.size(), 3);
    }

    void limitsSurviveUnplugging()
    {
        const QString id = m_modes->createPowerPreset("Schneiden", "balanced");
        m_modes->setLimit(id, false, "ppt_pl1_spl", 45);
        m_modes->setPowerPreset(id);
        settle();
        QCOMPARE(limit("ppt_pl1_spl"), 45);

        plug(false);
        QVERIFY(!tuning());   // nothing chosen for battery: firmware limits
        QCOMPARE(m_modes->powerPreset(), id);
        // Now the ranges of both sources are known, also after a restart
        startApp();
        m_modes->setLimit(id, true, "ppt_pl1_spl", 99);
        settle();
        QCOMPARE(limit("ppt_pl1_spl"), 35);
        m_modes->setLimit(id, false, "ppt_pl1_spl", 50);   // for later

        plug(true);
        QVERIFY(tuning());
        QCOMPARE(limit("ppt_pl1_spl"), 50);
        QCOMPARE(m_modes->powerPreset(), id);
    }

    void asusdNoticesUnpluggingFirst()
    {
        m_modes->setLimit("balanced", false, "ppt_pl1_spl", 45);
        settle();
        for (bool ac : {false, true}) {
            m_battery = !ac;
            control("SetAc", {ac});   // only asusd's signal, no setOnBattery()
            QTRY_COMPARE(m_modes->onBattery(), !ac);
            QTest::qWait(60);
            settle();
            QCOMPARE(m_modes->powerPreset(), QString("balanced"));
            QCOMPARE(tuning(), ac);
        }
        QCOMPARE(limit("ppt_pl1_spl"), 45);
    }

    void modeChosenOnBatteryWinsAfterPluggingIn()
    {
        m_modes->setLimit("turbo", false, "ppt_pl1_spl", 45);
        m_modes->setMode(ModeController::Turbo);
        settle();
        QVERIFY(tuning());
        plug(false);
        m_modes->setMode(ModeController::Balanced);
        settle();
        plug(true);
        QVERIFY(!tuning());
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
    }

    void takesOverTheStateOfTheFirstVersion()
    {
        // Saved by the version before modes could be changed
        m_modes.reset();
        QSettings settings("g-helper-linux", "g-helper-linux");
        QJsonObject o = QJsonDocument::fromJson(settings.value("Modes/state").toString().toUtf8()).object();
        for (const char *key : {"version", "modes", "mode", "ranges"})
            o.remove(QLatin1String(key));
        o["powerPresets"] = QJsonArray();
        settings.setValue("Modes/state", QString::fromUtf8(QJsonDocument(o).toJson()));
        settings.sync();
        startApp();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QCOMPARE(m_modes->fanPresets().size(), 4);
        QCOMPARE(m_modes->powerPresets().size(), 3);
        QCOMPARE(m_modes->modes()[2].toMap()["fan"].toString(), QString("turbo"));
    }

    void fnKeySwitchesTheWholeMode()
    {
        const FanCurveSet balanced = slot(1), turbo = slot(2);
        m_modes->setFanPreset("silent");
        settle();
        control("PressFnF5", {uint(DPerformance)});
        QTRY_COMPARE(m_modes->currentMode(), int(ModeController::Turbo));
        settle();
        QVERIFY(slot(2) == turbo);
        QVERIFY(slot(1) == balanced);
    }

    void automaticSwitching()
    {
        QVERIFY(!m_modes->autoSwitch());
        plug(false);
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        m_modes->setAutoSwitch(true);
        settle();
        QCOMPARE(profile(), 0);
        plug(true);
        QCOMPARE(profile(), 1);
        m_modes->setModeOnAc(ModeController::Turbo);
        settle();
        QCOMPARE(profile(), 2);
        plug(false);
        QCOMPARE(profile(), 0);
    }

    void factoryReset()
    {
        m_modes->resetFanPreset("turbo");
        settle();
        QTest::qWait(700);   // the profile flips of asusd must not be adopted
        settle();
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        QCOMPARE(profile(), 1);
        QVERIFY(!slot(2).enabled);
        QCOMPARE(slot(2).cpu[2].pwm, 99);
        // Silent fans with a firmware controlled preset still mean its curve
        m_modes->setFanPreset("turbo");
        settle();
        QVERIFY(slot(1).enabled);
        QCOMPARE(slot(1).cpu[2].pwm, 99);
    }

    void failedSwitchShowsTheRealState()
    {
        QSignalSpy errors(m_client.get(), &AsusdClient::errorOccurred);
        control("RejectProfile", {true});
        m_modes->setMode(ModeController::Turbo);
        settle();
        QCOMPARE(errors.size(), 1);
        QCOMPARE(m_modes->currentMode(), int(ModeController::Balanced));
        control("TakeWrites");
        QTest::qWait(700);
        QCOMPARE(control("TakeWrites").toStringList(), QStringList());   // no retry loop
    }

    void lastOfManyClicksWins()
    {
        for (int mode : {2, 0, 1, 2, 0})
            m_modes->setMode(mode);
        settle();
        QCOMPARE(profile(), 0);
        QCOMPARE(m_modes->currentMode(), int(ModeController::Silent));
    }

    void survivesARestartOfAsusd()
    {
        m_mock->kill();
        m_mock->waitForFinished();
        QTRY_VERIFY(!m_modes->isAvailable());
        m_mock->start("python3", {QStringLiteral(MOCK_ASUSD)});
        QTRY_VERIFY_WITH_TIMEOUT(m_modes->isAvailable(), 10000);
        settle();
        m_modes->setMode(ModeController::Turbo);
        settle();
        QCOMPARE(profile(), 2);
    }
};

int main(int argc, char *argv[])
{
    // Never talk to the real daemon
    if (qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS").isEmpty()
        || qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") != qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS")) {
        qCritical("Run this through tests/private_bus.sh");
        return 1;
    }
    QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    QCoreApplication app(argc, argv);
    TestModes test;

    // Every test starts its own mock. SHARD=1/4 runs a quarter of the tests,
    // so that ctest can run the parts side by side.
    const QStringList shard = qEnvironmentVariable("SHARD", "1/1").split('/');
    QStringList args = app.arguments();
    int index = 0;
    for (int i = 0; i < test.metaObject()->methodCount(); ++i) {
        const QMetaMethod m = test.metaObject()->method(i);
        if (m.enclosingMetaObject() != test.metaObject() || m.name() == "init" || m.name() == "cleanup")
            continue;
        if (index++ % shard.at(1).toInt() == shard.at(0).toInt() - 1)
            args << m.name();
    }
    return QTest::qExec(&test, args);
}

#include "tst_modes.moc"
