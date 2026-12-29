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

const isOurs = window => window.get_wm_class() === APP_ID &&
    [Meta.WindowType.NORMAL, Meta.WindowType.DIALOG].includes(window.get_window_type());
// The other one is the editor
const isMain = window => window.get_title()?.startsWith('G-Helper');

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
        if (!window || !isOurs(window))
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
        // An editor that stayed open makes room for the main window
        if (isMain(window))
            this._others(window).filter(other => this._isInPlace(other)).forEach(other => this._place(other));
    }

    // The window grows and shrinks with its content
    _onSizeChanged(window) {
        if (this._isInPlace(window))
            this._place(window);
    }

    _others(window) {
        return [...this._windows.keys()].filter(other => other !== window);
    }

    // Not moved away by the user
    _isInPlace(window) {
        const {x, y} = this._windows.get(window);
        const frame = window.get_frame_rect();
        return frame.x === x && frame.y === y;
    }

    _place(window) {
        if (window.is_maximized?.() || window.is_fullscreen())
            return;
        const area = window.get_work_area_for_monitor(Main.layoutManager.primaryIndex);
        const {width} = window.get_frame_rect();
        let x = area.x + area.width - width - PADDING;
        let y = area.y + PADDING;

        const main = isMain(window) ? null : this._others(window).find(isMain);
        if (main && !main.minimized) {
            const frame = main.get_frame_rect();
            const space = main.get_work_area_current_monitor();
            y = frame.y;
            x = frame.x - PADDING - width;
            if (x < space.x)   // no room on the left
                x = Math.min(frame.x + frame.width + PADDING, space.x + space.width - width);
        }
        x = Math.max(area.x, x);
        Object.assign(this._windows.get(window), {x, y});
        window.move_frame(true, x, y);
    }
}
