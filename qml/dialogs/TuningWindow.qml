import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import GHelperLinux
import "../theme"
import "../components"

// Editor for modes, fan presets and power presets. It never switches anything:
// picking a preset here only selects what is edited. Changes to a preset that is
// in use apply at once.
Window {
    id: root
    title: qsTr("Modes, Fans + Power")
    width: 540
    height: Math.min(720, Screen.desktopAvailableHeight - 60)
    minimumWidth: 480
    minimumHeight: 480
    color: Theme.background
    flags: Qt.Window

    property int page: 0          // 0 = modes, 1 = fans, 2 = power
    property string fanId: "balanced"      // being edited
    property string powerId: "balanced"
    property bool battery: false

    // "revision" makes the bindings follow every change
    readonly property var fanData: { ModeController.revision; return ModeController.fanPresetData(fanId) }
    readonly property var powerData: { ModeController.revision; return ModeController.powerPresetData(powerId, battery) }
    // "Automatic" has nothing to edit
    readonly property var editableFans: ModeController.fanPresets.filter(p => p.id !== "firmware")

    function has(presets, id) { return presets.some(p => p.id === id) }
    function nameOf(presets, id) {
        var found = presets.find(p => p.id === id)
        return found ? found.name : ""
    }
    function usedBy(key, id) {
        var names = ModeController.modes.filter(m => m[key] === id).map(m => m.name)
        return names.length > 0 ? qsTr("Used by: %1.").arg(names.join(", ")) : qsTr("No mode uses this preset yet.")
    }

    function open(mainX, mainY, wantedPage) {
        page = wantedPage
        if (!visible) {
            fanId = has(editableFans, ModeController.fanPreset) ? ModeController.fanPreset : "balanced"
            powerId = ModeController.powerPreset
            battery = ModeController.onBattery
        }
        if (!visible) {
            root.x = Math.max(0, mainX - root.width - 8)
            root.y = mainY
        }
        root.show()
        root.raise()
        root.requestActivate()
    }

    Connections {
        target: Notifications
        function onError(message) { if (root.visible) toast.show(message, Theme.error) }
    }

    Timer {
        interval: 1000
        repeat: true
        triggeredOnStart: true
        running: root.visible && root.page === 1 && !ModeController.busy
        onTriggered: ModeController.checkHardware()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            Repeater {
                model: [qsTr("Modes"), qsTr("Fans"), qsTr("Power")]
                delegate: ModeTile {
                    required property int index
                    required property string modelData
                    Layout.preferredHeight: 38
                    label: modelData
                    selected: root.page === index
                    onClicked: root.page = index
                }
            }
        }

        // === Modes: which presets belong together ===
        ColumnLayout {
            visible: root.page === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: Theme.textSecondary
                text: qsTr("Choose which fans and which power each mode uses. This doesn't switch the mode.")
            }

            Repeater {
                model: 3
                delegate: Card {
                    id: modeCard
                    required property int index
                    readonly property var mode: ModeController.modes[index]
                    readonly property bool active: ModeController.currentMode === index
                    readonly property color tone: [Theme.colorEco, Theme.colorStandard, Theme.colorTurbo][index]
                    border.width: active ? 1 : 0
                    border.color: tone

                    SectionHeader {
                        iconSource: ["qrc:/icons/mode-silent.svg", "qrc:/icons/mode-balanced.svg", "qrc:/icons/mode-turbo.svg"][modeCard.index]
                        title: modeCard.mode.name
                        info: modeCard.active ? qsTr("in use") : ""
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            visible: ModeController.fansAvailable
                            text: qsTr("Fans")
                            font.pixelSize: 13
                            color: Theme.textSecondary
                        }
                        DarkCombo {
                            objectName: "modeFan" + modeCard.index
                            visible: ModeController.fansAvailable
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            model: ModeController.fanPresets
                            textRole: "name"
                            selectedIndex: ModeController.fanPresets.findIndex(p => p.id === modeCard.mode.fan)
                            onActivated: index => ModeController.setModeFan(modeCard.index, ModeController.fanPresets[index].id)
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
                            selectedIndex: ModeController.powerPresets.findIndex(p => p.id === modeCard.mode.power)
                            onActivated: index => ModeController.setModePower(modeCard.index, ModeController.powerPresets[index].id)
                        }
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }

        // === Fans ===
        ColumnLayout {
            visible: root.page === 1
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            PresetBar {
                Layout.fillWidth: true
                enabled: ModeController.fansAvailable
                presets: root.editableFans
                current: root.fanId
                inUse: ModeController.fanPreset
                onPicked: id => root.fanId = id
                onCreateRequested: name => {
                    var id = ModeController.createFanPreset(name, root.fanId)
                    if (id !== "")
                        root.fanId = id
                }
                onDeleteRequested: id => {
                    root.fanId = "balanced"
                    ModeController.deleteFanPreset(id)
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: ModeController.fansAvailable ? Theme.textSecondary : Theme.warning
                text: !ModeController.fansAvailable
                      ? qsTr("Fan curves are not available (asusd not running or not supported by this laptop).")
                      : root.usedBy("fan", root.fanId) + " "
                        + (root.fanData.enabled ? qsTr("Drag the points to change the curve.")
                                                : qsTr("Factory setting: the laptop controls the fans itself. Dragging a point turns on your own curve."))
            }

            // Read back from the kernel, not just assumed
            Label {
                Layout.fillWidth: true
                visible: ModeController.fansAvailable
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                font.bold: root.fanData.inUse
                color: !root.fanData.inUse || ModeController.busy || ModeController.hardwareState === "" ? Theme.textSecondary
                     : ModeController.hardwareState === "active" ? Theme.colorEco : Theme.warning
                text: !root.fanData.inUse ? qsTr("Not in use right now. Changes are saved for later.")
                    : ModeController.busy ? qsTr("Applying…")
                    : ModeController.hardwareState === "" ? qsTr("In use. Changes apply at once.")
                    : ModeController.hardwareState !== "active" ? qsTr("⚠ The laptop is running a different curve")
                    : qsTr("✓ In use and confirmed by the laptop. The fans follow changes gradually.")
            }

            Repeater {
                model: [
                    { fan: 0, name: qsTr("CPU fan") },
                    { fan: 1, name: qsTr("GPU fan") }
                ]
                delegate: Card {
                    id: fanCard
                    required property var modelData
                    readonly property bool cpu: modelData.fan === 0
                    readonly property var curve: cpu ? root.fanData.cpu : root.fanData.gpu
                    readonly property int temperature: cpu ? SystemMonitor.cpuTemp : SystemMonitor.dgpuTemp
                    visible: curve.length > 0
                    Layout.fillHeight: true
                    Layout.minimumHeight: 150
                    padding: 10
                    spacing: 0

                    SectionHeader {
                        title: fanCard.modelData.name
                        info: (fanCard.temperature > 0 ? fanCard.temperature + "° · " : "")
                              + qsTr("%1 RPM").arg(fanCard.cpu ? SystemMonitor.cpuFanRpm : SystemMonitor.gpuFanRpm)
                    }
                    FanCurveCanvas {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        curveData: fanCard.curve
                        curveColor: fanCard.cpu ? Theme.accent : Theme.colorEco
                        curveActive: root.fanData.enabled
                        liveTemp: fanCard.temperature
                        liveNote: fanCard.cpu ? ""
                                : SystemMonitor.dgpuState === "active" ? qsTr("temperature unknown") : qsTr("dGPU asleep")
                        onCurveChanged: newCurve => ModeController.editFanCurve(root.fanId, fanCard.modelData.fan, newCurve)
                    }
                }
            }

            FlatButton {
                visible: ["silent", "balanced", "turbo"].indexOf(root.fanId) >= 0
                enabled: !ModeController.busy
                Layout.preferredWidth: 220
                text: qsTr("Restore factory curve")
                onClicked: resetDialog.open()
            }
        }

        // === Power ===
        ColumnLayout {
            visible: root.page === 2
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            PresetBar {
                Layout.fillWidth: true
                enabled: ModeController.available
                presets: ModeController.powerPresets
                current: root.powerId
                inUse: ModeController.powerPreset
                onPicked: id => root.powerId = id
                onCreateRequested: name => {
                    var id = ModeController.createPowerPreset(name, root.powerId)
                    if (id !== "")
                        root.powerId = id
                }
                onDeleteRequested: id => {
                    root.powerId = "balanced"
                    ModeController.deletePowerPreset(id)
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: Theme.textSecondary
                text: root.usedBy("power", root.powerId) + " "
                      + (root.powerData.inUse ? qsTr("In use right now, changes apply at once.")
                                              : qsTr("Not in use right now. Changes are saved for later."))
            }

            Card {
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Base profile of the laptop")
                        font.pixelSize: 13
                        color: Theme.textPrimary
                    }
                    DarkCombo {
                        Layout.preferredWidth: 150
                        enabled: !root.powerData.builtin
                        opacity: enabled ? 1.0 : 0.6
                        model: [0, 1, 2].map(mode => ModeController.modeName(mode))
                        selectedIndex: root.powerData.profile
                        onActivated: index => ModeController.setPowerProfile(root.powerId, index)
                    }
                }
            }

            Card {
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 9
                    Repeater {
                        model: [qsTr("Plugged in"), qsTr("On battery")]
                        delegate: ModeTile {
                            required property int index
                            required property string modelData
                            Layout.preferredHeight: 32
                            label: modelData
                            selected: root.battery === (index === 1)
                            onClicked: root.battery = index === 1
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: root.powerData.limits.length > 0
                    SectionHeader {
                        title: qsTr("Own power limits")
                        info: root.powerData.limitsEnabled ? qsTr("on") : qsTr("off, the laptop decides")
                    }
                    DarkSwitch {
                        checked: root.powerData.limitsEnabled
                        onToggled: {
                            ModeController.setLimitsEnabled(root.powerId, root.battery, checked)
                            // May have been refused
                            checked = Qt.binding(() => root.powerData.limitsEnabled)
                        }
                    }
                }

                Repeater {
                    // By index: a slider being dragged survives updates
                    model: root.powerData.limits.length
                    delegate: RowLayout {
                        id: limitRow
                        required property int index
                        readonly property var limit: root.powerData.limits[index]
                                                     || { attr: "", name: "", unit: "", value: 0, min: 0, max: 1 }
                        Layout.fillWidth: true
                        spacing: 10
                        enabled: root.powerData.limitsEnabled
                        opacity: enabled ? 1.0 : 0.4

                        Label {
                            Layout.preferredWidth: 150
                            text: limitRow.limit.name
                            font.pixelSize: 13
                            color: Theme.textPrimary
                        }
                        BlueSlider {
                            id: limitSlider
                            from: limitRow.limit.min
                            to: limitRow.limit.max
                            stepSize: 1
                            onPressedChanged: {
                                if (!pressed)
                                    ModeController.setLimit(root.powerId, root.battery, limitRow.limit.attr, Math.round(value))
                            }
                            Binding on value {
                                when: !limitSlider.pressed
                                value: limitRow.limit.value
                            }
                        }
                        Label {
                            Layout.preferredWidth: 48
                            horizontalAlignment: Text.AlignRight
                            text: limitRow.enabled ? Math.round(limitSlider.value) + " " + limitRow.limit.unit : "–"
                            font.pixelSize: 13
                            font.bold: true
                            color: Theme.textPrimary
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: root.powerData.limits.length === 0
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                    color: Theme.textSecondary
                    text: root.battery !== ModeController.onBattery
                          ? (root.battery ? qsTr("Unplug the charger once, so the app can read which limits are possible on battery.")
                                          : qsTr("Plug in the charger once, so the app can read which limits are possible."))
                          : qsTr("This laptop has no adjustable power limits.")
                }
            }

            Item { Layout.fillHeight: true }
        }
    }

    Dialog {
        id: resetDialog
        anchors.centerIn: parent
        width: 340
        modal: true
        title: qsTr("Restore factory curve?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: ModeController.resetFanPreset(root.fanId)
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: 6 }
        contentItem: Label {
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            text: qsTr("The curve of \"%1\" is lost. The laptop briefly switches to that profile to read its factory curve.").arg(root.nameOf(root.editableFans, root.fanId))
        }
    }

    Toast {
        id: toast
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
    }
}
