#ifndef XEMBEDTRAYICON_H
#define XEMBEDTRAYICON_H

#include <QWidget>
#include <QIcon>

// Classic X11 system tray icon (XEmbed protocol).
//
// Qt always prefers StatusNotifierItem (D-Bus) icons when a watcher is
// running. GNOME's AppIndicator extension opens the menu on a single left
// click of such icons and only activates the app on a double click. Icons
// docked into the legacy tray receive the mouse clicks directly, so a single
// click can open G-Helper like on Windows.
class XEmbedTrayIcon : public QWidget
{
    Q_OBJECT

public:
    explicit XEmbedTrayIcon(QWidget *parent = nullptr);

    // true if running on X11 and a legacy tray (_NET_SYSTEM_TRAY_Sn) exists
    static bool isAvailable();

    void setIcon(const QIcon &icon);
    // Docks the icon into the tray; returns false if that's not possible
    bool dock();

signals:
    void leftClicked();
    void middleClicked();
    void contextMenuRequested(const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    QIcon m_icon;
};

#endif // XEMBEDTRAYICON_H
