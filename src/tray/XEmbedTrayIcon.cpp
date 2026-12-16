#include "XEmbedTrayIcon.h"
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QDebug>
#include <xcb/xcb.h>
#include <cstring>

namespace {

xcb_connection_t *xcbConnection()
{
    if (QGuiApplication::platformName() != QLatin1String("xcb"))
        return nullptr;
    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    return x11 ? x11->connection() : nullptr;
}

xcb_atom_t internAtom(xcb_connection_t *c, const char *name)
{
    xcb_intern_atom_reply_t *reply =
        xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, std::strlen(name), name), nullptr);
    const xcb_atom_t atom = reply ? reply->atom : xcb_atom_t(XCB_ATOM_NONE);
    free(reply);
    return atom;
}

xcb_window_t trayOwner(xcb_connection_t *c)
{
    // Default screen: Qt's xcb connection uses screen 0 on single-screen X setups
    const xcb_atom_t selection = internAtom(c, "_NET_SYSTEM_TRAY_S0");
    if (selection == XCB_ATOM_NONE)
        return XCB_WINDOW_NONE;
    xcb_get_selection_owner_reply_t *reply =
        xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, selection), nullptr);
    const xcb_window_t owner = reply ? reply->owner : xcb_window_t(XCB_WINDOW_NONE);
    free(reply);
    return owner;
}

}

XEmbedTrayIcon::XEmbedTrayIcon(QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint | Qt::BypassWindowManagerHint)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_AlwaysShowToolTips);
    setAttribute(Qt::WA_QuitOnClose, false);
    const QSize size(22, 22);
    setMinimumSize(size);
    resize(size);
}

bool XEmbedTrayIcon::isAvailable()
{
    xcb_connection_t *c = xcbConnection();
    return c && trayOwner(c) != XCB_WINDOW_NONE;
}

void XEmbedTrayIcon::setIcon(const QIcon &icon)
{
    m_icon = icon;
    update();
}

bool XEmbedTrayIcon::dock()
{
    xcb_connection_t *c = xcbConnection();
    if (!c)
        return false;
    const xcb_window_t owner = trayOwner(c);
    if (owner == XCB_WINDOW_NONE)
        return false;

    const xcb_window_t window = static_cast<xcb_window_t>(winId());

    // _XEMBED_INFO: protocol version 0, flags XEMBED_MAPPED
    const xcb_atom_t xembedInfo = internAtom(c, "_XEMBED_INFO");
    const uint32_t info[2] = {0, 1};
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, xembedInfo, xembedInfo, 32, 2, info);

    // Ask the tray to embed our window (SYSTEM_TRAY_REQUEST_DOCK = 0)
    xcb_client_message_event_t event;
    std::memset(&event, 0, sizeof(event));
    event.response_type = XCB_CLIENT_MESSAGE;
    event.window = owner;
    event.type = internAtom(c, "_NET_SYSTEM_TRAY_OPCODE");
    event.format = 32;
    event.data.data32[0] = XCB_CURRENT_TIME;
    event.data.data32[1] = 0;
    event.data.data32[2] = window;
    xcb_send_event(c, 0, owner, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&event));
    xcb_flush(c);

    qDebug() << "XEmbedTrayIcon: docked into the legacy system tray";
    return true;
}

void XEmbedTrayIcon::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    // Square icon centred in whatever size the tray gives us
    const int side = qMin(width(), height()) - 2;
    const QRect target((width() - side) / 2, (height() - side) / 2, side, side);
    m_icon.paint(&painter, target);
}

void XEmbedTrayIcon::mouseReleaseEvent(QMouseEvent *event)
{
    if (!rect().contains(event->position().toPoint()))
        return;
    switch (event->button()) {
        case Qt::LeftButton: emit leftClicked(); break;
        case Qt::MiddleButton: emit middleClicked(); break;
        case Qt::RightButton: emit contextMenuRequested(event->globalPosition().toPoint()); break;
        default: break;
    }
}
