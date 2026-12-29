import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Presets as chips to pick the one to edit. A dot marks the one in use. Own
// presets can be deleted, new ones start with the values of the picked one.
Flow {
    id: bar
    property var presets: []
    property string current: ""   // being edited
    property string inUse: ""
    signal picked(string id)
    signal createRequested(string name)
    signal deleteRequested(string id)

    spacing: 6

    function chipColor(id) {
        return id === "silent" ? Theme.colorEco
             : id === "balanced" ? Theme.colorStandard
             : id === "turbo" ? Theme.colorTurbo
             : Theme.colorCustom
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
                Rectangle {
                    visible: chip.preset.id === bar.inUse
                    anchors.verticalCenter: parent.verticalCenter
                    width: 8; height: 8; radius: 4
                    color: chip.tone
                }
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
                    ToolTip.text: qsTr("Delete this preset")
                }
            }
        }
    }

    FlatButton {
        implicitWidth: 92
        implicitHeight: 32
        radius: 16
        text: qsTr("+ New…")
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
                bar.createRequested(nameField.text)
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
                        text: qsTr("Create")
                        onClicked: savePopup.accept()
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("The new preset starts with the values of the selected one.")
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    color: Theme.textSecondary
                }
            }
        }
    }
}
