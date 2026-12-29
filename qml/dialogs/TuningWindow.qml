import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import GHelperLinux
import "../theme"
import "../components"

// Fan and power presets. Both are independent; editing one of them turns the
// mode in the main window into "Custom".
Window {
    id: root
    title: qsTr("Fans + Power")
    width: 540
    height: Math.min(720, Screen.desktopAvailableHeight - 60)
    minimumWidth: 480
    minimumHeight: 480
    color: Theme.background
    flags: Qt.Window

    property int page: 0   // 0 = fans, 1 = power

    function open(mainX, mainY, wantedPage) {
        page = wantedPage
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

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            ModeTile {
                Layout.preferredHeight: 38
                label: qsTr("Fans")
                selected: root.page === 0
                onClicked: root.page = 0
            }
            ModeTile {
                Layout.preferredHeight: 38
                label: qsTr("Power")
                selected: root.page === 1
                onClicked: root.page = 1
            }
        }

        // === Fans ===
        ColumnLayout {
            visible: root.page === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            PresetBar {
                Layout.fillWidth: true
                enabled: ModeController.fansAvailable
                presets: ModeController.fanPresets
                current: ModeController.fanPreset
                canSave: ModeController.fanPreset === "custom"
                saveHint: qsTr("Use the name Silent, Balanced or Turbo to change the fans of that mode.")
                onPicked: id => ModeController.setFanPreset(id)
                onSaveRequested: name => ModeController.saveFanPreset(name)
                onDeleteRequested: id => ModeController.deleteFanPreset(id)
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: ModeController.fansAvailable ? Theme.textSecondary : Theme.warning
                text: !ModeController.fansAvailable
                      ? qsTr("Fan curves are not available (asusd not running or not supported by this laptop).")
                      : ModeController.fanCurvesEnabled
                        ? qsTr("Drag the points to change the curve.")
                        : qsTr("The laptop controls the fans itself. Dragging a point switches to your own curve.")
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
                    readonly property var curve: cpu ? ModeController.cpuCurve : ModeController.gpuCurve
                    visible: curve.length > 0
                    Layout.fillHeight: true
                    Layout.minimumHeight: 150
                    padding: 10
                    spacing: 0

                    SectionHeader {
                        title: fanCard.modelData.name
                        info: qsTr("%1 RPM").arg(fanCard.cpu ? SystemMonitor.cpuFanRpm : SystemMonitor.gpuFanRpm)
                    }
                    FanCurveCanvas {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        curveData: fanCard.curve
                        curveColor: fanCard.cpu ? Theme.accent : Theme.colorEco
                        curveActive: ModeController.fanCurvesEnabled
                        liveTemp: fanCard.cpu ? SystemMonitor.cpuTemp : SystemMonitor.dgpuTemp
                        onCurveChanged: newCurve => ModeController.editFanCurve(fanCard.modelData.fan, newCurve)
                    }
                }
            }

            FlatButton {
                readonly property bool builtin: ["silent", "balanced", "turbo"].indexOf(ModeController.fanPreset) >= 0
                visible: builtin
                enabled: !ModeController.busy
                Layout.preferredWidth: 220
                text: qsTr("Restore factory curve")
                onClicked: resetDialog.open()
            }
        }

        // === Power ===
        ColumnLayout {
            visible: root.page === 1
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            PresetBar {
                Layout.fillWidth: true
                enabled: ModeController.available
                presets: ModeController.powerPresets
                current: ModeController.powerPreset
                canSave: ModeController.powerPreset === "custom"
                onPicked: id => ModeController.setPowerPreset(id)
                onSaveRequested: name => ModeController.savePowerPreset(name)
                onDeleteRequested: id => ModeController.deletePowerPreset(id)
            }

            Card {
                visible: ModeController.limits.length > 0
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    SectionHeader {
                        title: qsTr("Own power limits")
                        info: ModeController.onBattery ? qsTr("on battery") : qsTr("plugged in")
                    }
                    DarkSwitch {
                        id: limitsSwitch
                        checked: ModeController.limitsEnabled
                        onToggled: {
                            ModeController.setLimitsEnabled(checked)
                            // May have been refused
                            checked = Qt.binding(() => ModeController.limitsEnabled)
                        }
                    }
                }

                Repeater {
                    // By index: a slider being dragged survives updates
                    model: ModeController.limits.length
                    delegate: RowLayout {
                        id: limitRow
                        required property int index
                        readonly property var limit: ModeController.limits[index]
                                                     || { attr: "", name: "", unit: "", value: 0, min: 0, max: 1 }
                        Layout.fillWidth: true
                        spacing: 10
                        opacity: ModeController.limitsEnabled ? 1.0 : 0.6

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
                                    ModeController.setLimit(limitRow.limit.attr, Math.round(value))
                            }
                            Binding on value {
                                when: !limitSlider.pressed
                                value: limitRow.limit.value
                            }
                        }
                        Label {
                            Layout.preferredWidth: 48
                            horizontalAlignment: Text.AlignRight
                            text: Math.round(limitSlider.value) + " " + limitRow.limit.unit
                            font.pixelSize: 13
                            font.bold: true
                            color: Theme.textPrimary
                        }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: Theme.textSecondary
                text: ModeController.limits.length > 0
                      ? qsTr("Base profile: %1. The limits apply to the current power source; the other one keeps its own. "
                             + "They can only lower or restore what the firmware allows, not exceed it.")
                            .arg(ModeController.powerProfileName)
                      : qsTr("This laptop has no adjustable power limits.")
            }

            Item { Layout.fillHeight: true }
        }
    }

    Dialog {
        id: resetDialog
        anchors.centerIn: parent
        modal: true
        title: qsTr("Restore factory curve?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: ModeController.resetFanPreset(ModeController.fanPreset)
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: 6 }
        Label {
            width: 300
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            text: qsTr("Your own curve of this mode is lost. The laptop briefly switches to the mode to read the factory curve.")
        }
    }

    Toast {
        id: toast
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
    }
}
