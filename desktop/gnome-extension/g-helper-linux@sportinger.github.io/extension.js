// Two things an app can't do itself in GNOME on Wayland: open its window with a
// single click on the tray icon (the AppIndicator extension always shows the
// menu) and decide where the window appears.
import Clutter from 'gi://Clutter';
import Meta from 'gi://Meta';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const APP_ID = 'g-helper-linux';
const ICON_ID = 'G-Helper Linux';
const PADDING = 12;

// Not the editor or dialogs
function isMainWindow(window) {
    return window.get_wm_class() === APP_ID && window.get_window_type() === Meta.WindowType.NORMAL &&
        !window.get_transient_for() && window.get_title()?.startsWith('G-Helper');
}

export default class GHelperExtension extends Extension {
    enable() {
        this._lastPress = 0;
        this._windows = new Map();   // window -> {signals, x, y}
        // On the panel instead of the icon: that comes and goes with the app
        this._panelSignal = Main.panel.connect('captured-event', (_panel, event) => this._onPanelEvent(event));
        this._mapSignal = global.window_manager.connect('map', (_wm, actor) => this._onMap(actor.meta_window));
    }

    disable() {
        Main.panel.disconnect(this._panelSignal);
        global.window_manager.disconnect(this._mapSignal);
        for (const [window, {signals}] of this._windows)
            signals.forEach(id => window.disconnect(id));
        this._windows = null;
    }

    _onPanelEvent(event) {
        const press = event.type() === Clutter.EventType.BUTTON_PRESS && event.get_button() === Clutter.BUTTON_PRIMARY;
        if (!press && event.type() !== Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_PROPAGATE;

        let actor = global.stage.get_event_actor(event);
        while (actor && actor._indicator?.id !== ICON_ID)
            actor = actor.get_parent();
        if (typeof actor?._indicator.open !== 'function' || actor.menu?.isOpen)
            return Clutter.EVENT_PROPAGATE;

        // The second press of a double click must not close the window again
        const time = event.get_time();
        if (time - this._lastPress > Clutter.Settings.get_default().double_click_time) {
            const [x, y] = event.get_coords();
            actor._indicator.open(x, y, time);
        }
        this._lastPress = time;
        return Clutter.EVENT_STOP;
    }

    _onMap(window) {
        if (!window || !isMainWindow(window))
            return;
        if (!this._windows.has(window)) {
            this._windows.set(window, {
                signals: [
                    window.connect('size-changed', () => this._onSizeChanged(window)),
                    window.connect('unmanaged', () => this._windows.delete(window)),
                ],
            });
        }
        this._place(window);
    }

    // The window grows and shrinks with its content. Stays in the corner unless
    // it was moved away.
    _onSizeChanged(window) {
        const {x, y} = this._windows.get(window);
        const frame = window.get_frame_rect();
        if (frame.x === x && frame.y === y)
            this._place(window);
    }

    _place(window) {
        if (window.is_maximized?.() || window.is_fullscreen())
            return;
        const area = window.get_work_area_for_monitor(Main.layoutManager.primaryIndex);
        const frame = window.get_frame_rect();
        const x = Math.max(area.x, area.x + area.width - frame.width - PADDING);
        const y = area.y + PADDING;
        Object.assign(this._windows.get(window), {x, y});
        window.move_frame(true, x, y);
    }
}
