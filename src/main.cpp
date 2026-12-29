#include <QApplication>
#include <QCommandLineParser>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QIcon>
#include <QScreen>
#include <QWindow>
#include <QDebug>
#include <QQuickWindow>
#include <QTimer>

using namespace Qt::StringLiterals;

#include "core/Settings.h"
#include "core/Notifications.h"
#include "core/PowerSupply.h"
#include "core/SingleInstance.h"
#include "dbus/DBusWatcher.h"
#include "dbus/AsusdClient.h"
#include "dbus/SuperGfxClient.h"
#include "controllers/ModeController.h"
#include "controllers/GpuController.h"
#include "controllers/BatteryController.h"
#include "controllers/AuraController.h"
#include "controllers/SystemMonitor.h"
#include "controllers/SlashController.h"
#include "controllers/GpuAppManager.h"
#include "tray/TrayManager.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    app.setApplicationName("G-Helper Linux");
    app.setApplicationVersion("0.1.0");
    app.setOrganizationName("g-helper-linux");
    app.setOrganizationDomain("github.com/g-helper-linux");
    app.setWindowIcon(QIcon(":/icons/g-helper.svg"));
    // Lets the desktop match the window to g-helper-linux.desktop (dock icon)
    app.setDesktopFileName("g-helper-linux");

    QCommandLineParser parser;
    parser.setApplicationDescription("ASUS ROG laptop control");
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption minimizedOption("minimized", "Start hidden in the system tray.");
    parser.addOption(minimizedOption);
    parser.process(app);

    const QString screenshotPath = qEnvironmentVariable("GHELPER_SCREENSHOT");

    SingleInstance instance;
    if (screenshotPath.isEmpty() && !instance.acquire()) {
        // --minimized comes from the autostart: nothing to show then
        if (!parser.isSet(minimizedOption) && !SingleInstance::activateOther())
            qWarning() << "G-Helper is already running but doesn't respond";
        return 0;
    }

    QQuickStyle::setStyle("Basic");

    // Initialize core components
    Settings settings;
    settings.refreshAutostartEntry();
    Notifications notifications;
    DBusWatcher dbusWatcher;

    // Initialize D-Bus clients (they reconnect on their own when the
    // daemons are restarted)
    AsusdClient asusdClient;
    SuperGfxClient superGfxClient;

    // Initialize controllers
    ModeController modeController(&asusdClient, []() { return !PowerSupply::isOnAc(); });
    GpuController gpuController(&superGfxClient, &asusdClient);
    BatteryController batteryController(&asusdClient);
    AuraController auraController(&asusdClient);
    SystemMonitor systemMonitor;
    SlashController slashController(&asusdClient);
    GpuAppManager gpuAppManager(&systemMonitor);

    // Every error is shown exactly once in the UI
    QObject::connect(&asusdClient, &AsusdClient::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&superGfxClient, &SuperGfxClient::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&modeController, &ModeController::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&gpuController, &GpuController::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&batteryController, &BatteryController::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&auraController, &AuraController::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&slashController, &SlashController::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&gpuAppManager, &GpuAppManager::errorOccurred, &notifications, &Notifications::reportError);
    QObject::connect(&gpuAppManager, &GpuAppManager::info, &notifications, &Notifications::reportInfo);

    // GPU "Optimized" mode follows the power source
    QObject::connect(&systemMonitor, &SystemMonitor::onBatteryChanged,
                     &gpuController, &GpuController::setOnBattery);
    QObject::connect(&systemMonitor, &SystemMonitor::onBatteryChanged,
                     &modeController, &ModeController::setOnBattery);

    // Initialize tray manager
    TrayManager trayManager(&modeController, &gpuController);
    trayManager.setVisible(settings.showTrayIcon());
    QObject::connect(&settings, &Settings::showTrayIconChanged, &trayManager, [&]() {
        trayManager.setVisible(settings.showTrayIcon());
    });

    QObject::connect(&gpuAppManager, &GpuAppManager::autoPinned, &trayManager, [&](const QString &name) {
        trayManager.showMessage(QObject::tr("NVIDIA only on demand"),
                                QObject::tr("%1 keeps the NVIDIA GPU awake. It uses the integrated GPU from its next start on. "
                                            "You can allow it under \"Apps\".").arg(name),
                                QSystemTrayIcon::Information, 10000);
    });

    // Keep running in the tray when the window is closed/hidden
    // (Main.qml quits explicitly when there is no tray icon)
    app.setQuitOnLastWindowClosed(false);

    // Setup QML engine
    QQmlApplicationEngine engine;
    engine.addImportPath("qrc:/");

    // Register singletons
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "Settings", &settings);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "Notifications", &notifications);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "DBusWatcher", &dbusWatcher);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "ModeController", &modeController);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "GpuController", &gpuController);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "BatteryController", &batteryController);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "AuraController", &auraController);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "SystemMonitor", &systemMonitor);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "SlashController", &slashController);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "GpuAppManager", &gpuAppManager);
    qmlRegisterSingletonInstance("GHelperLinux", 1, 0, "TrayManager", &trayManager);

    // Device name for the window title, e.g. "ROG Zephyrus G14 GA403WW"
    const QString deviceName = QStringList{
        PowerSupply::readAttribute("/sys/class/dmi/id", "product_family"),
        PowerSupply::readAttribute("/sys/class/dmi/id", "board_name")
    }.join(' ').trimmed();
    engine.rootContext()->setContextProperty("deviceName", deviceName);
    engine.rootContext()->setContextProperty("appVersion", app.applicationVersion());

    // Load main QML
    const QUrl url(u"qrc:/GHelperLinux/qml/Main.qml"_s);

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
        &app, []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);

    engine.load(url);

    if (engine.rootObjects().isEmpty())
        return -1;

    QObject *rootObject = engine.rootObjects().first();
    QWindow *window = qobject_cast<QWindow*>(rootObject);

    // In the corner of the screen where the tray usually is: next to the panel,
    // on the right. On Wayland only the GNOME extension can do this.
    auto positionWindow = [window]() {
        if (!window) return;
        QScreen *screen = window->screen() ? window->screen() : QGuiApplication::primaryScreen();
        if (screen) {
            const QRect availableGeometry = screen->availableGeometry();
            const int x = availableGeometry.right() - window->width() - 12;
            const bool panelOnTop = availableGeometry.top() > screen->geometry().top();
            const int y = panelOnTop ? availableGeometry.top() + 12
                                     : availableGeometry.bottom() - window->height() - 12;
            window->setPosition(x, y);
        }
    };

    positionWindow();

    // Reposition when shown from tray
    QObject::connect(&trayManager, &TrayManager::showWindowRequested, positionWindow);

    // A second start brings this window to the front
    QObject::connect(&instance, &SingleInstance::activated, &trayManager, &TrayManager::requestShowWindow);

    // Read sensors only while someone is looking
    auto updateActivity = [&]() {
        // The preset window can stay open without the main window
        bool visible = false;
        for (QWindow *w : QGuiApplication::topLevelWindows())
            visible = visible || (qobject_cast<QQuickWindow *>(w) && w->isVisible() && w->visibility() != QWindow::Minimized);
        systemMonitor.setActive(visible);
        batteryController.setActive(visible);
        if (visible) {
            modeController.refresh();
            gpuController.refresh();
        }
    };
    if (window)
        QObject::connect(window, &QWindow::visibilityChanged, &systemMonitor, updateActivity);
    QObject::connect(&app, &QGuiApplication::focusWindowChanged, &systemMonitor, updateActivity);
    updateActivity();
    systemMonitor.start();

    // Start hidden only if there is a tray icon to bring the window back. At
    // login the tray may need a moment to appear.
    const bool startHidden = (parser.isSet(minimizedOption) || settings.startMinimized()) && settings.showTrayIcon();
    if (window && !startHidden) {
        window->show();
    } else if (window) {
        QTimer::singleShot(20000, &trayManager, [&trayManager]() {
            if (!trayManager.isVisible())
                trayManager.requestShowWindow();
        });
    }

    // Development aid: GHELPER_SCREENSHOT=/path/shot.png renders the main
    // window into a PNG after it has loaded its data, then exits.
    // Use with QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software.
    if (!screenshotPath.isEmpty()) {
        if (window)
            window->show();
        // GHELPER_OPEN=<objectName> opens a dialog/popup before the shot
        const QString openName = qEnvironmentVariable("GHELPER_OPEN");
        if (!openName.isEmpty()) {
            QTimer::singleShot(2000, &app, [rootObject, openName]() {
                // "tuning0" to "tuning2": modes, fans, power in the editor
                if (openName.startsWith(QLatin1String("tuning")))
                    QMetaObject::invokeMethod(rootObject, "openTuning", Q_ARG(QVariant, openName.right(1).toInt()));
                else if (QObject *popup = rootObject->findChild<QObject *>(openName))
                    QMetaObject::invokeMethod(popup, "open");
            });
        }
        QTimer::singleShot(3000, &app, [window, screenshotPath]() {
            QWindow *shown = window;
            for (QWindow *w : QGuiApplication::topLevelWindows()) {
                if (w != window && w->isVisible() && qobject_cast<QQuickWindow *>(w))
                    shown = w;
            }
            if (auto *quickWindow = qobject_cast<QQuickWindow *>(shown))
                quickWindow->grabWindow().save(screenshotPath);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
