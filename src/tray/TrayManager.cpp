#include "TrayManager.h"
#include "ModeController.h"
#include "GpuController.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QIcon>

TrayManager::TrayManager(ModeController *modeController,
                        GpuController *gpuController,
                        QObject *parent)
    : QObject(parent)
    , m_menu(new QMenu())
    , m_modeController(modeController)
    , m_gpuController(gpuController)
{
    createMenu();

    m_waitTimer.setInterval(2000);
    connect(&m_waitTimer, &QTimer::timeout, this, &TrayManager::showIcon);

    connect(m_modeController, &ModeController::currentModeChanged,
            this, &TrayManager::onModeChanged);
    connect(m_gpuController, &GpuController::currentModeChanged,
            this, &TrayManager::onGpuModeChanged);
    connect(m_gpuController, &GpuController::supportedModesChanged,
            this, &TrayManager::updateGpuActions);
    connect(m_gpuController, &GpuController::availableChanged,
            this, &TrayManager::updateGpuActions);

    updateTooltip();
}

TrayManager::~TrayManager()
{
    delete m_trayIcon;
    delete m_menu;
}

bool TrayManager::isVisible() const
{
    // Without a system tray (e.g. GNOME without AppIndicator extension) the
    // icon is never shown, so the window must not hide into it.
    return m_wanted && m_trayIcon && m_trayIcon->isVisible() && isTrayReady();
}

void TrayManager::setVisible(bool visible)
{
    if (m_wanted == visible)
        return;

    m_wanted = visible;
    if (visible) {
        showIcon();
    } else {
        m_waitTimer.stop();
        if (m_trayIcon)
            m_trayIcon->hide();
        emit visibleChanged(false);
    }
}

void TrayManager::showMessage(const QString &title, const QString &message, int icon, int msecs)
{
    if (m_trayIcon)
        m_trayIcon->showMessage(title, message, static_cast<QSystemTrayIcon::MessageIcon>(icon), msecs);
}

bool TrayManager::isTrayReady()
{
    QDBusMessage get = QDBusMessage::createMethodCall(
        "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties", "Get");
    get << QStringLiteral("org.kde.StatusNotifierWatcher") << QStringLiteral("IsStatusNotifierHostRegistered");
    const QDBusReply<QDBusVariant> reply = QDBusConnection::sessionBus().call(get, QDBus::Block, 1000);
    return reply.isValid() && reply.value().variant().toBool();
}

// GNOME's tray is an extension that may start after this app at login. The icon
// must not be created before that: Qt decides only once which kind of tray it
// uses, and under X11 it would fall back to a legacy (XEmbed) icon. Docking such
// a window has crashed GNOME Shell, and with it the whole session.
void TrayManager::showIcon()
{
    if (!m_wanted)
        return;
    if (!isTrayReady()) {
        m_waitTimer.start();
        return;
    }
    m_waitTimer.stop();

    if (!m_trayIcon) {
        m_trayIcon = new QSystemTrayIcon(QIcon(":/icons/g-helper.svg"));
        m_trayIcon->setContextMenu(m_menu);
        connect(m_trayIcon, &QSystemTrayIcon::activated, this, &TrayManager::onActivated);
        updateTooltip();
    }
    m_trayIcon->show();
    emit visibleChanged(isVisible());
}

