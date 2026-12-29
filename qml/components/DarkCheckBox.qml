import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Windows style checkbox
CheckBox {
    id: cb
    font.pixelSize: 13
    indicator: Rectangle {
        implicitWidth: 18
        implicitHeight: 18
        x: cb.leftPadding
        y: parent.height / 2 - height / 2
        radius: 3
        color: cb.checked ? Theme.accent : "transparent"
        border.color: cb.checked ? Theme.accent : Theme.textSecondary
        border.width: 1

        Label {
            anchors.centerIn: parent
            visible: cb.checked
            text: "✓"
            font.pixelSize: 13
            font.bold: true
            color: "#000000"
        }
    }
    contentItem: Label {
        text: cb.text
        font: cb.font
        color: Theme.textPrimary
        leftPadding: cb.indicator.width + 8
        verticalAlignment: Text.AlignVCenter
    }
}
