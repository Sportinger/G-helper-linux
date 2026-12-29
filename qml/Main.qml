import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import GHelperLinux
import "theme"
import "components"
import "dialogs"

ApplicationWindow {
    id: window

    // Shown from C++ (unless started minimized), which also positions it
    visible: false
    title: deviceName !== "" ? "G-Helper — " + deviceName : "G-Helper"
    color: Theme.background

    // The window is exactly as tall as its content, like G-Helper on
    // Windows. Only on very small screens does the content scroll.
    readonly property int fittedHeight: Math.min(content.implicitHeight, Screen.desktopAvailableHeight - 40)
    width: 470
    height: fittedHeight
    minimumWidth: 470
    maximumWidth: 470
    minimumHeight: fittedHeight
    maximumHeight: fittedHeight

    onClosing: function(close) {
        if (Settings.minimizeToTray && TrayManager.visible) {
            close.accepted = false
            window.hide()
        } else {
            Qt.quit()
        }
    }

    function showWindow() {
        window.show()
        window.raise()
        window.requestActivate()
    }

    // Asks for confirmation if the switch needs a reboot
    function requestGpuMode(mode) {
        // Clicking the current mode while a switch is pending cancels it
        if (mode === GpuController.currentMode && !GpuController.switchPending)
            return
        var warning = GpuController.confirmationText(mode)
        if (warning !== "") {
            gpuConfirmDialog.targetMode = mode
            gpuConfirmDialog.message = warning
            showWindow()
            gpuConfirmDialog.open()
        } else {
            GpuController.setMode(mode)
        }
    }

    function openTuning(page) {
        tuningLoader.active = true
        tuningLoader.item.open(window.x, window.y, page)
    }

    function indexOfId(presets, id) {
        for (var i = 0; i < presets.length; i++) {
            if (presets[i].id === id)
                return i
        }
        return -1
    }

    // What the dGPU really does. "Off" is only claimed if it has no power.
    function dgpuText() {
        if (SystemMonitor.dgpuState === "")
            return qsTr("dGPU off")
        if (SystemMonitor.dgpuState !== "active")
            return SystemMonitor.dgpuPowered ? qsTr("dGPU asleep, but still powered")
                                             : qsTr("dGPU off (0 W), wakes up on demand")
        var line = qsTr("dGPU on")
        if (SystemMonitor.dgpuUsage > 0)
            line += " · " + Math.round(SystemMonitor.dgpuUsage) + "%"
        if (SystemMonitor.dgpuUserNames !== "")
            line += " · " + qsTr("kept awake by %1").arg(SystemMonitor.dgpuUserNames)
        return line
    }

    function gpuColor(mode) {
        switch (mode) {
            case 0: return Theme.colorEco
            case 1: return Theme.colorStandard
            case 2: return Theme.colorTurbo
            default: return Theme.colorEco
        }
    }

    // GPU mode as G-Helper describes it in the section header
    function gpuModeText() {
        if (!GpuController.available)
            return qsTr("unavailable")
        switch (GpuController.currentMode) {
            case 0: return qsTr("iGPU only")
            case 1: return qsTr("iGPU + dGPU")
            case 2: return qsTr("dGPU exclusive")
            case 3: return GpuController.currentModeName
            default: return GpuController.currentModeName
        }
    }

    Connections {
        target: TrayManager
        function onShowWindowRequested() { showWindow() }
        // The tray icon toggles the window like on Windows
        function onTrayClicked() {
            if (window.visible && window.active)
                window.hide()
            else
                TrayManager.requestShowWindow()
        }
        function onQuitRequested() { Qt.quit() }
        function onGpuModeRequested(mode) { requestGpuMode(mode) }
    }

    Connections {
        target: GpuController
        // Switches triggered from the tray while the window is hidden
        function onSwitchPendingChanged(pending) {
            if (pending && !window.visible)
                TrayManager.showMessage(qsTr("GPU mode"), GpuController.pendingText)
        }
        function onUserActionRequired(message) {
            gpuActionDialog.message = message
            if (window.visible)
                gpuActionDialog.open()
            else
                TrayManager.showMessage(qsTr("GPU mode"), message)
        }
    }

    Connections {
        target: Notifications
        function onError(message) { errorToast.show(message, Theme.error) }
        function onInfo(message) { errorToast.show(message, Theme.accentDark) }
    }

    // ------------------------------------------------------------------
    // Content
    // ------------------------------------------------------------------

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: content.implicitHeight
        interactive: contentHeight > height
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: content
            width: parent.width
            spacing: 0

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: 12
                spacing: 10

                // === Mode: fans + power together ===
                Card {
                    SectionHeader {
                        iconSource: "qrc:/icons/section-mode.svg"
                        title: qsTr("Mode: %1").arg(ModeController.currentModeName)
                        info: qsTr("CPU %1° · %2 RPM").arg(SystemMonitor.cpuTemp).arg(SystemMonitor.cpuFanRpm)
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Repeater {
                            model: [
                                { icon: "qrc:/icons/mode-silent.svg", color: Theme.colorEco },
                                { icon: "qrc:/icons/mode-balanced.svg", color: Theme.colorStandard },
                                { icon: "qrc:/icons/mode-turbo.svg", color: Theme.colorTurbo },
                                { icon: "qrc:/icons/mode-fans.svg", color: Theme.colorCustom }
                            ]
                            delegate: ModeTile {
                                required property var modelData
                                required property int index
                                label: ModeController.modeName(index)
                                iconSource: modelData.icon
                                selected: ModeController.available && ModeController.currentMode === index
                                selectedColor: modelData.color
                                tileEnabled: ModeController.available
                                tooltip: ModeController.modeDescription(index)
                                onClicked: {
                                    // No own combination yet: go and make one
                                    if (index === 3 && !ModeController.hasCustomMode)
                                        openTuning(0)
                                    else
                                        ModeController.setMode(index)
                                }
                            }
                        }
                    }

                    // Both halves of a mode on their own
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        enabled: ModeController.available

                        Label {
                            text: qsTr("Fans")
                            font.pixelSize: 13
                            color: Theme.textSecondary
                            visible: ModeController.fansAvailable
                        }
                        DarkCombo {
                            objectName: "fanCombo"
                            visible: ModeController.fansAvailable
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            model: ModeController.fanPresets
                            textRole: "name"
                            selectedIndex: indexOfId(ModeController.fanPresets, ModeController.fanPreset)
                            onActivated: index => ModeController.setFanPreset(ModeController.fanPresets[index].id)
                        }
                        Label {
                            Layout.leftMargin: 4
                            text: qsTr("Power")
                            font.pixelSize: 13
                            color: Theme.textSecondary
                        }
                        DarkCombo {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            model: ModeController.powerPresets
                            textRole: "name"
                            selectedIndex: indexOfId(ModeController.powerPresets, ModeController.powerPreset)
                            onActivated: index => ModeController.setPowerPreset(ModeController.powerPresets[index].id)
                        }
                        FlatButton {
                            Layout.preferredWidth: 60
                            text: qsTr("Edit")
                            onClicked: openTuning(0)
                        }
                    }
                }

                // === GPU mode ===
                Card {
                    SectionHeader {
                        iconSource: "qrc:/icons/gpu.svg"
                        title: qsTr("GPU Mode: %1").arg(gpuModeText())
                        // dGPU temperature while it is awake, otherwise the iGPU
                        info: (SystemMonitor.dgpuTemp > 0 ? qsTr("dGPU %1°").arg(SystemMonitor.dgpuTemp)
                                                            : qsTr("iGPU %1°").arg(SystemMonitor.gpuTemp))
                              + " · " + qsTr("%1 RPM").arg(SystemMonitor.gpuFanRpm)
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Repeater {
                            model: [
                                { name: qsTr("Eco"), icon: "qrc:/icons/gpu-eco.svg", mode: 0 },
                                { name: qsTr("Standard"), icon: "qrc:/icons/gpu-standard.svg", mode: 1 },
                                { name: qsTr("Ultimate"), icon: "qrc:/icons/gpu-ultimate.svg", mode: 2 },
                                { name: qsTr("Optimized"), icon: "qrc:/icons/gpu-optimized.svg", mode: 3 }
                            ]

                            delegate: ModeTile {
                                required property var modelData
                                label: modelData.name
                                iconSource: modelData.icon
                                selected: GpuController.currentMode === modelData.mode
                                pending: GpuController.switchPending && GpuController.pendingMode === modelData.mode
                                selectedColor: gpuColor(modelData.mode)
                                tileEnabled: GpuController.available
                                             && GpuController.supportedModes.indexOf(modelData.mode) >= 0
                                tooltip: GpuController.modeDescription(modelData.mode)
                                onClicked: requestGpuMode(modelData.mode)
                            }
                        }
                    }

                    // One status line: pending switch, missing backend or dGPU state
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 24
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            color: GpuController.switchPending ? Theme.colorCustom : Theme.textSecondary
                            text: {
                                if (GpuController.switchPending)
                                    return qsTr("Pending: %1").arg(GpuController.pendingText)
                                if (!GpuController.available)
                                    return qsTr("GPU switching needs asusd (asus-armoury) or supergfxd")
                                return dgpuText()
                            }

                            MouseArea {
                                id: dgpuUsersMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: SystemMonitor.dgpuUsers.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: dgpuAppsDialog.open()
                            }
                            ToolTip.visible: dgpuUsersMouse.containsMouse && SystemMonitor.dgpuUsers.length > 0
                            ToolTip.delay: 300
                            ToolTip.text: {
                                var lines = [qsTr("Processes using the dGPU:")]
                                var users = SystemMonitor.dgpuUsers
                                for (var i = 0; i < users.length; i++) {
                                    lines.push("• " + users[i].name + " (PID " + users[i].pid + ")"
                                               + (users[i].desktop ? " – " + qsTr("desktop, harmless") : ""))
                                }
                                lines.push("")
                                lines.push(qsTr("Close these apps to let the dGPU sleep in Standard mode."))
                                return lines.join("\n")
                            }
                        }

                        FlatButton {
                            // List of apps on the dGPU, with "force iGPU" actions
                            visible: !GpuController.rebootRequired
                                     && (GpuAppManager.apps.length > 0 || GpuAppManager.rules.length > 0)
                            Layout.preferredHeight: 24
                            Layout.preferredWidth: 74
                            text: qsTr("Apps") + (GpuAppManager.apps.length > 0 ? " (" + GpuAppManager.apps.length + ")" : "")
                            onClicked: dgpuAppsDialog.open()
                        }

                        FlatButton {
                            visible: GpuController.rebootRequired
                            Layout.preferredHeight: 24
                            Layout.preferredWidth: 130
                            text: qsTr("Restart now")
                            onClicked: GpuController.rebootNow()
                        }
                    }
                }

                // === Keyboard ===
                Card {
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 7

                        SectionHeader {
                            iconSource: "qrc:/icons/keyboard.svg"
                            title: qsTr("Laptop Keyboard")
                        }
                        DarkSwitch {
                            enabled: AuraController.available
                            checked: AuraController.lightOn
                            onToggled: AuraController.setLightOn(checked)
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9
                        enabled: AuraController.available && AuraController.lightOn
                        opacity: enabled ? 1.0 : 0.45

                        DarkCombo {
                            id: auraModeCombo
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            model: AuraController.availableModes
                            textRole: "name"
                            selectedIndex: {
                                var modes = AuraController.availableModes
                                for (var i = 0; i < modes.length; i++) {
                                    if (modes[i].mode === AuraController.currentMode)
                                        return i
                                }
                                return -1
                            }
                            // onActivated only fires on user interaction
                            onActivated: function(index) {
                                AuraController.setMode(AuraController.availableModes[index].mode)
                            }
                        }

                        FlatButton {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            text: qsTr("Color")
                            showSwatch: true
                            swatch: AuraController.color1
                            enabled: AuraController.modeUsesColor(AuraController.currentMode)
                            onClicked: {
                                colorDialog.target = 0
                                colorDialog.open()
                            }
                        }

                        FlatButton {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            text: qsTr("Extra")
                            iconSource: "qrc:/icons/settings.svg"
                            onClicked: keyboardExtraPopup.open()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        enabled: AuraController.available && AuraController.lightOn
                        opacity: enabled ? 1.0 : 0.45

                        Label {
                            text: qsTr("Brightness")
                            font.pixelSize: 13
                            color: Theme.textSecondary
                        }
                        // Low..High; "off" is the switch in the header
                        BlueSlider {
                            from: 1
                            to: 3
                            stepSize: 1
                            snapMode: Slider.SnapAlways
                            value: Math.max(1, AuraController.brightness)
                            // onMoved only fires on user interaction, so the
                            // hardware isn't written when the value is loaded
                            onMoved: AuraController.setBrightness(Math.round(value))
                        }
                        Label {
                            Layout.preferredWidth: 52
                            horizontalAlignment: Text.AlignRight
                            font.pixelSize: 13
                            color: Theme.textPrimary
                            text: [qsTr("Off"), qsTr("Low"), qsTr("Medium"), qsTr("High")][AuraController.brightness] || ""
                        }
                    }

                    // === Slash lightbar (only on models that have one) ===
                    Item {
                        visible: SlashController.available
                        Layout.preferredHeight: 2
                    }

                    RowLayout {
                        visible: SlashController.available
                        Layout.fillWidth: true
                        spacing: 7

                        SectionHeader {
                            iconSource: "qrc:/icons/section-slash.svg"
                            title: qsTr("Slash Lightbar")
                        }
                        DarkSwitch {
                            checked: SlashController.enabled
                            onToggled: SlashController.setEnabled(checked)
                        }
                    }

                    RowLayout {
                        visible: SlashController.available
                        Layout.fillWidth: true
                        spacing: 10
                        enabled: SlashController.enabled
                        opacity: enabled ? 1.0 : 0.45

                        DarkCombo {
                            Layout.preferredWidth: 140
                            model: SlashController.availableModes
                            selectedIndex: SlashController.availableModes.indexOf(SlashController.currentMode)
                            onActivated: index => SlashController.setMode(SlashController.availableModes[index])
                        }
                        BlueSlider {
                            from: 0
                            to: 255
                            stepSize: 1
                            value: SlashController.brightness
                            onPressedChanged: {
                                if (!pressed)
                                    SlashController.setBrightness(Math.round(value))
                            }
                        }
                    }
                }

                // === Battery ===
                Card {
                    SectionHeader {
                        iconSource: BatteryController.isCharging ? "qrc:/icons/charging.svg" : "qrc:/icons/battery.svg"
                        title: qsTr("Battery Charge Limit: %1%").arg(chargeSlider.pressed ? Math.round(chargeSlider.value)
                                                                                           : BatteryController.chargeLimit)
                        info: {
                            var text = BatteryController.currentCharge + "%"
                            if (BatteryController.isCharging)
                                text += " · " + qsTr("Charging: %1W").arg(BatteryController.powerDraw.toFixed(1))
                            else if (SystemMonitor.onBattery)
                                text += " · " + qsTr("Discharging: %1W").arg(SystemMonitor.batteryPower.toFixed(1))
                            else
                                text += " · " + qsTr("Plugged in")
                            return text
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        enabled: BatteryController.available

                        BlueSlider {
                            id: chargeSlider
                            from: 20
                            to: 100
                            stepSize: 5
                            snapMode: Slider.SnapAlways
                            value: BatteryController.chargeLimit
                            onPressedChanged: {
                                if (!pressed)
                                    BatteryController.setChargeLimit(Math.round(value))
                            }
                        }
                        Rectangle {
                            Layout.preferredWidth: 52
                            Layout.preferredHeight: 26
                            radius: 3
                            color: Theme.controlBackground
                            Label {
                                anchors.centerIn: parent
                                text: Math.round(chargeSlider.value) + "%"
                                font.pixelSize: 13
                                font.bold: true
                                color: Theme.textSecondary
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: BatteryController.timeRemaining !== ""
                        text: BatteryController.timeRemaining
                              + (SystemMonitor.systemPower > 0 && !SystemMonitor.onBattery
                                 ? " · " + qsTr("System ~%1W").arg(SystemMonitor.systemPower.toFixed(0)) : "")
                        font.pixelSize: 12
                        color: Theme.textSecondary
                    }
                }
            }

            // === Footer like G-Helper: startup checkbox, version, settings, quit ===
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 52
                color: "#1a1a1a"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 9

                    DarkCheckBox {
                        text: qsTr("Run on Startup")
                        checked: Settings.autoStart
                        onToggled: Settings.autoStart = checked
                    }

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: "v" + appVersion
                        font.pixelSize: 12
                        color: versionMouse.containsMouse ? Theme.accentLight : Theme.textSecondary
                        font.underline: versionMouse.containsMouse
                        MouseArea {
                            id: versionMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: aboutDialog.open()
                        }
                    }

                    // Connection indicator: only asusd matters for most features
                    Rectangle {
                        width: 8
                        height: 8
                        radius: 4
                        color: DBusWatcher.asusdConnected ? Theme.colorEco : Theme.error
                        ToolTip.visible: dotMouse.containsMouse
                        ToolTip.text: DBusWatcher.asusdConnected ? qsTr("asusd connected")
                                                                 : qsTr("asusd is not running")
                        MouseArea {
                            id: dotMouse
                            anchors.fill: parent
                            anchors.margins: -6
                            hoverEnabled: true
                        }
                    }

                    FlatButton {
                        id: settingsButton
                        Layout.preferredWidth: 36
                        iconSource: "qrc:/icons/settings.svg"
                        onClicked: settingsPopup.open()
                    }

                    FlatButton {
                        Layout.preferredWidth: 70
                        text: qsTr("Quit")
                        onClicked: Qt.quit()
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // Dialogs & popups
    // ------------------------------------------------------------------

    AboutDialog {
        id: aboutDialog
        anchors.centerIn: parent
    }

    // Fan and power presets (separate window)
    Loader {
        id: tuningLoader
        active: false
        sourceComponent: TuningWindow {}
    }

    // Colour picker
    Dialog {
        id: colorDialog
        property int target: 0   // 0 = colour 1, 1 = colour 2
        title: target === 0 ? qsTr("Select Color") : qsTr("Select Second Color")
        anchors.centerIn: parent
        modal: true

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        GridLayout {
            columns: 6
            rowSpacing: 8
            columnSpacing: 8

            Repeater {
                model: [
                    "#ff0000", "#ff8000", "#ffff00", "#80ff00", "#00ff00", "#00ff80",
                    "#00ffff", "#0080ff", "#0000ff", "#8000ff", "#ff00ff", "#ff0080",
                    "#ffffff", "#c0c0c0", "#808080", "#404040", "#000000", "#804000"
                ]

                delegate: Rectangle {
                    required property string modelData
                    width: 32
                    height: 32
                    color: modelData
                    border.color: Theme.border
                    radius: 4

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (colorDialog.target === 0)
                                AuraController.setColor1(parent.modelData)
                            else
                                AuraController.setColor2(parent.modelData)
                            colorDialog.close()
                        }
                    }
                }
            }
        }
    }

    // Keyboard extras: speed and second colour
    Popup {
        id: keyboardExtraPopup
        anchors.centerIn: parent
        width: 260
        padding: 16
        modal: true

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 10

            Label {
                text: qsTr("Keyboard Settings")
                font.bold: true
                font.pixelSize: 14
                color: Theme.textPrimary
            }

            Label {
                text: qsTr("Effect speed")
                color: Theme.textSecondary
                font.pixelSize: 12
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                enabled: AuraController.available && AuraController.modeUsesSpeed(AuraController.currentMode)
                opacity: enabled ? 1.0 : 0.4

                Repeater {
                    model: [qsTr("Low"), qsTr("Medium"), qsTr("High")]
                    delegate: ModeTile {
                        required property string modelData
                        required property int index
                        Layout.preferredHeight: 30
                        label: modelData
                        selected: AuraController.speed === index
                        onClicked: AuraController.setSpeed(index)
                    }
                }
            }

            FlatButton {
                Layout.fillWidth: true
                visible: AuraController.modeUsesTwoColors(AuraController.currentMode)
                text: qsTr("Second color")
                showSwatch: true
                swatch: AuraController.color2
                onClicked: {
                    keyboardExtraPopup.close()
                    colorDialog.target = 1
                    colorDialog.open()
                }
            }
        }
    }

    // App settings
    Popup {
        id: settingsPopup
        objectName: "settingsPopup"
        x: parent.width - width - 18
        y: parent.height - height - 60
        width: 280
        padding: 16

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 6

            Label {
                text: qsTr("Settings")
                font.pixelSize: 15
                font.bold: true
                color: Theme.textPrimary
            }

            Repeater {
                model: [
                    { text: qsTr("Start minimized"), key: "startMinimized" },
                    { text: qsTr("Minimize to tray"), key: "minimizeToTray" },
                    { text: qsTr("Show tray icon"), key: "showTrayIcon" }
                ]
                delegate: DarkCheckBox {
                    required property var modelData
                    text: modelData.text
                    checked: Settings[modelData.key]
                    onToggled: Settings[modelData.key] = checked
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 6
                Layout.bottomMargin: 6
                implicitHeight: 1
                color: Theme.border
            }
            DarkCheckBox {
                text: qsTr("Switch mode with the charger")
                checked: ModeController.autoSwitch
                onToggled: ModeController.autoSwitch = checked
            }
            Repeater {
                model: [
                    { text: qsTr("Plugged in"), key: "modeOnAc" },
                    { text: qsTr("On battery"), key: "modeOnBattery" }
                ]
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    enabled: ModeController.autoSwitch
                    opacity: enabled ? 1.0 : 0.45
                    Label {
                        Layout.preferredWidth: 90
                        text: parent.modelData.text
                        font.pixelSize: 13
                        color: Theme.textSecondary
                    }
                    DarkCombo {
                        Layout.fillWidth: true
                        model: [0, 1, 2, 3].map(mode => ModeController.modeName(mode))
                        selectedIndex: ModeController[parent.modelData.key]
                        onActivated: index => ModeController[parent.modelData.key] = index
                    }
                }
            }
        }
    }

    // Confirmation before switches that need a reboot (GPU MUX)
    Dialog {
        id: gpuConfirmDialog
        property int targetMode: -1
        property string message: ""
        title: qsTr("Switch GPU mode?")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: GpuController.setMode(targetMode)

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        Label {
            width: 300
            text: gpuConfirmDialog.message
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
        }
    }

    // Shown when a GPU switch needs a logout/reboot to finish
    Dialog {
        id: gpuActionDialog
        property string message: ""
        title: qsTr("GPU mode")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        Label {
            width: 300
            text: gpuActionDialog.message
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
        }
    }

    // Apps using the dGPU, with per-app "force iGPU" actions
    Dialog {
        id: dgpuAppsDialog
        objectName: "dgpuAppsDialog"
        anchors.centerIn: parent
        width: window.width - 24
        height: Math.min(implicitHeight, window.height - 24)
        modal: true
        padding: 16
        topPadding: 14

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        contentItem: Flickable {
            implicitHeight: appsColumn.implicitHeight
            contentHeight: appsColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: appsColumn
                width: parent.width
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Apps using the dGPU")
                        font.pixelSize: 16
                        font.bold: true
                        color: Theme.textPrimary
                    }
                    FlatButton {
                        Layout.preferredWidth: 32
                        Layout.preferredHeight: 28
                        text: "✕"
                        onClicked: dgpuAppsDialog.close()
                    }
                }

                // === On demand ===
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: onDemandColumn.implicitHeight + 20
                    radius: 7
                    color: GpuAppManager.onDemand ? Theme.colorWithAlpha(Theme.colorEco, 0.16) : Theme.buttonBackground

                    ColumnLayout {
                        id: onDemandColumn
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 4
                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("NVIDIA only on demand")
                                font.pixelSize: 14
                                font.bold: true
                                color: Theme.textPrimary
                            }
                            DarkSwitch {
                                checked: GpuAppManager.onDemand
                                onToggled: GpuAppManager.onDemand = checked
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            font.pixelSize: 12
                            color: Theme.textSecondary
                            text: qsTr("Apps that wake the dGPU use the iGPU from their next start on. Games, CUDA programs and the apps you allow keep using NVIDIA.")
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: GpuAppManager.apps.length === 0
                    text: SystemMonitor.dgpuState === "suspended"
                          ? qsTr("The dGPU is sleeping – no app is using it.")
                          : qsTr("No app is using the dGPU right now.")
                    wrapMode: Text.WordWrap
                    font.pixelSize: 13
                    color: Theme.textSecondary
                }

                Repeater {
                    model: GpuAppManager.apps

                    delegate: Rectangle {
                        id: appRow
                        required property var modelData
                        readonly property bool isDesktop: modelData.kind === "desktop"
                        readonly property bool isCuda: modelData.kind === "cuda"

                        Layout.fillWidth: true
                        implicitHeight: appRowColumn.implicitHeight + 20
                        radius: 5
                        color: Theme.buttonBackground
                        opacity: isDesktop ? 0.6 : 1.0

                        ColumnLayout {
                            id: appRowColumn
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Label {
                                    text: appRow.modelData.name
                                    font.pixelSize: 14
                                    font.bold: true
                                    color: Theme.textPrimary
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 200
                                }
                                Rectangle {
                                    radius: 3
                                    implicitWidth: kindLabel.implicitWidth + 10
                                    implicitHeight: 18
                                    color: appRow.isCuda ? Theme.colorCustom
                                         : appRow.isDesktop ? Theme.borderHover : Theme.accentDark
                                    Label {
                                        id: kindLabel
                                        anchors.centerIn: parent
                                        text: appRow.isCuda ? "CUDA" : appRow.isDesktop ? qsTr("Desktop") : qsTr("Graphics")
                                        font.pixelSize: 11
                                        font.bold: true
                                        color: "white"
                                    }
                                }
                                Item { Layout.fillWidth: true }
                                Label {
                                    text: "PID " + appRow.modelData.pids.join(", ")
                                    font.pixelSize: 11
                                    color: Theme.textSecondary
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 120
                                }
                            }

                            // Explanation for apps that can't be pinned
                            Label {
                                Layout.fillWidth: true
                                visible: !appRow.modelData.canForce
                                wrapMode: Text.WordWrap
                                font.pixelSize: 12
                                color: Theme.textSecondary
                                text: appRow.isDesktop
                                      ? qsTr("Part of the desktop, can't be moved to the iGPU here.")
                                      : appRow.isCuda
                                        ? qsTr("Computes on the NVIDIA GPU (CUDA) and can't run on the iGPU. Close it to let the dGPU sleep.")
                                        : qsTr("Started without a launcher (e.g. from a terminal). Close it and start it with GSK_RENDERER=ngl or __EGL_VENDOR_LIBRARY_FILENAMES set to Mesa.")
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                visible: !appRow.isDesktop
                                spacing: 8

                                DarkCheckBox {
                                    visible: appRow.modelData.canForce
                                    text: qsTr("Always iGPU")
                                    checked: appRow.modelData.forced
                                    onToggled: {
                                        GpuAppManager.setForceIgpu(appRow.modelData.desktopFile, checked)
                                        checked = Qt.binding(() => appRow.modelData.forced)   // may have failed
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: qsTr("Starts this app on the iGPU from now on (takes effect on its next start)")
                                }
                                Item { Layout.fillWidth: true }
                                FlatButton {
                                    visible: appRow.modelData.canRestart
                                    Layout.preferredWidth: 130
                                    Layout.preferredHeight: 28
                                    text: qsTr("Restart on iGPU")
                                    onClicked: appActionDialog.ask(appRow.modelData, "restart")
                                }
                                FlatButton {
                                    Layout.preferredWidth: 70
                                    Layout.preferredHeight: 28
                                    text: qsTr("Close")
                                    onClicked: appActionDialog.ask(appRow.modelData, "close")
                                }
                            }
                        }
                    }
                }

                // Apps that may use NVIDIA in on-demand mode
                Label {
                    visible: allowedRepeater.count > 0
                    Layout.topMargin: 6
                    text: qsTr("May use NVIDIA")
                    font.pixelSize: 14
                    font.bold: true
                    color: Theme.textPrimary
                }

                Repeater {
                    id: allowedRepeater
                    model: GpuAppManager.onDemand ? GpuAppManager.allowedApps : []
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 8
                        Image {
                            source: "qrc:/icons/gpu-ultimate.svg"
                            sourceSize: Qt.size(16, 16)
                        }
                        Label {
                            Layout.fillWidth: true
                            text: modelData.name
                            font.pixelSize: 13
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                        }
                        FlatButton {
                            Layout.preferredWidth: 80
                            Layout.preferredHeight: 26
                            text: qsTr("Remove")
                            onClicked: GpuAppManager.removeAllowed(modelData.desktopId)
                        }
                    }
                }

                // Apps pinned to the iGPU
                Label {
                    visible: GpuAppManager.rules.length > 0
                    Layout.topMargin: 6
                    text: qsTr("Always on iGPU")
                    font.pixelSize: 14
                    font.bold: true
                    color: Theme.textPrimary
                }

                Repeater {
                    model: GpuAppManager.rules
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 8
                        Image {
                            source: "qrc:/icons/gpu-eco.svg"
                            sourceSize: Qt.size(16, 16)
                        }
                        Label {
                            Layout.fillWidth: true
                            text: modelData.name !== "" ? modelData.name : modelData.desktopId
                            font.pixelSize: 13
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                        }
                        FlatButton {
                            Layout.preferredWidth: 80
                            Layout.preferredHeight: 26
                            text: GpuAppManager.onDemand ? qsTr("Allow") : qsTr("Remove")
                            onClicked: GpuAppManager.removeRule(modelData.desktopId)
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    color: Theme.textSecondary
                    text: qsTr("A running app can't move to another GPU. \"Restart on iGPU\" closes it and starts it again with iGPU-only settings. In Eco mode the dGPU is off completely.")
                }
            }
        }
    }

    // Confirmation before closing apps (unsaved work is lost)
    Dialog {
        id: appActionDialog
        property var app: ({})
        property string action: ""
        function ask(appData, what) {
            app = appData
            action = what
            open()
        }
        title: action === "restart" ? qsTr("Restart %1 on the iGPU?").arg(app.name)
                                    : qsTr("Close %1?").arg(app.name)
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: {
            if (action === "restart")
                GpuAppManager.restartOnIgpu(app.key)
            else
                GpuAppManager.terminate(app.key)
        }

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: 6
        }

        Label {
            width: 320
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            text: qsTr("All windows of %1 will be closed – unsaved work is lost.").arg(appActionDialog.app.name)
                  + (appActionDialog.action === "restart" ? " " + qsTr("It is started again on the iGPU right away.") : "")
        }
    }

    // Error messages from all controllers
    Toast {
        id: errorToast
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 62
    }
}