void TrayManager::createMenu()
{
    // Performance submenu
    m_perfMenu = m_menu->addMenu(tr("Mode"));

    for (int mode : {ModeController::Silent, ModeController::Balanced, ModeController::Turbo, ModeController::Custom}) {
        QAction *action = m_perfMenu->addAction(m_modeController->modeName(mode));
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, mode]() {
            m_modeController->setMode(mode);
            // QAction::triggered toggles the check mark; restore the real state
            onModeChanged(m_modeController->currentMode());
        });
        m_modeActions << action;
    }

    // GPU submenu
    m_gpuMenu = m_menu->addMenu(tr("GPU Mode"));

    m_ecoAction = m_gpuMenu->addAction(tr("Eco (Integrated)"));
    m_ecoAction->setCheckable(true);
    connect(m_ecoAction, &QAction::triggered, this, &TrayManager::setEcoMode);

    m_standardAction = m_gpuMenu->addAction(tr("Standard (Hybrid)"));
    m_standardAction->setCheckable(true);
    connect(m_standardAction, &QAction::triggered, this, &TrayManager::setStandardMode);

    m_ultimateAction = m_gpuMenu->addAction(tr("Ultimate (Dedicated)"));
    m_ultimateAction->setCheckable(true);
    connect(m_ultimateAction, &QAction::triggered, this, &TrayManager::setUltimateMode);

    m_optimizedAction = m_gpuMenu->addAction(tr("Optimized (Auto)"));
    m_optimizedAction->setCheckable(true);
    connect(m_optimizedAction, &QAction::triggered, this, &TrayManager::setOptimizedMode);

    m_menu->addSeparator();

    // Show window action
    m_showAction = m_menu->addAction(tr("Show G-Helper"));
    connect(m_showAction, &QAction::triggered, this, &TrayManager::showWindowRequested);

    // Quit action
    m_quitAction = m_menu->addAction(tr("Quit"));
    connect(m_quitAction, &QAction::triggered, this, &TrayManager::quitRequested);

    // Set initial states
    onModeChanged(m_modeController->currentMode());
    onGpuModeChanged(m_gpuController->currentMode());
    updateGpuActions();
}

void TrayManager::updateTooltip()
{
    QString tooltip = QString("G-Helper Linux\n%1 | %2")
        .arg(m_modeController->currentModeName())
        .arg(m_gpuController->currentModeName());
    if (m_trayIcon)
        m_trayIcon->setToolTip(tooltip);
}

void TrayManager::onActivated(QSystemTrayIcon::ActivationReason reason)
{
    if (reason == QSystemTrayIcon::DoubleClick ||
        reason == QSystemTrayIcon::Trigger) {
        emit trayClicked();
    }
}

void TrayManager::onModeChanged(int mode)
{
    for (int i = 0; i < m_modeActions.size(); ++i)
        m_modeActions[i]->setChecked(i == mode);
    m_modeActions[ModeController::Custom]->setEnabled(m_modeController->hasCustomMode());
    updateTooltip();
}

void TrayManager::onGpuModeChanged(int mode)
{
    m_ecoAction->setChecked(mode == GpuController::Eco);
    m_standardAction->setChecked(mode == GpuController::Standard);
    m_ultimateAction->setChecked(mode == GpuController::Ultimate);
    m_optimizedAction->setChecked(mode == GpuController::Optimized);
    updateTooltip();
}

void TrayManager::updateGpuActions()
{
    const bool available = m_gpuController->isAvailable();
    m_ecoAction->setVisible(m_gpuController->isModeSupported(GpuController::Eco));
    m_standardAction->setVisible(m_gpuController->isModeSupported(GpuController::Standard));
    m_ultimateAction->setVisible(m_gpuController->isModeSupported(GpuController::Ultimate));
    m_optimizedAction->setVisible(m_gpuController->isModeSupported(GpuController::Optimized));
    m_gpuMenu->setEnabled(available);
    // QAction::triggered toggles the check mark; restore the real state
    onGpuModeChanged(m_gpuController->currentMode());
}

void TrayManager::setEcoMode()
{
    emit gpuModeRequested(GpuController::Eco);
    onGpuModeChanged(m_gpuController->currentMode());
}

void TrayManager::setStandardMode()
{
    emit gpuModeRequested(GpuController::Standard);
    onGpuModeChanged(m_gpuController->currentMode());
}

void TrayManager::setUltimateMode()
{
    emit gpuModeRequested(GpuController::Ultimate);
    onGpuModeChanged(m_gpuController->currentMode());
}

void TrayManager::setOptimizedMode()
{
    emit gpuModeRequested(GpuController::Optimized);
    onGpuModeChanged(m_gpuController->currentMode());
}
