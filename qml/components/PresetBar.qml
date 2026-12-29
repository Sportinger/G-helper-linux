import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Presets as chips; the selected own preset can be deleted, and the current
// values can be saved under a name
Flow {
    id: bar
    property var presets: []
    property string current: ""
    property bool canSave: false
    property string saveHint: ""
    signal picked(string id)
    signal saveRequested(string name)
    signal deleteRequested(string id)

    spacing: 6

    function chipColor(id) {
        return id === "silent" ? Theme.colorEco
             : id === "balanced" ? Theme.colorStandard
             : id === "turbo" ? Theme.colorTurbo
             : id === "firmware" ? Theme.textSecondary : Theme.colorCustom
    }

    Repeater {
        // By index: the delegates survive updates of the list
        model: bar.presets.length
        delegate: Rectangle {
            id: chip
            required property int index
            readonly property var preset: bar.presets[index] || { id: "", name: "", builtin: true }
            readonly property bool selected: preset.id === bar.current
            readonly property color tone: bar.chipColor(preset.id)

            implicitWidth: row.implicitWidth + 24
            implicitHeight: 32
            radius: 16
            color: selected ? Theme.colorWithAlpha(tone, 0.25)
                 : chipMouse.containsMouse ? Theme.buttonHover : Theme.buttonBackground
            border.width: selected ? 2 : 0
            border.color: tone

            MouseArea {
                id: chipMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: bar.picked(chip.preset.id)
            }
            Row {
                id: row
                anchors.centerIn: parent
                spacing: 8
                Label {
                    text: chip.preset.name
                    font.pixelSize: 13
                    font.bold: chip.selected
                    color: Theme.textPrimary
                }
                Label {
                    visible: chip.selected && !chip.preset.builtin
                    text: "✕"
                    font.pixelSize: 13
                    color: removeMouse.containsMouse ? Theme.error : Theme.textSecondary
                    MouseArea {
                        id: removeMouse
                        anchors.fill: parent
                        anchors.margins: -6
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: bar.deleteRequested(chip.preset.id)
                    }
                    ToolTip.visible: removeMouse.containsMouse
                    ToolTip.text: qsTr("Delete this preset (the values stay active)")
                }
            }
        }
    }

    FlatButton {
        visible: bar.canSave
        implicitWidth: 92
        implicitHeight: 32
        radius: 16
        text: qsTr("Save as…")
        onClicked: savePopup.open()

        Popup {
            id: savePopup
            y: parent.height + 6
            margins: 8   // stay inside the window
            width: 270
            padding: 12
            onOpened: { nameField.text = ""; nameField.forceActiveFocus() }

            function accept() {
                if (nameField.text.trim() === "")
                    return
                bar.saveRequested(nameField.text)
                savePopup.close()
            }

            background: Rectangle {
                radius: 8
                color: Theme.controlBackground
                border.color: Theme.borderHover
            }
            contentItem: ColumnLayout {
                spacing: 8
                RowLayout {
                    spacing: 8
                    TextField {
                        id: nameField
                        Layout.fillWidth: true
                        Layout.preferredHeight: 32
                        placeholderText: qsTr("Name")
                        placeholderTextColor: Theme.textDisabled
                        color: Theme.textPrimary
                        font.pixelSize: 13
                        maximumLength: 24
                        onAccepted: savePopup.accept()
                        background: Rectangle {
                            radius: 5
                            color: Theme.background
                            border.color: nameField.activeFocus ? Theme.accent : Theme.border
                        }
                    }
                    FlatButton {
                        Layout.preferredWidth: 60
                        text: qsTr("Save")
                        onClicked: savePopup.accept()
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: bar.saveHint
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    color: Theme.textSecondary
                }
            }
        }
    }
}
