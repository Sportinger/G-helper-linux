#ifndef TRAYMANAGER_H
#define TRAYMANAGER_H

#include <QObject>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QAction>
#include <QList>
#include <QTimer>

class ModeController;
class GpuController;

class TrayManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool visible READ isVisible WRITE setVisible NOTIFY visibleChanged)

public:
    explicit TrayManager(ModeController *modeController,
                        GpuController *gpuController,
                        QObject *parent = nullptr);
    ~TrayManager() override;

    bool isVisible() const;
    void setVisible(bool visible);

    Q_INVOKABLE void showMessage(const QString &title, const QString &message,
                                 int icon = 0, int msecs = 5000);
    Q_INVOKABLE void requestShowWindow() { emit showWindowRequested(); }

signals:
    void visibleChanged(bool visible);
    void showWindowRequested();
    // Tray icon activated (GNOME: double click): QML shows or hides the window
    void trayClicked();
    void quitRequested();
    // GPU switches go through the UI so it can ask for confirmation first
    void gpuModeRequested(int mode);

private slots:
    void onActivated(QSystemTrayIcon::ActivationReason reason);
    void onModeChanged(int mode);
    void onGpuModeChanged(int mode);

    // GPU mode actions
    void setEcoMode();
    void setStandardMode();
    void setUltimateMode();
    void setOptimizedMode();
    void updateGpuActions();

private:
    static bool isTrayReady();
    void showIcon();
    void createMenu();
    void updateTooltip();

    QSystemTrayIcon *m_trayIcon = nullptr;   // created when the tray is ready
    QTimer m_waitTimer;
    bool m_wanted = false;
    QMenu *m_menu;

    // Mode submenu, indexed by ModeController::Mode
    QMenu *m_perfMenu;
    QList<QAction *> m_modeActions;

    // GPU submenu
    QMenu *m_gpuMenu;
    QAction *m_ecoAction;
    QAction *m_standardAction;
    QAction *m_ultimateAction;
    QAction *m_optimizedAction;

    // Other actions
    QAction *m_showAction;
    QAction *m_quitAction;

    ModeController *m_modeController;
    GpuController *m_gpuController;
};

#endif // TRAYMANAGER_H
