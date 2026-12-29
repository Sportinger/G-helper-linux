import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Windows 11 style toggle switch
Switch {
    id: sw
    padding: 0
    spacing: 0
    implicitWidth: 40
    Layout.preferredWidth: 40
    Layout.preferredHeight: 26
    indicator: Rectangle {
        implicitWidth: 40
        implicitHeight: 20
        x: sw.leftPadding
        y: parent.height / 2 - height / 2
        radius: 10
        color: sw.checked ? Theme.accent : "transparent"
        border.color: sw.checked ? Theme.accent : Theme.textSecondary
        border.width: 1

        Rectangle {
            width: sw.checked ? 14 : 12
            height: width
            radius: width / 2
            x: sw.checked ? parent.width - width - 3 : 4
            anchors.verticalCenter: parent.verticalCenter
            color: sw.checked ? "#000000" : Theme.textSecondary
            Behavior on x { NumberAnimation { duration: 120 } }
        }
    }
    contentItem: Item {}
}
